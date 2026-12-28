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

// The paint order (design.md, "Paint order"). The corpus compares what is on top at a point against both pinned
// browsers (the `paint-*` cases); these hold what a hit cannot see: the list itself, its groups and its chains.

extern "C" {
#include "../../src/core/box_math.h"
#include "../../src/core/fragment_internal.h"
#include "../../src/flow/math_items.h"
}

#include "../test_helpers.h"

#include <cmath>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <array>
#include <vector>

namespace {

const char * const kBase = "body{margin:0;font:10px/10px Ahem}";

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
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
    ASSERT_EQ(glay_context_paint_list(cx.c, result, &list, &e), GLAY_OK) << (e.message ? e.message : "");
    for (const std::string & id : ids) {
      names[p.el(("#" + id).c_str())] = id;
    }
  }
  std::string name(const GLAY_PaintItem * it) const {
    const void * node = it->box ? glay_box_node(it->box) : nullptr;
    auto f = names.find(node);
    return f == names.end() || glay_box_anonymous(it->box) ? "" : f->second;
  }
  // A text item's box is its text run's: it is named by the element that holds the text.
  std::string text_name(const GLAY_PaintItem * it) const {
    const GLAY_Box * b = it->box ? glay_box_parent(it->box) : nullptr;
    while (b && glay_box_anonymous(b)) {
      b = glay_box_parent(b);
    }
    auto f = b ? names.find(glay_box_node(b)) : names.end();
    return f == names.end() ? "" : f->second;
  }
  std::string item_name(const GLAY_PaintItem * it) const {
    return it->kind == GLAY_PAINT_TEXT || it->kind == GLAY_PAINT_ANNOTATION ? text_name(it) : name(it);
  }
  // The list as words, of the named elements alone: `bg a`, `text a`, `[a` and `a]` a context's group, `{a` and `a}` that of its ::first-line, `(a` and `a)`
  // a container's.
  std::string words() const {
    std::string out;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      std::string n = item_name(it), w;
      if (n.empty()) {
        continue;
      }
      switch (it->kind) {
        case GLAY_PAINT_CONTEXT_BEGIN: w = (it->first_line ? "{" : "[") + n; break;
        case GLAY_PAINT_CONTEXT_END: w = n + (it->first_line ? "}" : "]"); break;
        case GLAY_PAINT_CONTAINER_BEGIN: w = "(" + n; break;
        case GLAY_PAINT_CONTAINER_END: w = n + ")"; break;
        case GLAY_PAINT_DECORATIONS: w = "bg-" + n; break;
        case GLAY_PAINT_FIRST_LINE: w = "line-" + n; break;
        case GLAY_PAINT_TABLE_PART: w = "part-" + n; break;
        case GLAY_PAINT_TABLE_OUTLINE: w = "outline-" + n; break;
        case GLAY_PAINT_TABLE_BORDERS: w = "borders-" + n; break;
        case GLAY_PAINT_CONTENT: w = "content-" + n; break;
        case GLAY_PAINT_TEXT: w = "text-" + n; break;
        case GLAY_PAINT_ANNOTATION: w = "ann-" + n; break;
        case GLAY_PAINT_MODE: w = "mode" + std::to_string(it->index) + "-" + n; break;
        default: continue;
      }
      out += (out.empty() ? "" : " ") + w;
    }
    return out;
  }
  const GLAY_PaintItem * first(const std::string & n, GLAY_PaintKind kind) const {
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == kind && item_name(it) == n) {
        return it;
      }
    }
    return nullptr;
  }
  // The kinds of the chain an item is drawn through, from the viewport in.
  std::string chain(const GLAY_PaintItem * it) const {
    static const char * const kNames[] = {"", "root", "scroll", "clip", "transform", "sticky", "anchor", "rect"};
    std::string out;
    for (size_t n = it ? it->node : 0; n; n = glay_paint_list_node(list, n)->parent) {
      out = std::string(kNames[glay_paint_list_node(list, n)->kind]) + (out.empty() ? "" : " ") + out;
    }
    return out;
  }
};

std::string paint(const std::string & body, const std::string & sheet, const std::vector<std::string> & ids) {
  Page p(body.c_str(), std::string(kBase) + sheet);
  Context cx(p);
  Painted d;
  d.paint(cx, p, ids);
  return testing::Test::HasFatalFailure() ? "" : d.words();
}

// A copy of `f` and of the fragments between it and `target`'s, which gets `count` bars for its mode's items: 3 by 4 px, the
// first at 1 px along its inline axis and 2 along its block axis and each later one 10 further along the inline axis.
GLAY_Fragment * with_items(const GLAY_Fragment * f, const void * target, size_t count) {
  const GLAY_Box * box = glay_fragment_box(f);
  const bool here = box && glay_box_node(box) == target;
  GLAY_FragmentBuilder * b = nullptr;
  GLAY_Fragment * out = nullptr;
  if (!box || !glay_fragment_child_count(f)) {
    return glay_fragment_ref(const_cast<GLAY_Fragment *>(f));
  }
  EXPECT_EQ(glay_fragment_builder_create(nullptr, box, glay_fragment_flow(f), &b, nullptr), GLAY_OK);
  EXPECT_EQ(glay_fragment_builder_set_size(b, glay_fragment_size(f), nullptr), GLAY_OK);
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * child = glay_fragment_child(f, i);
    GLAY_Fragment * copy = here ? glay_fragment_ref(const_cast<GLAY_Fragment *>(child)) : with_items(child, target, count);
    EXPECT_EQ(glay_fragment_builder_add_child(b, copy, glay_fragment_child_offset(f, i), nullptr), GLAY_OK);
    glay_fragment_unref(copy);
  }
  if (here) {
    std::vector<GLAY_MathItem> items(count);
    GLAY_FragmentMath * math = nullptr;
    bool clamped = false;
    for (size_t i = 0; i < count; i++) {
      items[i].kind = GLAY_MATH_ITEM_BAR;
      items[i].rect = {{glay_unit_from_raw(64 + 640 * static_cast<int64_t>(i), nullptr), glay_unit_from_raw(128, nullptr)},
          {glay_unit_from_raw(192, nullptr), glay_unit_from_raw(256, nullptr)}};
    }
    EXPECT_EQ(glay__math_items_make(glay_allocator_default(), items.data(), count, &math, &clamped, nullptr), GLAY_OK);
    glay__fragment_builder_set_math(b, math);
  }
  EXPECT_EQ(glay_fragment_builder_finish(b, &out, nullptr), GLAY_OK);
  return out;
}

// The order of `body` with two items of its mode's on the box of `#m`, each checked for its fragment and rectangle.
std::string paint_items(const std::string & body, const std::string & sheet, const std::vector<std::string> & ids,
    const std::vector<std::vector<double>> & rects, const GLAY_BoxMath * record = nullptr) {
  Page p(body.c_str(), std::string(kBase) + sheet);
  Context cx(p);
  Painted d;
  GLAY_LayoutResult * laid = nullptr;
  GLAY_Environment env = viewport(800, 600);
  GLAY_ConstraintSpace space;
  glay_space_init(&space);
  GLAY_Dependencies deps{};
  EXPECT_EQ(glay_context_layout(cx.c, &env, &laid, nullptr), GLAY_OK);
  GLAY_Fragment * root = with_items(glay_layout_result_fragment(laid), p.el("#m"), 2);
  EXPECT_EQ(glay_layout_result_create(nullptr, root, nullptr, &deps, &space, &d.result, nullptr), GLAY_OK);
  glay_layout_result_unref(laid);
  glay_fragment_unref(root); // the result holds it
  if (record) {
    const GLAY_Fragment * f = root;
    while (f && !(glay_fragment_box(f) && glay_box_node(glay_fragment_box(f)) == p.el("#m"))) {
      f = glay_fragment_child(f, 0);
    }
    EXPECT_TRUE(f);
    EXPECT_EQ(f ? glay__box_set_math(const_cast<GLAY_Box *>(glay_fragment_box(f)), record, nullptr) : GLAY_ERR_INTERNAL, GLAY_OK);
  }
  EXPECT_EQ(glay_context_paint_list(cx.c, d.result, &d.list, nullptr), GLAY_OK);
  for (const std::string & id : ids) {
    d.names[p.el(("#" + id).c_str())] = id;
  }
  size_t seen = 0;
  for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
    if (it->kind != GLAY_PAINT_MODE) {
      EXPECT_EQ(it->index, 0u);
      continue;
    }
    EXPECT_EQ(it->index, seen);
    EXPECT_EQ(it->annotation, 0u);
    const GLAY_FragmentMath * math = glay_fragment_math(it->fragment);
    EXPECT_TRUE(math && math->count == 2);
    std::vector<double> rect;
    for (GLAY_Unit u : {it->rect.x, it->rect.y, it->rect.width, it->rect.height}) {
      rect.push_back(static_cast<double>(glay_unit_to_raw(u)) / 64);
    }
    EXPECT_EQ(rect, seen < rects.size() ? rects[seen] : std::vector<double>());
    seen++;
  }
  EXPECT_EQ(seen, 2u);
  return d.words();
}

// A positioned box that a table row contains is drawn through what the row does to its content, also where columns divide the table and the
// table's wrapper holds the box.
TEST(PaintList, WhatARowContainsHasItsTransformWhereTheTableBreaks) {
  const std::string body = "<div id=m><table><tr id=r><td><div id=f></div><div id=h></div></td></tr></table></div>";
  const std::string sheet = "#m{columns:3;width:300px;height:100px;column-fill:auto;column-gap:0}table{border-spacing:0}td{padding:0}#h{height:250px;width:9px}"
      "#f{position:absolute;width:20px;height:150px;top:0;background:blue}#r{transform:translate(3px,4px)}";
  Page p(body.c_str(), std::string(kBase) + sheet);
  Context cx(p);
  Painted d;
  d.paint(cx, p, {"f"});
  std::string got;
  for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
    if (d.item_name(it) == "f" && it->node) {
      got += "[" + d.chain(it) + "]";
    }
  }
  // (Three items of #f in each of the two columns it is in.)
  EXPECT_EQ(got, "[scroll transform][scroll transform][scroll transform][scroll transform][scroll transform][scroll transform]");
}

} // namespace

// MathML Core, "Stacking contexts": what a math element draws comes after the text and the backgrounds of its box and of
// what is in it, before what follows it in the order, and under its context's positioned boxes.
TEST(Paint, TheItemsOfAModeComeAfterItsText) {
  const std::vector<std::string> ids = {"o", "m", "in", "t", "after", "pos"};
  const std::string body = "<div id=o><div id=m><div id=pos></div><div id=in>X</div><div id=t>Y</div></div><div id=after>Z</div></div>";
  const std::string sheet = "#pos{position:relative;height:10px}#m{margin-left:30px;width:100px}";
  EXPECT_EQ(paint_items(body, sheet, ids, {{31, 2, 3, 4}, {41, 2, 3, 4}}),
      "bg-o bg-m bg-in bg-t bg-after text-in text-t mode0-m mode1-m text-after (pos bg-pos pos)");
  EXPECT_EQ(paint_items(body, sheet + "#m{position:relative}", ids, {{31, 2, 3, 4}, {41, 2, 3, 4}}),
      "bg-o bg-after text-after (m bg-m bg-in bg-t text-in text-t mode0-m mode1-m m) (pos bg-pos pos)");
  // A box of a formula is no stacking context: it is painted as the block it was above.
  GLAY_BoxMath math{};
  EXPECT_EQ(paint_items(body, sheet, ids, {{31, 2, 3, 4}, {41, 2, 3, 4}}, &math),
      "bg-o bg-m bg-in bg-t bg-after text-in text-t mode0-m mode1-m text-after (pos bg-pos pos)");
  // Their rectangles are physical: from the right edge of a vertical-rl box, 100 wide and 50 high at 30.
  EXPECT_EQ(paint_items(body, sheet + "#m{writing-mode:vertical-rl;height:50px}", ids,
                {{124, 1, 4, 3}, {124, 11, 4, 3}}),
      "bg-o bg-m bg-in bg-t bg-after text-in text-t mode0-m mode1-m text-after (pos bg-pos pos)");
}

// css-position-4, "Painting order": a context's own decorations, its negative contexts, the in-flow blocks'
// decorations, lines, positioned boxes and z-index 0, then positive contexts.
TEST(Paint, AContextIsPaintedInTheSpecifiedSteps) {
  EXPECT_EQ(paint("<div id=up></div><div id=pos></div><div id=b>X</div><div id=under></div>",
                "div{width:10px;height:10px}#up{position:relative;z-index:2}#pos{position:relative}"
                "#under{position:relative;z-index:-1}",
                {"up", "pos", "b", "under"}),
      "[under bg-under under] bg-b text-b (pos bg-pos pos) [up bg-up up]");
}

// A table's style makes one stacking context and is drawn once, by its grid, though the table has a wrapper; its rows, its columns and
// their groups are listed apart from boxes that have backgrounds and borders of their own.
TEST(Paint, ATableIsDrawnOnceAndItsPartsAreNoDecorations) {
  EXPECT_EQ(paint("<table id=t><colgroup id=p><col id=c></colgroup><tbody id=g><tr id=r><td id=d>X</table>",
                "#t{display:table;opacity:.5}#p{display:table-column-group}#c{display:table-column}#g{display:table-row-group}"
                "#r{display:table-row}#d{display:table-cell}", {"t", "p", "c", "g", "r", "d"}),
      "[t bg-t part-p part-c part-g part-r bg-d text-d t]");
}

// The group of a table that is a stacking context is its wrapper's, which has nothing of its own in the list: it has the wrapper's
// fragment, the caption in it, and the chain with the table's transform, which a mask and `backface-visibility` are read by.
TEST(Paint, ATablesGroupIsWhereItsWrapperIs) {
  Page p("<table id=t><caption id=k></caption><tr><td id=d></table>",
      std::string(kBase) + "#t{display:table;border-spacing:0;transform:translateX(5px);margin-left:7px}#k{display:table-caption;height:11px}"
                           "tr{display:table-row}#d{display:table-cell;width:40px;height:20px;padding:0}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"t"}));
  const GLAY_PaintItem * t = nullptr;
  for (size_t i = 0; i < glay_paint_list_count(d.list) && !t; i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
    t = it->kind == GLAY_PAINT_CONTEXT_BEGIN && it->box && glay_box_node(it->box) == p.el("#t") ? it : nullptr;
  }
  ASSERT_NE(t, nullptr);
  ASSERT_NE(t->fragment, nullptr);
  EXPECT_EQ(glay_fragment_box(t->fragment), t->box);
  EXPECT_EQ(glay_unit_to_px(t->rect.x), 7);
  EXPECT_EQ(glay_unit_to_px(t->rect.width), 40);
  EXPECT_EQ(glay_unit_to_px(t->rect.height), 31);
  EXPECT_EQ(d.chain(t), "scroll transform");
}

// The outline of a table goes round its captions too, in Chromium and in Firefox: its wrapper has an item for it, where a caption and the
// grid lie in two fragments each of them, and the grid's says that it has none. A table without captions has the grid's alone.
TEST(Paint, ATableWithCaptionsHasItsOutlineRoundItsWrapper) {
  const std::string css = std::string(kBase) + "#t{display:table;border-spacing:0}caption{display:table-caption;height:11px;margin:2px 0 3px}"
                                               "tr{display:table-row}td{display:table-cell;width:40px;height:20px;padding:0}#m{columns:2;column-gap:0;height:20px;width:200px}";
  const struct {
    const char * html;
    std::vector<std::array<double, 4>> outlines;
    size_t captioned;
  } cases[] = {
      {"<table id=t><caption id=k></caption><tr><td></table>", {{0, 0, 40, 36}}, 1},
      {"<table id=t><tr><td></table>", {}, 0},
      {"<table id=t><caption></caption><caption style='caption-side:bottom'></caption><tr><td></table>", {{0, 0, 40, 52}}, 1},
      {"<div id=m><table id=t><caption></caption><tr><td></table></div>", {{0, 0, 40, 18}, {100, 0, 40, 18}}, 2},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(k.html);
    Page p(k.html, css);
    Context cx(p);
    Painted d;
    ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"t"}));
    std::vector<std::array<double, 4>> outlines;
    size_t captioned = 0;
    for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
      captioned += it->captioned;
      EXPECT_TRUE(!it->captioned || it->kind == GLAY_PAINT_DECORATIONS);
      if (it->kind == GLAY_PAINT_TABLE_OUTLINE) {
        EXPECT_EQ(glay_box_node(it->box), p.el("#t"));
        outlines.push_back({glay_unit_to_px(it->rect.x), glay_unit_to_px(it->rect.y), glay_unit_to_px(it->rect.width), glay_unit_to_px(it->rect.height)});
      }
    }
    EXPECT_EQ(outlines, k.outlines);
    EXPECT_EQ(captioned, k.captioned);
  }
}

// A ::first-letter's box holds its text itself, and is drawn under it: its background would hide the letter.
TEST(Paint, AFirstLetterIsPaintedOverItsOwnBackground) {
  Page p("<p id=p>Hello</p><p id=q><b>World</b></p>", std::string(kBase) + "p::first-letter{background:yellow}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {}));
  std::map<const GLAY_Box *, size_t> under;
  size_t letters = 0;
  for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
    if (it->kind == GLAY_PAINT_DECORATIONS) {
      under[it->box] = i;
    }
    else if (it->kind == GLAY_PAINT_TEXT && glay_box_pseudo(it->box) != 0) {
      letters++;
      EXPECT_EQ(under.count(it->box), 1u) << i;
    }
  }
  EXPECT_EQ(letters, 2u);
}

// CSS Positioned Layout 4, "Painting order": a line's boxes and text are painted in tree order, and a ruby annotation's box is after its
// base's (CSS Ruby 1 says no other order), so its text is over its base and under what follows it.
// A table's parts are painted as its own decorations are: the columns, then the rows with their cells, each before the blocks in the
// cells; and its collapsed borders after all of those (csswg-drafts 11570).
TEST(Paint, ATablesPartsComeFirstAndItsCollapsedBordersLast) {
  const char * const kTable =
      "<table id=t><tbody id=g><tr id=r><td id=a><div id=x>x</div><td id=b><div id=y>y</div><tr id=s><td id=c></tbody>"
      "<colgroup id=h><col id=k><col id=l></table><div id=z>z</div>";
  const std::vector<std::string> ids = {"t", "g", "r", "s", "a", "b", "c", "x", "y", "z", "h", "k", "l", "n", "m"};
  auto words = [&](const std::string & css, const std::string & html) {
    Page page(html.c_str(), (std::string(kBase) + css).c_str());
    Context cx(page, false);
    Painted p;
    p.paint(cx, page, ids);
    return p.words();
  };
  EXPECT_EQ(words("table{border-collapse:collapse;border:1px solid}", kTable),
      "bg-t part-h part-k part-l part-g part-r bg-a bg-b part-s bg-c bg-x bg-y borders-t bg-z text-x text-y text-z");
  // What is under them all the same: a positioned cell, painted later, and the negative one, after the parts of the table that holds it.
  EXPECT_EQ(words("table{border-collapse:collapse;border:1px solid;position:relative;z-index:0}#a{position:relative}#y{position:relative;z-index:-1}",
                kTable),
      "bg-z text-z [t bg-t part-h part-k part-l part-g part-r bg-b part-s bg-c [y bg-y text-y y] borders-t (a bg-a bg-x text-x a) t]");
  // A table in a table: the inner one's borders come before the outer one's.
  EXPECT_EQ(words("table{border-collapse:collapse;border:1px solid}",
                "<table id=t><tr id=r><td id=a><table id=m><tr id=s><td id=b></table><div id=x></div><td id=c></table>"),
      "bg-t part-r bg-a bg-c bg-m part-s bg-b borders-m bg-x borders-t");
  // Nothing makes a stacking context of a column or a column group.
  const std::string plain = words("", kTable);
  for (const char * css : {"opacity:.5", "position:relative;z-index:1", "transform:translate(1px)", "filter:invert(1)", "isolation:isolate"}) {
    EXPECT_EQ(words(std::string("#h,#k{") + css + "}", kTable), plain) << css;
  }
}

TEST(Paint, ARubyAnnotationIsPaintedAtItsBoxsPlaceInTreeOrder) {
  const char * body = "<p id=p><ruby id=r><span id=b>AA</span><rt id=t><i id=i>x</i></rt><span id=c>BB</span><rt id=u>y</rt></ruby>"
                      "<span id=s>C</span></p>";
  const std::vector<std::string> ids = {"b", "t", "i", "c", "u", "s"};
  EXPECT_EQ(paint(body, "", ids), "bg-b text-b bg-t bg-i ann-i bg-c text-c bg-u ann-u bg-s text-s");
  // A positioned annotation is painted with its box: over the line's text, or under it.
  EXPECT_EQ(paint(body, "#t{position:relative}", ids), "bg-b text-b bg-c text-c bg-u ann-u bg-s text-s (t bg-t bg-i ann-i t)");
  EXPECT_EQ(paint(body, "#t{position:relative;z-index:-1}", ids),
      "[t bg-t bg-i ann-i t] bg-b text-b bg-c text-c bg-u ann-u bg-s text-s");
  EXPECT_EQ(paint(body, "#t{opacity:.5}", ids), "bg-b text-b bg-c text-c bg-u ann-u bg-s text-s [t bg-t bg-i ann-i t]");
}

// Each text of an annotation is its own box's (CSS Positioned Layout 4, "Painting order"): one in a positioned box, or under a negative
// `z-index`, is painted with that box and not with the annotation, whose background can cover it.
TEST(Paint, ABoxInARubyAnnotationPaintsItsOwnText) {
  const char * body = "<p id=p><ruby id=r><span id=b>AA</span><rt id=t>x<i id=i>y</i>z</rt></ruby><span id=s>C</span></p>";
  const std::vector<std::string> ids = {"b", "t", "i", "s"};
  EXPECT_EQ(paint(body, "", ids), "bg-b text-b bg-t ann-t bg-i ann-i ann-t bg-s text-s");
  EXPECT_EQ(paint(body, "#i{position:relative}", ids), "bg-b text-b bg-t ann-t ann-t bg-s text-s (i bg-i ann-i i)");
  EXPECT_EQ(paint(body, "#i{position:relative;z-index:-1}", ids), "[i bg-i ann-i i] bg-b text-b bg-t ann-t ann-t bg-s text-s");
  EXPECT_EQ(paint(body, "#t{contain:paint}#i{position:relative;z-index:-1}", ids),
      "[i bg-i ann-i i] bg-b text-b bg-t ann-t ann-t bg-s text-s") << "containment does not apply to an internal ruby box";
}

// CSS Positioned Layout 3, 3.3: an annotation is moved by its own box and the boxes that is in, not by its base.
TEST(Paint, ARubyAnnotationIsMovedByItsOwnBoxes) {
  auto at = [](const std::string & sheet) {
    Page p("<p id=p><ruby id=r><span id=b>AA</span><rt id=t>x</rt></ruby></p>", std::string(kBase) + "p{margin:0}" + sheet);
    Context cx(p);
    Painted painted;
    painted.paint(cx, p, {"t"});
    const GLAY_PaintItem * it = testing::Test::HasFatalFailure() ? nullptr : painted.first("t", GLAY_PAINT_ANNOTATION);
    GLAY_TextAnnotation a;
    if (!it || !glay_text_annotation(it->fragment, it->annotation, &a)) {
      ADD_FAILURE() << "no annotation";
      return std::vector<double>();
    }
    return std::vector<double>{glay_unit_to_px(it->rect.x), glay_unit_to_px(it->rect.y), a.dx, a.dy};
  };
  std::vector<double> still = at(""), base = at("#b{position:relative;left:3px;top:2px}"),
                      own = at("#r{position:relative;left:3px;top:1px}#t{position:relative;left:5px;top:7px}");
  ASSERT_EQ(still.size(), 4u);
  ASSERT_EQ(own.size(), 4u);
  EXPECT_EQ(base, still);
  EXPECT_EQ(own, (std::vector<double>{still[0] + 8, still[1] + 8, 8, 8}));
}

// Text is moved by every relative inline box it is in. The first run of the line is the innermost box's, which asks
// about every box above it before the others do; the items are listed outermost first.
TEST(Paint, TextIsMovedByEveryRelativeInlineBoxAroundIt) {
  Page p("<p id=p><span id=a><span id=b><span id=c><span id=e>EE</span>c</span>b</span>a</span></p>",
      std::string(kBase) + "p{margin:0}span{position:relative}#a{left:1px;top:1px}#b{left:2px;top:2px}"
                           "#c{left:4px;top:4px}#e{left:8px;top:8px}");
  Context cx(p);
  Painted painted;
  ASSERT_NO_FATAL_FAILURE(painted.paint(cx, p, {"p"}));
  std::vector<Rect> runs;
  for (size_t i = 0; i < glay_paint_list_count(painted.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(painted.list, i);
    if (it->kind == GLAY_PAINT_TEXT) {
      runs.push_back(R(glay_unit_to_px(it->rect.x), glay_unit_to_px(it->rect.y), glay_unit_to_px(it->rect.width),
          glay_unit_to_px(it->rect.height)));
    }
  }
  ASSERT_EQ(runs.size(), 4u);
  EXPECT_EQ(runs[3], R(15, 15, 20, 10));
  EXPECT_EQ(runs[2], R(27, 7, 10, 10));
  EXPECT_EQ(runs[1], R(33, 3, 10, 10));
  EXPECT_EQ(runs[0], R(41, 1, 10, 10));
}

// Each item names the step of the algorithm it is drawn in.
TEST(Paint, ItemsNameTheirStep) {
  Page p("<div id=up></div><div id=pos></div><div id=b>X</div><div id=under></div>",
      std::string(kBase) +
          "div{width:10px;height:10px}#up{position:relative;z-index:2}#pos{position:relative}"
          "#under{position:relative;z-index:-1}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"up", "pos", "b", "under"}));
  auto phase = [&d](const char * n, GLAY_PaintKind kind) {
    const GLAY_PaintItem * it = d.first(n, kind);
    return it ? static_cast<int>(it->phase) : 0;
  };
  EXPECT_EQ(phase("under", GLAY_PAINT_CONTEXT_BEGIN), GLAY_PAINT_PHASE_NEGATIVE);
  EXPECT_EQ(phase("under", GLAY_PAINT_DECORATIONS), GLAY_PAINT_PHASE_ROOT);
  EXPECT_EQ(phase("b", GLAY_PAINT_DECORATIONS), GLAY_PAINT_PHASE_BLOCKS);
  EXPECT_EQ(phase("pos", GLAY_PAINT_CONTAINER_BEGIN), GLAY_PAINT_PHASE_POSITIONED);
  EXPECT_EQ(phase("up", GLAY_PAINT_CONTEXT_BEGIN), GLAY_PAINT_PHASE_POSITIVE);
}

// Negative contexts by z-index then tree order, and positive ones likewise; a positioned box inside a positioned box
// with `z-index: auto` is its context's, not that box's.
TEST(Paint, ContextsAreOrderedByZIndexThenTree) {
  EXPECT_EQ(paint("<div id=a><div id=in></div></div><div id=b></div><div id=c></div><div id=d></div>",
                "div{position:relative;width:10px;height:10px}#a{z-index:auto}#in{z-index:3}#b{z-index:3}#c{z-index:-1}"
                "#d{z-index:-2}",
                {"a", "in", "b", "c", "d"}),
      "[d bg-d d] [c bg-c c] (a bg-a a) [in bg-in in] [b bg-b b]");
}

// A flex container's items are painted in order-modified document order (CSS Flexbox 1, 4.2), their boxes and their stacking
// contexts alike.
TEST(Paint, FlexItemsArePaintedInOrderModifiedOrder) {
  EXPECT_EQ(paint("<div id=f><div id=a></div><div id=b></div><div id=c></div></div>",
                "#f{display:flex}#f>div{width:10px;height:10px;background:red}#a{order:2}#c{order:-1}",
                {"f", "a", "b", "c"}),
      paint("<div id=f><div id=c></div><div id=b></div><div id=a></div></div>",
          "#f{display:flex}#f>div{width:10px;height:10px;background:red}", {"f", "a", "b", "c"}));
  EXPECT_EQ(paint("<div id=f><div id=a></div><div id=b></div></div>",
                "#f{display:flex}#f>div{position:relative;z-index:1;width:10px;height:10px;background:red}#a{order:1}", {"f", "a", "b"}),
      paint("<div id=f><div id=b></div><div id=a></div></div>",
          "#f{display:flex}#f>div{position:relative;z-index:1;width:10px;height:10px;background:red}", {"f", "a", "b"}));
}

// An inline block is painted as one, where it is in its line: its block and its text do not interleave with the
// line's.
TEST(Paint, AnAtomicInlineIsPaintedWhereItIsInItsLine) {
  EXPECT_EQ(paint("<div id=l>X<span id=ib><div id=in>X</div></span><span id=s>X</span></div>",
                "#ib{display:inline-block}#in{width:10px;height:10px}", {"l", "ib", "in", "s"}),
      "bg-l text-l (ib bg-ib bg-in text-in ib) bg-s text-s");
}

// An outside marker is placed after its list item's content and painted before it (both pinned browsers).
TEST(Paint, AnOutsideMarkerIsUnderItsItemsContent) {
  const char * body = "<ul><li id=l>X<span id=ib>X</span></li></ul>";
  const std::string under = paint(body, "#ib{display:inline-block}", {"l", "ib"});
  Page p(body, std::string(kBase) + "#ib{display:inline-block}");
  Context cx(p);
  Painted painted;
  ASSERT_NO_FATAL_FAILURE(painted.paint(cx, p, {"l"}));
  size_t marker = SIZE_MAX, text = SIZE_MAX;
  for (size_t i = 0; i < glay_paint_list_count(painted.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(painted.list, i);
    if (it->kind == GLAY_PAINT_TEXT) {
      const bool is_marker = it->box && glay_box_parent(it->box) && glay_box_pseudo(it->box) == GLAY_PSEUDO_MARKER;
      size_t & at = is_marker ? marker : text;
      at = at == SIZE_MAX ? i : at;
    }
  }
  ASSERT_NE(marker, SIZE_MAX) << under;
  ASSERT_NE(text, SIZE_MAX);
  EXPECT_LT(marker, text);
}

// Each of the ways CSS makes a stacking context, told apart by where a negative-z descendant is painted: after the
// box's own background when the box is a context, before it when not.
TEST(Paint, EveryStackingContextTriggerMakesOne) {
  struct Case {
    const char * css;
    bool context;
  };
  // `content-visibility: auto` is in the corpus alone: without a view source its contents are not relevant to the user
  // (CSS Containment 2, 4.1), so there is nothing in it to order.
  const Case cases[] = {
      {"", false},
      {"position:relative", false},
      {"position:absolute", false},
      {"z-index:1", false}, // not positioned
      {"position:relative;z-index:0", true},
      {"position:relative;z-index:1", true},
      {"position:fixed", true},
      {"position:sticky", true},
      {"opacity:0.5", true},
      {"opacity:50%", true},
      {"opacity:1", false},
      {"opacity:2", false},
      {"transform:none", false},
      {"transform:translateX(0)", true},
      {"translate:0", true},
      {"rotate:0deg", true},
      {"scale:1", true},
      {"offset-path:path('M0 0 L1 1')", true},
      {"perspective:none", false},
      {"perspective:100px", true},
      {"transform-style:preserve-3d", true},
      {"filter:none", false},
      {"filter:blur(0)", true},
      {"backdrop-filter:blur(1px)", true},
      {"mix-blend-mode:normal", false},
      {"mix-blend-mode:multiply", true},
      {"isolation:auto", false},
      {"isolation:isolate", true},
      {"clip-path:none", false},
      {"clip-path:inset(0)", true},
      {"mask-image:none", false},
      {"mask-image:linear-gradient(red,blue)", true},
      {"mask-image:none, url(a.png)", true},
      {"mask-border-source:url(a.png)", true},
      {"contain:none", false},
      {"contain:size", false},
      {"contain:style", false},
      {"contain:layout", true},
      {"contain:paint", true},
      {"contain:content", true},
      {"contain:strict", true},
      {"content-visibility:visible", false},
      {"container-type:size", false},
      {"container-type:inline-size", false},
      {"will-change:auto", false},
      {"will-change:color", false},
      {"will-change:opacity", true},
      {"will-change:transform", true},
      {"will-change:translate", true},
      {"will-change:rotate", true},
      {"will-change:scale", true},
      {"will-change:offset-path", true},
      {"will-change:perspective", true},
      {"will-change:transform-style", true},
      {"will-change:filter", true},
      {"will-change:backdrop-filter", true},
      {"will-change:mix-blend-mode", true},
      {"will-change:isolation", true},
      {"will-change:clip-path", true},
      {"will-change:mask-image", true},
      {"will-change:mask-border-source", true},
      {"will-change:contain", true},
      {"will-change:content-visibility", false}, // as both pinned browsers,
      {"will-change:position", true},
      {"will-change:z-index", false},
      {"position:relative;will-change:z-index", true},
      {"view-transition-name:none", false},
      {"view-transition-name:x", true},
      {"will-change:view-transition-name", true},
  };
  for (const Case & c : cases) {
    SCOPED_TRACE(c.css);
    std::string got = paint("<div id=a><div id=n></div></div>",
        std::string("#a{width:10px;height:10px;") + c.css + "}#n{position:relative;z-index:-1;width:1px;height:1px}",
        {"a", "n"});
    size_t a = got.find("bg-a"), n = got.find("bg-n");
    ASSERT_NE(a, std::string::npos) << got;
    ASSERT_NE(n, std::string::npos) << got;
    EXPECT_EQ(a < n, c.context) << got;
  }
}

// `z-index` applies to an item of a flex or a grid container, and so does naming it in `will-change`.
TEST(Paint, WillChangeZIndexMakesAContextOfAnItem) {
  for (const char * outer : {"flex", "inline-flex", "grid", "inline-grid", "block"}) {
    SCOPED_TRACE(outer);
    std::string got = paint("<div id=o><div id=a><div id=n></div></div></div>",
        std::string("#o{display:") + outer + "}#a{width:10px;height:10px;will-change:z-index}#n{position:relative;z-index:-1;width:1px;height:1px}",
        {"a", "n"});
    size_t a = got.find("bg-a"), n = got.find("bg-n");
    ASSERT_NE(a, std::string::npos) << got;
    ASSERT_NE(n, std::string::npos) << got;
    EXPECT_EQ(a < n, std::string(outer) != "block") << got;
  }
}

// A non-atomic inline box is not transformable and has no containment; opacity and filter still apply to it.
TEST(Paint, AnInlineBoxTakesOnlyWhatAppliesToIt) {
  auto context = [](const std::string & css) {
    std::string got = paint("<div id=d><span id=a>X<span id=n>X</span></span></div>",
        "#d{width:100px}#a{" + css + "}#n{position:relative;z-index:-1}", {"a", "n"});
    return got.find("[a") != std::string::npos;
  };
  EXPECT_FALSE(context("transform:translateX(1px)"));
  EXPECT_FALSE(context("contain:paint"));
  EXPECT_FALSE(context("perspective:10px"));
  EXPECT_TRUE(context("opacity:0.5"));
  EXPECT_TRUE(context("position:relative;z-index:0"));
}

// `backface-visibility: hidden` makes a context only in a 3D rendering context (css-transforms-2).
TEST(Paint, BackfaceVisibilityCountsInA3dRenderingContext) {
  auto context = [](const std::string & outer) {
    std::string got = paint("<div id=o><div id=a></div></div>",
        "#o{" + outer + "}#a{backface-visibility:hidden;height:10px}", {"o", "a"});
    return got.find("[a") != std::string::npos;
  };
  EXPECT_FALSE(context(""));
  EXPECT_TRUE(context("transform-style:preserve-3d"));
}

// The chains: a scrollport moves what is in it, `overflow: clip` clips it, a transform and a perspective map it, and a
// sticky box's shift is its own; a fixed box is in none of its ancestors'.
TEST(Paint, ItemsAreDrawnThroughTheirAncestorsChains) {
  Page p("<div id=sc><div id=s></div><div id=cl><div id=t><div id=f></div></div></div></div>"
         "<div id=pe><div id=m></div></div>",
      std::string(kBase) +
          "#sc{overflow:scroll;width:100px;height:50px}#s{position:sticky;top:0;height:10px}"
          "#cl{overflow:clip;width:50px;height:20px}#t{transform:translateX(5px);height:10px}"
          "#f{position:fixed;width:5px;height:5px}#pe{perspective:100px}#m{transform:rotateY(10deg);height:10px}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"sc", "s", "cl", "t", "f", "pe", "m"}));
  EXPECT_EQ(d.chain(d.first("sc", GLAY_PAINT_DECORATIONS)), "scroll"); // the viewport's
  EXPECT_EQ(d.chain(d.first("s", GLAY_PAINT_DECORATIONS)), "scroll scroll sticky");
  EXPECT_EQ(d.chain(d.first("cl", GLAY_PAINT_DECORATIONS)), "scroll scroll");
  EXPECT_EQ(d.chain(d.first("t", GLAY_PAINT_DECORATIONS)), "scroll scroll clip transform");
  // A transformed box holds its fixed descendants: they are clipped and scrolled with it.
  EXPECT_EQ(d.chain(d.first("f", GLAY_PAINT_DECORATIONS)), "scroll scroll clip transform");
  EXPECT_EQ(d.chain(d.first("m", GLAY_PAINT_DECORATIONS)), "scroll transform transform");
}

// A table's `overflow` cuts a cell's content at the grid's padding box, and at the edges of the wrapper, captions among them, what that contains.
TEST(Paint, ATablesOverflowIsItsWrappersToo) {
  Page p("<div id=t><div id=c></div><i id=f></i><div id=d><b id=k></b></div></div><div id=u><i id=g></i></div><div id=s><i id=h></i></div>",
      std::string(kBase) + "#t,#u,#s{display:table;width:80px;height:50px;border:5px solid;box-sizing:border-box}#t,#s{position:relative}#t,#u{overflow:hidden}#s{overflow:auto}"
                           "#c{display:table-caption;height:20px}#d{display:table-cell}#k{display:block;height:10px;width:10px;background:red}"
                           "i{position:absolute;top:0;left:0;width:120px;height:90px;background:red}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"f", "k", "g", "h"}));
  EXPECT_EQ(d.chain(d.first("f", GLAY_PAINT_DECORATIONS)), "scroll clip");
  EXPECT_EQ(d.chain(d.first("k", GLAY_PAINT_DECORATIONS)), "scroll clip clip");
  EXPECT_EQ(d.chain(d.first("g", GLAY_PAINT_DECORATIONS)), "scroll"); // the table is not its containing block
  EXPECT_EQ(d.chain(d.first("h", GLAY_PAINT_DECORATIONS)), "scroll"); // `auto` is `visible` on a table
  const GLAY_PaintNode * n = glay_paint_list_node(d.list, d.first("f", GLAY_PAINT_DECORATIONS)->node);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(n->rect.width), 80);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(n->rect.height), 70);
}

// A float in a line-clamp container is clipped at the container's block-end content edge and at no other (CSS Overflow 4): a
// node of the container's, outside a transform between the two; the container's own text is not clipped.
TEST(Paint, AFloatInALineClampIsClippedAtTheContainersContentEdge) {
  Page p("<div id=a><div id=t><i id=f></i>x x x</div></div><div id=v><i id=g></i>x x x</div>",
      std::string(kBase) + "#a,#v{line-clamp:1;width:10px;padding:3px;font:10px/10px Ahem}#t{transform:translateX(5px)}"
                           "i{float:left;width:4px;height:60px;background:red}#v{writing-mode:vertical-lr;height:10px}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"a", "t", "f", "v", "g"}));
  EXPECT_EQ(d.chain(d.first("f", GLAY_PAINT_DECORATIONS)), "scroll clip transform");
  EXPECT_EQ(d.chain(d.first("t", GLAY_PAINT_DECORATIONS)), "scroll transform");
  EXPECT_EQ(d.chain(d.first("g", GLAY_PAINT_DECORATIONS)), "scroll clip");
  const GLAY_PaintItem * a = d.first("a", GLAY_PAINT_DECORATIONS), * v = d.first("v", GLAY_PAINT_DECORATIONS);
  const GLAY_PaintNode * n = glay_paint_list_node(d.list, d.first("f", GLAY_PAINT_DECORATIONS)->node);
  n = glay_paint_list_node(d.list, n->parent);
  EXPECT_FALSE(n->clip_x);
  EXPECT_TRUE(n->clip_y);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(n->rect.y) + glay_unit_to_px(n->rect.height),
      glay_unit_to_px(a->rect.y) + glay_unit_to_px(a->rect.height) - 3);
  n = glay_paint_list_node(d.list, d.first("g", GLAY_PAINT_DECORATIONS)->node);
  EXPECT_TRUE(n->clip_x);
  EXPECT_FALSE(n->clip_y);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(n->rect.x) + glay_unit_to_px(n->rect.width),
      glay_unit_to_px(v->rect.x) + glay_unit_to_px(v->rect.width) - 3);
}

// `continue: discard` ends a box's content at a forced break, and clips nothing: neither a float beside the lines nor one among blocks.
TEST(Paint, AFloatInWhatIsDiscardedAfterALineIsNotClipped) {
  Page p("<div id=a><i id=f></i>x x x</div><div id=b class=c>x<i id=g></i></div><div class=c><p>x</p><i id=h></i></div>",
      std::string(kBase) + "#a{continue:discard;max-lines:1;width:10px;font:10px/10px Ahem}i{float:left;width:4px;height:60px;background:red}"
                           ".c{continue:discard;columns:3;font:10px/10px Ahem}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"a", "f", "g", "h"}));
  for (const char * id : {"f", "g", "h"}) {
    EXPECT_EQ(d.chain(d.first(id, GLAY_PAINT_DECORATIONS)), "scroll") << id;
  }
}

// A preserve-3d box with no transform has a node where a plane of its own is needed: under its parent's perspective, in the context
// of its parent, and as the root of a context under a chain that does not flatten. Elsewhere it has none.
TEST(Paint, APreserve3dBoxWithoutATransformHasANodeWhereItIsAPlane) {
  Page p("<div id=pe><div id=r><div id=m></div></div></div><div id=t><div id=i></div></div>"
         "<div id=q><div id=o><div id=n></div></div></div><div id=alone><div id=k></div></div>",
      std::string(kBase) + "div{height:10px}#pe{perspective:100px}#r,#m,#i,#n,#alone,#k{transform-style:preserve-3d}"
                           "#t{perspective:100px;transform-style:preserve-3d}#q{perspective:100px}#o{transform:rotateY(9deg)}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"r", "m", "i", "n", "alone", "k"}));
  EXPECT_EQ(d.chain(d.first("r", GLAY_PAINT_DECORATIONS)), "scroll transform transform");
  EXPECT_EQ(d.chain(d.first("m", GLAY_PAINT_DECORATIONS)), "scroll transform transform transform"); // it extends #r's context
  EXPECT_EQ(d.chain(d.first("i", GLAY_PAINT_DECORATIONS)), "scroll transform transform");
  EXPECT_EQ(d.chain(d.first("n", GLAY_PAINT_DECORATIONS)), "scroll transform transform transform");
  EXPECT_EQ(d.chain(d.first("alone", GLAY_PAINT_DECORATIONS)), "scroll");
  EXPECT_EQ(d.chain(d.first("k", GLAY_PAINT_DECORATIONS)), "scroll transform");
  const GLAY_PaintNode * own = glay_paint_list_node(d.list, d.first("n", GLAY_PAINT_DECORATIONS)->node);
  EXPECT_TRUE(own->flattens); // #n is the root of a context under #o, which does not preserve 3D
  EXPECT_EQ(own->matrix.m[0], 1.0);
  EXPECT_EQ(own->matrix.m[11], 0.0);
}

// The root of a context under a flat box of a tilted plane has a node: its depth is not that plane's. Under one that is only moved it needs
// none. A table is one element, though it has two boxes: its rows are in the context it is in, and seen through its perspective.
TEST(Paint, ATiltedPlaneAndATableAreNotPartsOfTheContextBelow) {
  Page p("<div id=o class=p><div><div id=n class=p></div></div></div><div id=q class=p><div><div id=m class=p></div></div></div>"
         "<table id=t class=p><tbody id=g class=p><tr id=r></tbody></table><table id=v><tbody id=h class=x><tr></tbody></table>",
      std::string(kBase) + "div{height:10px}.p{transform-style:preserve-3d}#o{transform:rotateX(9deg)}#q{transform:translateX(9px)}#t,#v{display:table}"
                           "tbody{display:table-row-group}tr{display:table-row}#v{perspective:100px}.x{transform:rotateX(9deg)}#t{transform:rotateX(9deg)}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"n", "m", "g", "h"}));
  EXPECT_EQ(d.chain(d.first("n", GLAY_PAINT_DECORATIONS)), "scroll transform transform");
  EXPECT_EQ(d.chain(d.first("m", GLAY_PAINT_DECORATIONS)), "scroll transform");
  EXPECT_EQ(d.chain(d.first("g", GLAY_PAINT_TABLE_PART)), "scroll transform transform"); // it extends the table's context
  EXPECT_EQ(d.chain(d.first("h", GLAY_PAINT_TABLE_PART)), "scroll transform transform"); // the perspective and its own
}

// A box whose `will-change` names `transform` is a plane of the 3D rendering context it is in, and of none elsewhere.
TEST(Paint, AWillChangeTransformIsAPlaneOfItsContext) {
  Page p("<div id=o><div id=a></div><div id=b></div></div><div id=c></div>",
      std::string(kBase) + "div{height:10px}#o{transform-style:preserve-3d}#a,#c{will-change:transform}#b{will-change:opacity}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"a", "b", "c"}));
  EXPECT_EQ(d.chain(d.first("a", GLAY_PAINT_DECORATIONS)), "scroll transform");
  EXPECT_EQ(d.chain(d.first("b", GLAY_PAINT_DECORATIONS)), "scroll");
  EXPECT_EQ(d.chain(d.first("c", GLAY_PAINT_DECORATIONS)), "scroll");
}

TEST(Paint, AFixedBoxIsInNoneOfItsAncestorsChains) {
  Page p("<div id=sc><div id=f></div></div>",
      std::string(kBase) + "#sc{overflow:scroll;width:100px;height:50px}#f{position:fixed;width:5px;height:5px}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"sc", "f"}));
  EXPECT_EQ(d.chain(d.first("f", GLAY_PAINT_DECORATIONS)), "");
}

// CSS Masking 1, "clip": it clips an absolutely positioned box and every descendant, whatever draws it and wherever its containing
// block is; em is the element's, `auto` the border box's edge.
TEST(Paint, ThePropertyClipIsInTheChainOfEveryDescendant) {
  Page p("<div id=sc><div id=o><div id=c><div id=a></div><div id=f><div id=g></div></div></div></div></div>"
         "<div id=z><div id=t><div id=n><div id=h></div></div></div></div><div id=r></div><div id=e></div>",
      std::string(kBase) +
          "#sc{overflow:scroll;width:100px;height:50px}#o{position:absolute;clip:rect(auto,auto,auto,auto);left:3px;top:1px;width:9px;height:8px}"
          "#c{position:absolute;clip:rect(1em,30px,20px,-4px);font-size:5px;left:7px;top:9px;width:40px;height:40px}"
          "#a{position:absolute;z-index:1;width:5px;height:5px}#f{position:fixed;clip:rect(0,1px,1px,0);width:5px;height:5px}"
          "#z{position:absolute;clip:rect(0 9px 9px 0)}#t{transform:scale(2)}#n{position:absolute;opacity:0.5;clip:rect(0,2px,2px,0)}"
          "#h{position:fixed;width:3px;height:3px}#r{position:relative;height:4px;clip:rect(0,0,0,0)}"
          "#e{position:absolute;width:9px;height:9px;clip:rect(5px,1px,2px,4px)}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"sc", "o", "c", "a", "f", "g", "z", "t", "n", "h", "r", "e"}));
  auto node = [&](const char * id) { return glay_paint_list_node(d.list, d.first(id, GLAY_PAINT_DECORATIONS)->node); };
  auto rect = [](const GLAY_PaintNode * n) {
    return std::vector<double>{glay_unit_to_px(n->rect.x), glay_unit_to_px(n->rect.y), glay_unit_to_px(n->rect.width), glay_unit_to_px(n->rect.height)};
  };
  using V = std::vector<double>;
  EXPECT_EQ(d.chain(d.first("c", GLAY_PAINT_DECORATIONS)), "scroll rect rect"); // #sc is no containing block of #o
  EXPECT_EQ(d.chain(d.first("a", GLAY_PAINT_DECORATIONS)), "scroll rect rect");
  EXPECT_EQ(rect(node("a")), (V{6, 15, 34, 15})); // at 10, 10
  EXPECT_EQ(rect(node("o")), (V{3, 1, 9, 8}));
  // Of the viewport, and clipped by both: placed as the ancestors are, which scroll and it does not.
  EXPECT_EQ(d.chain(d.first("f", GLAY_PAINT_DECORATIONS)), "rect rect rect");
  EXPECT_EQ(d.chain(d.first("g", GLAY_PAINT_DECORATIONS)), "rect rect rect");
  const GLAY_PaintNode * inner = glay_paint_list_node(d.list, node("f")->parent);
  EXPECT_EQ(rect(inner), (V{6, 15, 34, 15}));
  EXPECT_EQ(inner->space, glay_paint_list_node(d.list, node("a")->parent) - glay_paint_list_node(d.list, 0));
  EXPECT_EQ(node("f")->space, node("f")->parent);
  // The clip between a fixed box and the transformed box that holds it; the one above that is in the holder's chain.
  EXPECT_EQ(d.chain(d.first("h", GLAY_PAINT_DECORATIONS)), "scroll rect transform rect");
  EXPECT_TRUE(node("h")->grouped); // #n is a stacking context
  EXPECT_FALSE(node("a")->grouped);
  EXPECT_EQ(d.chain(d.first("r", GLAY_PAINT_DECORATIONS)), "scroll"); // relative: `clip` does not apply
  EXPECT_EQ(rect(node("e")), (V{4, 59, 0, 0})); // the edges are the wrong way round: nothing is left
}

// CSS Viewport 1, #zoom-property: every length of the element is scaled, the offsets of `clip` with its size.
TEST(Paint, TheOffsetsOfClipAreZoomed) {
  Page p("<div id=a></div><div id=b><div id=c></div></div>",
      std::string(kBase) +
          "div{position:absolute;left:0;top:0;width:20px;height:20px}#a,#c{clip:rect(1px,9px,8px,2px)}#a,#b{zoom:2}#c{zoom:1.5}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"a", "b", "c"}));
  auto rect = [&](const char * id) {
    const GLAY_PaintNode * n = glay_paint_list_node(d.list, d.first(id, GLAY_PAINT_DECORATIONS)->node);
    return std::vector<double>{glay_unit_to_px(n->rect.x), glay_unit_to_px(n->rect.y), glay_unit_to_px(n->rect.width), glay_unit_to_px(n->rect.height)};
  };
  using V = std::vector<double>;
  EXPECT_EQ(rect("a"), (V{4, 2, 14, 14}));
  EXPECT_EQ(rect("c"), (V{6, 3, 21, 21}));
}

// Every group that begins ends, in order, and every item of a list is read back by its index.
TEST(Paint, GroupsNestAndAccessorsAreBounded) {
  Page p("<div id=a><div id=b></div></div>",
      std::string(kBase) + "#a{position:relative;z-index:1}#b{position:absolute;width:1px;height:1px}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"a", "b"}));
  std::vector<const GLAY_Box *> open;
  for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
    ASSERT_NE(it, nullptr);
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN || it->kind == GLAY_PAINT_CONTAINER_BEGIN) {
      open.push_back(it->box);
    }
    else if (it->kind == GLAY_PAINT_CONTEXT_END || it->kind == GLAY_PAINT_CONTAINER_END) {
      ASSERT_FALSE(open.empty());
      EXPECT_EQ(open.back(), it->box);
      open.pop_back();
    }
  }
  EXPECT_TRUE(open.empty());
  EXPECT_EQ(glay_paint_list_item(d.list, glay_paint_list_count(d.list)), nullptr);
  EXPECT_EQ(glay_paint_list_node(d.list, glay_paint_list_node_count(d.list)), nullptr);
  EXPECT_EQ(glay_paint_list_count(nullptr), 0u);
  EXPECT_EQ(glay_paint_list_node_count(nullptr), 0u);
  EXPECT_EQ(glay_paint_list_item(nullptr, 0), nullptr);
  EXPECT_EQ(glay_paint_list_node(nullptr, 0), nullptr);
  glay_paint_list_destroy(nullptr);
}

TEST(Paint, ArgumentsAreChecked) {
  Page p("", kBase);
  Context cx(p);
  GLAY_PaintList * list = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_paint_list(cx.c, nullptr, &list, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(list, nullptr);
  EXPECT_EQ(glay_context_paint_list(nullptr, nullptr, &list, nullptr), GLAY_ERR_INVALID);
}

// CSS Regions 1, "flow-from": "Since each CSS Region creates a new stacking context, it is clear that each fragment is rendered separately", and
// each fragment of an element with a stacking context of its own "is separately contained in the stacking context created by the CSS Region".
TEST(Paint, WhatARegionShowsIsPaintedInItsStackingContext) {
  const std::string sheet = ".x{flow-into:x} .y{flow-into:y} .r{flow-from:x;width:10px} .q{flow-from:y} #r{height:20px}";
  EXPECT_EQ(paint("<div id=a class=x><div id=o style='opacity:.5;word-break:break-all'>XXX</div><div id=n style='position:relative;z-index:-1'>Y</div></div>"
                  "<div id=r class=r></div><div id=s class=r></div><div id=z>Z</div>", sheet, {"a", "o", "n", "r", "s", "z"}),
      "bg-z text-z [r bg-r bg-a [o bg-o text-o text-o o] r] [s bg-s [n bg-n text-n n] bg-a [o bg-o text-o o] s]");
  // A region in the second region's part of a flow, and in it a box whose place in its tables and items is not its tree's.
  EXPECT_EQ(paint("<div id=a class=x style='word-break:break-all'>XX<div id=q class=q style='break-before:region'></div></div><div id=b class=y><div id=u style='position:relative'>W</div>"
                  "<div style='display:flex;width:20px'><div id=v style='order:1'>V</div><div id=w>U</div></div></div>"
                  "<div id=r class=r></div><div id=s class=r></div>", sheet, {"a", "b", "q", "r", "s", "u", "v", "w"}),
      "[r bg-r bg-a text-a text-a r] [s bg-s bg-a [q bg-q bg-b (w bg-w text-w w) (v bg-v text-v v) (u bg-u text-u u) q] s]");
  // One fixed to the viewport is painted with its flow's first region. (Whether it breaks is refused by name for now.)
  Page p("<div id=a class=x>X<div id=f style='position:fixed;top:0'>F</div></div><div id=r class=r style='z-index:1;position:relative'></div>"
         "<div id=p style='position:relative'></div>", std::string(kBase) + sheet);
  Context cx(p, false);
  Painted d;
  d.paint(cx, p, {"a", "f", "p", "r"});
  EXPECT_EQ(d.words(), "(p bg-p p) [r bg-r bg-a text-a [f bg-f text-f f] r]");
}

// A region that columns divide, or that has columns, is painted as a stacking context of the same style that has the same content: what of a
// box of the flow is in several of its fragments is one group.
TEST(Paint, ARegionInSeveralColumnsIsPaintedAsADiv) {
  const std::string in[] = {"<div id=a>X X X X</div>", "<div id=a><div id=o style='opacity:.5'>X X X</div>Y</div>",
      "<div id=a><b id=n style='position:relative;z-index:-1'>X X</b> X X</div>", "<div id=a>X<div id=o style='position:relative;z-index:1'><p id=n>X <b style='position:relative;z-index:-1'>X</b></p><p id=u>X</p></div></div>",
      "<div id=a>X<div id=o style='opacity:.5'><p id=n>X X</p><p id=u>X</p></div></div>"};
  const std::string around[][2] = {{"<div style='columns:4;column-fill:auto;height:20px;width:200px'>", "width:10px"}, {"<div>", "columns:4;column-fill:auto;height:20px;width:200px;column-rule:2px solid"},
      {"<div style='columns:2;column-fill:auto;height:20px;width:100px;column-gap:0'>", "columns:2;column-gap:0;column-fill:auto"}};
  for (const std::string & k : in) {
    for (const auto & w : around) {
      const std::string sheet = "p{margin:0} .x{flow-into:x} .r{flow-from:x}";
      const std::string want = paint(w[0] + "<div id=r style='isolation:isolate;" + w[1] + "'>" + k + "</div></div>", sheet, {"a", "n", "o", "r", "u"});
      EXPECT_NE(want.find("bg-a"), std::string::npos) << want;
      EXPECT_EQ(paint("<div class=x>" + k + "</div>" + w[0] + "<div id=r class=r style='" + w[1] + "'></div></div>", sheet, {"a", "n", "o", "r", "u"}), want) << k << w[0] << w[1];
    }
  }
}

// The fragment boxes of an element (CSS Overflow 5) are boxes of it as others are: what is in them is in the stacking context round them, but where
// the element's style makes one, which each of its boxes is.
TEST(Paint, WhatAFragmentBoxShowsIsInTheStackingContextRoundIt) {
  const std::string body = "<div id=a><div id=n style='position:relative;z-index:-1'>Y</div><div id=o>X</div></div><div id=z>Z</div>";
  const std::string sheet = "#a{continue:fragments;width:10px;height:10px;line-height:10px}";
  EXPECT_EQ(paint(body, sheet, {"a", "n", "o", "z"}), "[n bg-n text-n n] bg-a bg-a bg-o bg-z text-o text-z");
  EXPECT_EQ(paint(body, sheet + "#a{opacity:.5}", {"a", "n", "o", "z"}), "bg-z text-z [a bg-a [n bg-n text-n n] a] [a bg-a bg-o text-o a]");
}

// Every allocation of a paint list failed in turn: it says so and leaves nothing behind.
TEST(Paint, EveryAllocationFailureIsReported) {
  Page p("<div id=a><div id=b>XX <span style='position:relative'>XX</span></div></div>"
         "<div style='overflow:scroll;height:20px'><div style='position:sticky;top:0;height:5px'></div>"
         "<div style='transform:scale(2);height:40px'><span style='display:inline-block'>X</span></div></div>"
         "<div style='columns:2;column-fill:auto;height:9px'><div style='opacity:.5'><div style='position:relative;height:15px'></div></div></div>"
         "<div class=l>X <i style='position:relative'>X XXXXX<b style='position:absolute'></b></i></div>"
         "<div class=x>X <i style='opacity:.5'>X</i></div><div class=r style='width:10px;height:10px'></div><div class=r></div>"
         "<div style='continue:fragments;height:10px;line-height:10px'>X<br>X</div>",
      std::string(kBase) + "#a{position:relative;z-index:1} .x{flow-into:x} .r{flow-from:x} .l{width:30px} .l::first-line{opacity:.5}");
  Budget budget;
  GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  o.allocator = &a;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
  size_t whole = 0;
  long failures = 0;
  for (long k = 0; !whole && k < 100000; k++) {
    GLAY_PaintList * list = nullptr;
    GLAY_Error e{};
    long live = budget.live;
    budget.fail_at = budget.count + k;
    GLAY_Result r = glay_context_paint_list(c, res, &list, &e);
    budget.fail_at = -1;
    if (r == GLAY_OK) {
      whole = glay_paint_list_count(list);
    }
    else {
      EXPECT_EQ(r, GLAY_ERR_OOM) << k;
      EXPECT_EQ(list, nullptr) << k;
      failures++;
    }
    glay_paint_list_destroy(list);
    EXPECT_EQ(budget.live, live) << k;
  }
  EXPECT_GT(whole, 0u);
  EXPECT_GT(failures, 5);
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  EXPECT_EQ(budget.live, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// A block that breaks an inline box is the inline box's child, not the child of the block around it: it takes part in no
// 3D rendering context of that block and is seen through no perspective of it (CSS Transforms 2, 4 and 7).
TEST(Paint, ABlockInASplitInlineBoxFlattensAndHasNoPerspective) {
  Page p("<div id=o><span><div id=n></div></span></div><div id=q><span><div id=m></div></span></div>",
      std::string(kBase) + "div{height:10px}#o{transform-style:preserve-3d;transform:rotateX(9deg)}#q{perspective:100px}"
                           "#n,#m{transform:rotateX(1deg)}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"n", "m"}));
  EXPECT_TRUE(glay_paint_list_node(d.list, d.first("n", GLAY_PAINT_DECORATIONS)->node)->flattens);
  EXPECT_EQ(d.chain(d.first("m", GLAY_PAINT_DECORATIONS)), "scroll transform");
}

// CSS Flexbox 1, 4.3: a flex item that is not positioned is painted as an inline block is, so one item's background lies
// over the text of the item before it, and its `z-index` makes it a stacking context.
TEST(Paint, FlexItemsArePaintedAsOne) {
  Page p("<div id=f style='display:flex'><div id=a>x</div><div id=b>y</div><div id=c style='z-index:1'>z</div>"
         "<div id=d>w</div></div>",
      "#f div { background: red }");
  Context cx(p);
  Painted out;
  ASSERT_NO_FATAL_FAILURE(out.paint(cx, p, {"a", "b", "c", "d"}));
  EXPECT_EQ(out.words(), "(a bg-a text-a a) (b bg-b text-b b) (d bg-d text-d d) [c bg-c text-c c]");
}

// One that breaks is painted once, with each of its fragments: not over the item after it, nor twice where its background is translucent.
TEST(Paint, AFlexItemThatBreaksIsPaintedOnce) {
  EXPECT_EQ(paint("<div style='columns:3;column-fill:auto;height:100px'><div style='display:flex'><div id=a><div style='height:150px'></div></div>"
                  "<div id=b><div style='height:250px'></div></div></div></div>",
                "#a,#b{background:#f008;width:20px}", {"a", "b"}),
      "(a bg-a bg-a bg-a a) (b bg-b bg-b bg-b b)");
  EXPECT_EQ(paint("<div style='columns:2;column-fill:auto;height:100px'><div style='display:flex;flex-direction:column;height:200px'>"
                  "<div id=a style='height:10px'><div id=c style='height:20px'></div><div id=d style='height:180px'></div></div><div id=b style='height:10px'></div></div></div>",
                "#a,#b,#c,#d{background:red}", {"a", "b", "c", "d"}),
      "(a bg-a bg-a bg-c bg-d bg-d a) (b bg-b b)");
  // They go by their order, whichever is in the first column: here it is the last. One with a `z-index` is over all of them.
  const std::string two = "<div style='columns:2;column-fill:auto;height:100px'><div style='display:flex;flex-wrap:wrap-reverse'>"
                          "<div id=a></div><div id=b></div></div></div>";
  EXPECT_EQ(paint(two, "#a,#b{background:red;width:100%;height:100px}", {"a", "b"}), "(a bg-a a) (b bg-b b)");
  EXPECT_EQ(paint(two, "#a,#b{background:red;width:100%;height:100px}#a{order:1}", {"a", "b"}), "(b bg-b b) (a bg-a a)");
  EXPECT_EQ(paint(two, "#a,#b{background:red;width:100%;height:120px}#a{z-index:1}", {"a", "b"}), "(b bg-b bg-b b) [a bg-a bg-a a]");
}

// css-break-3, 5.5: graphical effects "are applied per fragment", so a box with one is a group for each of its fragments, with what is in it.
// Without one it is painted once, whatever makes it a stacking context: columns are "in the same stacking context" (css-multicol-1, 3.5).
TEST(Paint, ABoxWithAnEffectIsPaintedFragmentByFragment) {
  const std::string open = "<div style='columns:3;column-fill:auto;height:100px;width:300px'><div id=w style='position:relative'>";
  const std::string sheet = "#o,#a,#b,#n,#p,#q{background:red}#a{height:150px}#b{height:20px}";
  const std::string plain = open + "<div id=o><div id=a></div><div id=b>B</div></div></div></div>";
  const std::string whole = "[o bg-o bg-o bg-a bg-a bg-b text-b o]", parts = "[o bg-o bg-a o] [o bg-o bg-a bg-b text-b o]";
  auto one = [&](const std::string & body, const std::string & more) { return paint(body, sheet + more, {"o", "a", "b", "n", "p", "q"}); };
  for (const char * effect : {"opacity:.5", "opacity:50%", "filter:blur(1px)", "backdrop-filter:blur(1px)", "mix-blend-mode:multiply", "clip-path:inset(1px)",
           "mask-image:linear-gradient(red,red)", "transform:rotate(3deg)", "translate:1px", "perspective:100px", "transform-style:preserve-3d"}) {
    EXPECT_EQ(one(plain, std::string("#o{") + effect + "}"), parts) << effect;
  }
  EXPECT_EQ(one(plain, "#o{position:absolute;z-index:0;clip:rect(0,9px,99px,0)}"), parts);
  for (const char * none : {"position:absolute;z-index:0", "position:relative;z-index:0", "isolation:isolate", "will-change:opacity"}) {
    EXPECT_EQ(one(plain, std::string("#o{") + none + "}"), whole) << none;
  }
  EXPECT_EQ(one(plain, ""), "bg-o bg-o bg-a bg-a bg-b text-b");
  // What is in it goes with the fragment it is in: a float, a positioned box, a context, each painted once in each group; and one in another.
  EXPECT_EQ(one(open + "<div id=o><div id=q><div id=a></div><div id=b>B</div></div></div></div></div>", "#o{opacity:.5}#q{position:relative}"),
      "[o bg-o (q bg-q bg-a q) o] [o bg-o (q bg-q bg-a bg-b text-b q) o]");
  EXPECT_EQ(one(open + "<div id=o><div id=a></div><div id=q>Q<div id=n>N</div></div></div></div></div>", "#o{opacity:.5}#q{float:left}#n{position:relative;z-index:-1}"),
      "[o bg-o bg-a o] [o bg-o [n bg-n text-n n] bg-a (q bg-q text-q q) o]");
  EXPECT_EQ(one(open + "<div id=o><div id=q><div id=a></div></div><div id=b>B</div></div></div></div>", "#o,#q{opacity:.5}"),
      "[o bg-o [q bg-q bg-a q] o] [o bg-o bg-b text-b [q bg-q bg-a q] o]");
  // A positioned box that a box around it contains is in the group of the same column; where none is, or it is in no column, the first.
  EXPECT_EQ(one(open + "<div id=o><div id=p style='top:110px'></div><div id=a></div></div></div></div>", "#o{opacity:.5}#p{position:absolute;width:9px;height:9px}"),
      "[o bg-o bg-a o] [o bg-o bg-a (p bg-p p) o]");
  EXPECT_EQ(one(open + "<div id=o><div id=p style='top:210px'></div><div id=a></div></div><div style='height:100px'></div></div></div>",
                "#o{opacity:.5}#p{position:absolute;width:9px;height:9px}"),
      "[o bg-o bg-a (p bg-p p) o] [o bg-o bg-a o]");
  EXPECT_EQ(one("<div style='position:relative'>" + open + "<div id=o><div id=p style='top:110px'></div><div id=a></div></div></div></div></div>",
                "#w{position:static !important}#o{opacity:.5}#p{position:absolute;width:9px;height:9px}"),
      "[o bg-o bg-a (p bg-p p) o] [o bg-o bg-a o]");
  // One fixed to the viewport is in the first, after its boxes are.
  EXPECT_EQ(one(open + "<div id=o><div id=q><div id=a></div><div id=p style='position:fixed;top:0'></div></div></div></div></div>", "#o{opacity:.5}#q{position:relative}"),
      "[o bg-o (q bg-q bg-a q) [p bg-p p] o] [o bg-o (q bg-q bg-a q) o]");
  // Columns in the box, whose content is in a fragmentainer of its own.
  EXPECT_EQ(one(open + "<div id=o><div id=a></div><div style='columns:2;height:20px'><div id=b>B</div></div></div></div></div>", "#o{opacity:.5}"),
      "[o bg-o bg-a o] [o bg-o bg-a bg-b bg-b text-b o]");
  // The box ends before what is in it does: there is a group for that too.
  EXPECT_EQ(one(open + "<div id=o style='height:50px'><div id=a></div></div></div></div>", "#o{opacity:.5}"), "[o bg-o bg-a o] [o bg-o bg-a o]");
  // An inline box is one for all of its lines.
  EXPECT_EQ(one("<div style='columns:2;column-fill:auto;height:10px;width:60px;column-gap:0'><span id=o>O O</span></div>", "#o{opacity:.5;font-size:20px}"),
      "[o bg-o text-o text-o bg-o text-o o]");
  // A block that breaks it is in the group of the part before it, also where that block is divided.
  EXPECT_EQ(one("<div><span id=o>O<div id=a></div>O</span></div>", "#o{opacity:.5}"), "[o bg-a bg-o text-o o] [o bg-o text-o o]");
  EXPECT_EQ(one(open + "<span id=o>O<div id=a></div>O</span></div></div>", "#o{opacity:.5}"), "[o bg-a bg-a bg-o text-o o] [o bg-o text-o o]");
}

// A positioned box that begins in the column before its containing block `p` has what is done to `p` done to it there, but for its clip, which is of
// the fragments that `p` has (as Chromium has all of it); and nothing of `p` itself is there.
TEST(Paint, APieceAheadOfItsContainingBlockIsInItsEffects) {
  const std::string body = "<div style='columns:3;column-fill:auto;column-gap:0;height:100px;width:300px'><div style='height:120px'></div><div id=q><div id=p>"
                           "<div id=f></div></div></div></div>";
  const std::string sheet = "#p,#f,#q{background:red}#p{position:relative;height:50px}#f{position:absolute;top:-50px;width:20px;height:100px}";
  const struct {
    const char * more, * order, * chains;
  } rows[] = {
      {"", "bg-q (p bg-p p) (f bg-f bg-f f)", "0,70:scroll | 100,0:scroll"},
      {"#p{overflow:clip}", "bg-q (p bg-p p) (f bg-f bg-f f)", "0,70:scroll | 100,0:scroll clip"},
      {"#p{transform:rotate(3deg)}", "bg-q [p (f bg-f f) p] [p bg-p (f bg-f f) p]", "0,70:scroll transform | 100,0:scroll transform"},
      {"#p{opacity:.5}", "bg-q [p (f bg-f f) p] [p bg-p (f bg-f f) p]", "0,70:scroll | 100,0:scroll"},
      {"#q{opacity:.5}", "[q (p p) (f bg-f f) q] [q bg-q (p bg-p p) (f bg-f f) q]", "0,70:scroll | 100,0:scroll"},
  };
  for (const auto & k : rows) {
    Page p(body.c_str(), std::string(kBase) + sheet + k.more);
    Context cx(p);
    Painted d;
    ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"q", "p", "f"}));
    std::string chains;
    for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
      if (it->kind == GLAY_PAINT_DECORATIONS && d.name(it) == "f") {
        chains += (chains.empty() ? "" : " | ") + std::to_string(std::lround(glay_unit_to_px(it->rect.x))) + "," + std::to_string(std::lround(glay_unit_to_px(it->rect.y))) + ":" + d.chain(it);
      }
    }
    EXPECT_EQ(d.words(), k.order) << k.more;
    EXPECT_EQ(chains, k.chains) << k.more;
  }
  // One that is in a positioned box, `a`, which begins in the third column, and begins in the first, where the box round that, `p`, is.
  Page p("<div style='columns:3;column-fill:auto;column-gap:0;height:100px;width:300px'><div style='height:50px'></div><div id=p><div id=a><div id=f></div></div></div></div>",
      std::string(kBase) + "#p{overflow:clip;overflow-clip-margin:300px;height:50px;position:relative}#a{position:absolute;top:150px}#f{background:red;position:absolute;top:-150px;width:20px;height:50px}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"f"}));
  const GLAY_PaintItem * it = d.first("f", GLAY_PAINT_DECORATIONS);
  ASSERT_NE(it, nullptr);
  EXPECT_EQ(d.chain(it), "scroll clip");
  EXPECT_EQ(glay_unit_to_px(it->rect.y), 50);
}

// A positioned box that a table row or row group contains is laid out by the table's wrapper where a break may divide the table. It is painted as the
// part's all the same: in its group, at its place in the stacking order and through its chain, past the part's last fragment too.
TEST(Paint, ABoxARowLeavesToItsTableIsPaintedAsTheRows) {
  const std::string table = "<table style='border-spacing:0;width:100px'><tbody id=g><tr id=r><td style='padding:0'><div id=a></div><div id=p></div></td></tr></tbody></table>";
  const std::string sheet = "#a,#p{background:red}#a{height:30px}#p{position:absolute;top:0;width:5px;height:250px}";
  const struct {
    const char * part, * order, * chains;
  } rows[] = {
      {"#r{position:relative;opacity:.5}", "part-g [r part-r bg-a (p bg-p bg-p bg-p p) r]", "0:scroll | 103:scroll | 207:scroll"},
      {"#g{position:relative;opacity:.5}", "[g part-g part-r bg-a (p bg-p bg-p bg-p p) g]", "0:scroll | 103:scroll | 207:scroll"},
      {"#r{position:relative;z-index:-1}", "[r part-r bg-a (p bg-p bg-p bg-p p) r] part-g", "0:scroll | 103:scroll | 207:scroll"},
      {"#r{transform:translate(1px)}", "part-g [r part-r bg-a (p bg-p bg-p bg-p p) r]", "0:scroll transform | 103:scroll transform | 207:scroll transform"},
      {"#g{transform:translate(1px)}", "[g part-g part-r bg-a (p bg-p bg-p bg-p p) g]", "0:scroll transform | 103:scroll transform | 207:scroll transform"},
  };
  for (const auto & k : rows) {
    Page p(("<div style='columns:3;column-fill:auto;column-gap:10px;height:100px;width:300px'>" + table + "</div>").c_str(), std::string(kBase) + sheet + k.part);
    Context cx(p);
    Painted d;
    ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"g", "r", "a", "p"}));
    std::string chains;
    for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
      if (it->kind == GLAY_PAINT_DECORATIONS && d.name(it) == "p") {
        chains += (chains.empty() ? "" : " | ") + std::to_string(std::lround(glay_unit_to_px(it->rect.x))) + ":" + d.chain(it);
      }
    }
    EXPECT_EQ(d.words(), k.order) << k.part;
    EXPECT_EQ(chains, k.chains) << k.part;
  }
}

// Each group names its own fragment, and each place a header is shown over again has one.
TEST(Paint, AGroupIsOfItsFragment) {
  Page p("<div style='columns:3;column-fill:auto;height:100px;width:300px;column-gap:0'><table style='border-spacing:0'><thead id=h><tr><td>H</td></tr></thead>"
         "<tbody><tr><td><div id=o><div style='height:150px'></div></div></td></tr></tbody></table></div>",
      (std::string(kBase) + "thead{break-inside:avoid}td{padding:0}#h,#o{opacity:.5}").c_str());
  Context cx(p);
  Painted out;
  ASSERT_NO_FATAL_FAILURE(out.paint(cx, p, {"h", "o"}));
  std::map<std::string, std::vector<std::vector<double>>> begins, ends;
  std::map<std::string, std::set<size_t>> copies;
  std::set<const GLAY_Fragment *> fragments;
  for (size_t i = 0; i < glay_paint_list_count(out.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(out.list, i);
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN || it->kind == GLAY_PAINT_CONTEXT_END) {
      (it->kind == GLAY_PAINT_CONTEXT_BEGIN ? begins : ends)[out.name(it)].push_back(
          {glay_unit_to_px(it->rect.x), glay_unit_to_px(it->rect.y), glay_unit_to_px(it->rect.width), glay_unit_to_px(it->rect.height)});
      copies[out.name(it)].insert(it->copy);
      if (out.name(it) == "o") {
        fragments.insert(it->fragment);
      }
    }
  }
  const std::vector<std::vector<double>> h = {{0, 0, 10, 10}, {100, 0, 10, 10}}, o = {{0, 10, 10, 90}, {100, 10, 10, 60}};
  EXPECT_EQ(begins["h"], h);
  EXPECT_EQ(ends["h"], h);
  EXPECT_EQ(begins["o"], o);
  EXPECT_EQ(ends["o"], o);
  EXPECT_EQ(copies["h"], (std::set<size_t>{0, 1}));
  EXPECT_EQ(fragments.size(), 2u);
}

// A header or footer that is shown over again is the same fragments in another place: `copy` tells the one's items from the other's, and is one
// number for all rows of it.
TEST(Paint, ACopyOfARepeatedHeaderHasANumber) {
  Page p("<div style='columns:3;column-fill:auto;height:100px'><table style='border-spacing:0'><thead><tr><td id=h>H</td></tr><tr><td id=i>I</td></tr></thead>"
         "<tfoot><tr><td id=f>F</td></tr></tfoot><tbody><tr><td id=a>A</td></tr><tr><td id=b>B</td></tr><tr><td id=c>C</td></tr></tbody></table></div>",
      (std::string(kBase) + "thead,tfoot{break-inside:avoid}tr{break-inside:avoid}td{padding:0}thead td,tfoot td{height:7px;font-size:5px;line-height:7px}tbody td{height:60px}").c_str());
  Context cx(p);
  Painted out;
  ASSERT_NO_FATAL_FAILURE(out.paint(cx, p, {"h", "i", "f", "a", "b", "c"}));
  std::map<std::string, std::vector<size_t>> text, cells;
  for (size_t i = 0; i < glay_paint_list_count(out.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(out.list, i);
    if (it->kind == GLAY_PAINT_TEXT) {
      text[out.text_name(it)].push_back(it->copy);
    }
    else if (it->kind == GLAY_PAINT_DECORATIONS && !out.name(it).empty()) {
      cells[out.name(it)].push_back(it->copy);
    }
  }
  EXPECT_EQ(text, cells);
  for (const char * once : {"a", "b", "c"}) {
    EXPECT_EQ(text[once], std::vector<size_t>{0}) << once;
  }
  ASSERT_EQ(text["h"].size(), 3u);
  EXPECT_EQ(text["h"], text["i"]);
  EXPECT_EQ(text["h"][0], 0u);
  std::set<size_t> numbers(text["h"].begin(), text["h"].end());
  EXPECT_EQ(numbers.size(), 3u);
  ASSERT_EQ(text["f"].size(), 3u);
  EXPECT_EQ(text["f"][0], 0u);
  numbers.insert(text["f"].begin(), text["f"].end());
  EXPECT_EQ(numbers, (std::set<size_t>{0, 1, 2, 3, 4}));
}

// css-position-4, "Painting order": after the block-level boxes and before the lines, each float that is not positioned, in tree order, as
// if it made a stacking context; what in it does make one, or is positioned, is its context's.
TEST(Paint, FloatsArePaintedBetweenBlocksAndLines) {
  const std::string sheet = "#a,#b{float:left;width:10px;height:10px}#pos{position:relative}";
  EXPECT_EQ(paint("<div id=t>X</div><div id=a><div id=in>Y</div></div><div id=u>Z<div id=b><div id=pos>W</div></div></div>", sheet,
                {"t", "a", "in", "u", "b", "pos"}),
      "bg-t bg-u (a bg-a bg-in text-in a) (b bg-b b) text-t text-u (pos bg-pos text-pos pos)");
  // One inside another is painted with it, and one in an inline block or a positioned box with that.
  EXPECT_EQ(paint("<div id=a>X<div id=b>Y</div></div>", sheet, {"a", "b"}), "(a bg-a (b bg-b text-b b) text-a a)");
  EXPECT_EQ(paint("<div id=t>X<span id=s>Y<span id=b></span></span></div>", sheet + "#s{position:relative}", {"t", "s", "b"}),
      "bg-t text-t (s (b bg-b b) bg-s text-s s)");
  EXPECT_EQ(paint("<div id=t>X<span id=s>Y<span id=b></span></span></div>", sheet + "#s{display:inline-block;width:40px}", {"t", "s", "b"}),
      "bg-t text-t (s bg-s (b bg-b b) text-s s)");
}

// A float that is positioned, or makes a stacking context, is painted where that puts it, once.
TEST(Paint, APositionedFloatIsNotPaintedAmongTheFloats) {
  const std::string body = "<div id=a></div><div id=t>X</div>", sheet = "#a{float:left;width:10px;height:10px;";
  EXPECT_EQ(paint(body, sheet + "position:relative}", {"a", "t"}), "bg-t text-t (a bg-a a)");
  EXPECT_EQ(paint(body, sheet + "opacity:.5}", {"a", "t"}), "bg-t text-t [a bg-a a]");
  EXPECT_EQ(paint(body, sheet + "position:relative;z-index:-1}", {"a", "t"}), "[a bg-a a] bg-t text-t");
}

// A replaced element, a flex container and a box restyled on a first line float as any other.
TEST(Paint, EveryKindOfFloatIsPaintedAsOne) {
  const std::string sheet = "#a{float:left;width:10px;height:10px}";
  EXPECT_EQ(paint("<div id=t>X</div><img id=a>", sheet, {"a", "t"}), "bg-t (a bg-a content-a a) text-t");
  EXPECT_EQ(paint("<div id=t>X</div><div id=a><div id=c>Y</div></div>", sheet + "#a{display:flex}", {"a", "t", "c"}),
      "bg-t (a bg-a (c bg-c text-c c) a) text-t");
  EXPECT_EQ(paint("<div id=t><div id=a>Y</div>X</div>", sheet + "#t::first-line{color:red}", {"a", "t"}),
      "bg-t (a bg-a text-a a) line-t text-t");
}

// The box a ::first-line makes round its line's content is over floats and what is under them, and under all on the line.
TEST(Paint, AFirstLineIsUnderWhatIsOnIt) {
  EXPECT_EQ(paint("<div id=t><i id=n></i><b id=b>Y</b>X</div>", "#n{position:absolute;z-index:-1}#t{isolation:isolate}#t::first-line{color:red}", {"t", "n", "b"}),
      "[t bg-t [n bg-n n] line-t bg-b text-b text-t t]");
  // One for a line that a block inside begins, in the group of that block.
  EXPECT_EQ(paint("<div id=t><div id=p>X</div>Z</div>", "#p{position:relative}#t::first-line{color:red}", {"t", "p"}), "bg-t text-t (p bg-p line-p text-p p)");
}

// A ::first-line with an opacity is an inline box that is a stacking context: all that is on its line is in one group, wherever it is painted
// otherwise, and nothing of the other lines is.
TEST(Paint, AFirstLineWithAnOpacityIsOneGroup) {
  const std::string sheet = "#t{width:40px}#t::first-line{opacity:.5}#s,#n,#f{background:red}";
  auto one = [&](const std::string & body, const std::string & more) { return paint(body, sheet + more, {"t", "s", "n", "f", "o"}); };
  const std::string plain = "<div id=t>X <b id=s>X X</b> X</div>";
  EXPECT_EQ(one(plain, "#t{width:30px}"), "bg-t bg-s text-s text-t {t line-t text-t bg-s text-s text-s t}");
  for (const char * all : {"1", "100%", "2"}) {
    EXPECT_EQ(one(plain, std::string("#t{width:30px}#t::first-line{color:red;opacity:") + all + "}"), "bg-t line-t text-t bg-s text-s text-s bg-s text-s text-t") << all;
  }
  EXPECT_EQ(one(plain, "#t{width:30px}#t::first-line{opacity:50%}"), "bg-t bg-s text-s text-t {t line-t text-t bg-s text-s text-s t}");
  // The part on it of a positioned box, of a stacking context under the lines, and of one with an effect of its own.
  EXPECT_EQ(one(plain, "#t{width:30px}#s{position:relative}"), "bg-t text-t {t line-t text-t (s bg-s text-s text-s s) t} (s bg-s text-s s)");
  EXPECT_EQ(one(plain, "#t{width:30px;isolation:isolate}#s{position:relative;z-index:-1}"),
      "[t bg-t [s bg-s text-s s] text-t {t line-t [s bg-s text-s text-s s] text-t t} t]");
  EXPECT_EQ(one(plain, "#t{width:30px}#s{opacity:.5}"), "bg-t text-t {t line-t text-t [s bg-s text-s text-s s] t} [s bg-s text-s s]");
  // A float and an absolutely positioned box go with the line they stand in: before, in and after its text, and in a box on it.
  EXPECT_EQ(one("<div id=t><i id=f></i>XX XX</div>", "#f{float:left;width:10px;height:10px}"), "bg-t text-t {t line-t (f bg-f f) text-t text-t t}");
  EXPECT_EQ(one("<div id=t>XX XX<i id=f></i> XX</div>", "#f{float:left;width:10px;height:10px}"), "bg-t (f bg-f f) text-t text-t text-t {t line-t text-t text-t t}");
  EXPECT_EQ(one("<div id=t>X<i id=n></i>X XX</div>", "#n{position:absolute}"), "bg-t text-t {t line-t text-t text-t text-t (n bg-n n) t}");
  EXPECT_EQ(one("<div id=t>XXX XX<i id=n></i></div>", "#n{position:absolute}"), "bg-t text-t {t line-t text-t text-t t} (n bg-n n)");
  EXPECT_EQ(one("<div id=t>XX<br><i id=n></i>XX</div>", "#n{position:absolute}"), "bg-t text-t {t line-t text-t text-t t} (n bg-n n)");
  EXPECT_EQ(one("<div id=t>XX<br><i id=n></i></div>", "#n{position:absolute}"), "bg-t {t line-t text-t text-t t} (n bg-n n)");
  EXPECT_EQ(one("<div id=t>XX<i id=n></i></div>", "#n{position:absolute}"), "bg-t {t line-t text-t (n bg-n n) t}");
  EXPECT_EQ(one("<div id=t><b id=s>X XXX<i id=n></i></b></div>", "#s{position:relative}#n{position:absolute}"),
      "bg-t {t line-t (s bg-s text-s text-s s) t} (s bg-s text-s s) (n bg-n n)");
  EXPECT_EQ(one("<div id=t><b id=o><i id=n></i>X</b> XXX</div>", "#o{display:inline-block}#n{position:absolute}"),
      "bg-t text-t {t line-t (o bg-o text-o o) text-t (n bg-n n) t}");
  // It is the line's block's place among the positioned boxes, and in the group of a block in the element.
  EXPECT_EQ(one("<div id=t><div id=s style='position:relative'>X</div>X</div>", ""), "bg-t text-t (s bg-s s) {s line-s text-s s}");
  // In a divided context, and with one on its line.
  EXPECT_EQ(paint("<div style='columns:2;column-fill:auto;height:10px;width:40px;column-gap:0'><div id=t>X <b id=s>X</b></div></div>",
                "#t{opacity:.5}#t::first-line{opacity:.5}#s{position:relative}", {"t", "s"}),
      "[t bg-t {t line-t text-t text-t t} t] [t bg-t (s bg-s text-s s) t]");
}

// The clip path, the mask and the backdrop filter of an inline box are of each of its fragments (CSS Fragmentation 3, 5.5), so each has a group with what is in it.
TEST(Paint, AnInlineBoxThatIsCutIsOneGroupForEachFragment) {
  auto one = [&](const std::string & body, const std::string & more) {
    return paint(body, "#t{width:30px}#s,#n,#o{background:red}" + more, {"t", "s", "n", "o"});
  };
  const std::string plain = "<div id=t>X <b id=s>X X</b> X</div>", two = "bg-t text-t text-t [s bg-s text-s text-s s] [s bg-s text-s s]";
  for (const char * cut : {"clip-path:inset(1px)", "mask-image:linear-gradient(red,red)", "mask-border-source:linear-gradient(red,red)", "backdrop-filter:blur(1px)", "clip-path:inset(1px);opacity:.5"}) {
    EXPECT_EQ(one(plain, std::string("#s{") + cut + "}"), two) << cut;
  }
  EXPECT_EQ(one(plain, "#s{opacity:.5}"), "bg-t text-t text-t [s bg-s text-s text-s bg-s text-s s]");
  // A filter is of the whole box, but where a first line gives the box a color of its own for `currentcolor` in it (CSS Pseudo-Elements 4, "Inheritance and the ::first-line Pseudo-element").
  EXPECT_EQ(one(plain, "#s{filter:drop-shadow(1px 0 0)}"), "bg-t text-t text-t [s bg-s text-s text-s bg-s text-s s]");
  EXPECT_EQ(one(plain, "#s{filter:drop-shadow(1px 0 0)}#t::first-line{color:red}"), "bg-t line-t text-t text-t [s bg-s text-s text-s s] [s bg-s text-s s]");
  // One on one line is one group.
  EXPECT_EQ(one("<div id=t>X <b id=s>X</b> X</div>", "#s{clip-path:inset(1px)}"), "bg-t text-t text-t text-t [s bg-s text-s s]");
  // What is on the lines in it: an inline box, one that is cut as well, a positioned one, an atomic one, and boxes out of the flow.
  const std::string cut = "#s{clip-path:inset(1px)}";
  EXPECT_EQ(one("<div id=t><b id=s><i id=o>X X XX</i></b></div>", cut), "bg-t [s bg-s bg-o text-o text-o s] [s bg-s bg-o text-o s]");
  EXPECT_EQ(one("<div id=t><b id=s><i id=o>X X XX</i></b></div>", cut + "#o{clip-path:inset(1px)}"),
      "bg-t [s bg-s [o bg-o text-o text-o o] s] [s bg-s [o bg-o text-o o] s]");
  EXPECT_EQ(one("<div id=t><b id=s><i id=o>X X XX</i></b></div>", cut + "#o{position:relative}"), "bg-t [s bg-s (o bg-o text-o text-o o) s] [s bg-s (o bg-o text-o o) s]");
  EXPECT_EQ(one("<div id=t><b id=s>X X <i id=o>X</i></b></div>", cut + "#o{display:inline-block}"), "bg-t [s bg-s text-s text-s s] [s bg-s (o bg-o text-o o) s]");
  EXPECT_EQ(one("<div id=t><b id=s>X<i id=n></i> X XX<i id=o></i></b></div>", cut + "#n,#o{position:absolute}"),
      "bg-t [s bg-s text-s text-s text-s (n bg-n n) s] [s bg-s text-s (o bg-o o) s]");
  // A block that breaks it is a fragment of its own, with what is in it.
  EXPECT_EQ(one("<div id=t><b id=s>X<div id=o>X<i id=n></i></div>X</b></div>", cut + "#n{position:absolute}"),
      "bg-t [s bg-s text-s s] [s bg-o text-o (n bg-n n) s] [s bg-s text-s s]");
  // Two stretches of one line, that text of the other direction parts.
  EXPECT_EQ(one("<div id=t style='width:200px'>X<b id=s>X\u05d0</b>\u05d0\u05d0</div>", cut), "bg-t text-t text-t [s bg-s text-s s] [s bg-s text-s s]");
}

// The pair names the line, as the item of its background does, and each place a header is shown over again has one.
TEST(Paint, AFirstLinesGroupIsOfItsLine) {
  Page p("<div style='columns:3;column-fill:auto;height:100px;width:300px;column-gap:0'><table style='border-spacing:0'><thead><tr><td id=h>H<i id=n></i></td></tr></thead>"
         "<tbody><tr><td><div style='height:150px'></div></td></tr></tbody></table></div>",
      (std::string(kBase) + "thead{break-inside:avoid}td{padding:0}#h::first-line{opacity:.5}#n{position:absolute}").c_str());
  Context cx(p);
  Painted out;
  ASSERT_NO_FATAL_FAILURE(out.paint(cx, p, {"h", "n"}));
  size_t groups = 0, inside = 0;
  const GLAY_PaintItem * in = nullptr;
  for (size_t i = 0; i < glay_paint_list_count(out.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(out.list, i);
    if (it->kind == GLAY_PAINT_CONTEXT_BEGIN && it->first_line) {
      in = it;
      groups++;
      EXPECT_EQ(glay_fragment_box(it->fragment), nullptr);
      EXPECT_EQ(glay_unit_to_px(it->rect.x), groups == 1 ? 0 : 100);
      EXPECT_EQ(glay_unit_to_px(it->rect.width), 10);
    }
    else if (it->kind == GLAY_PAINT_CONTEXT_END && it->first_line) {
      ASSERT_NE(in, nullptr);
      EXPECT_EQ(it->fragment, in->fragment);
      EXPECT_EQ(it->copy, in->copy);
      in = nullptr;
    }
    else if (in) {
      inside++;
      EXPECT_TRUE(it->kind == GLAY_PAINT_OUTLINES || it->copy == in->copy);
    }
    else {
      EXPECT_NE(out.name(it), "n");
    }
  }
  EXPECT_EQ(groups, 2u);
  EXPECT_GE(inside, 8u);
}

// A context's outlines are over what is in flow and under what is positioned, or has a context at a z-index of zero or more.
TEST(Paint, OutlinesAreUnderWhatIsPositioned) {
  for (const char * style : {"position:relative", "opacity:.5", "position:relative;z-index:1", "position:absolute"}) {
    Page p("<div id=o style='outline:2px solid'></div><div id=a></div>",
        (std::string(kBase) + "#o,#a{height:10px}#a{" + style + "}").c_str());
    Context cx(p);
    Painted out;
    ASSERT_NO_FATAL_FAILURE(out.paint(cx, p, {"o", "a"}));
    size_t outlines = 0, a = 0;
    for (size_t i = 0; i < glay_paint_list_count(out.list) && !a; i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(out.list, i);
      if (it->kind == GLAY_PAINT_OUTLINES) {
        outlines++;
      }
      if (it->kind == GLAY_PAINT_DECORATIONS && out.name(it) == "a") {
        a = i;
      }
    }
    EXPECT_GT(a, 0u) << style;
    EXPECT_EQ(outlines, 1u) << style; // the root context's, already
  }
}

TEST(Paint, AFirstLineIsAsItsContentAndItsFont) {
  struct Row {
    const char * name, * body, * sheet, * want;
  };
  const Row rows[] = {
      {"a row", "XX XX XX XX", "", "0,5 100x20"},
      {"its own font", "XX XX XX XX", "#t::first-line{font-size:30px}", "0,0 60x30"},
      {"a line height", "XX XX XX XX", "#t::first-line{line-height:50px}", "0,15 100x20"},
      {"at the end", "XX XX XX", "#t{text-align:right}", "10,5 100x20"},
      {"right to left", "XX XX XX", "#t{direction:rtl}", "10,5 100x20"},
      {"an indent", "XX XX XX", "#t{text-indent:7px}", "7,5 100x20"},
      {"spaces that hang", "XX XX     XX", "#t{white-space:pre-wrap}", "0,5 100x20"},
      {"spaces that do not", "XX  \nXX", "#t{white-space:pre}", "0,5 80x20"},
      {"an image of 30px", "<img id=i> XX XX XX", "#i{width:30px;height:20px}", "0,5 90x20"},
      {"a float", "<b id=i></b>XX XX XX", "#i{float:left;width:30px;height:20px}", "30,5 40x20"},
      {"a column", "XX XX XX XX", "#t{writing-mode:vertical-rl;height:110px;width:auto}", "35,0 20x100"},
      {"a column from the left", "XX XX XX XX", "#t{writing-mode:vertical-lr;height:110px;width:auto}", "5,0 20x100"},
      {"a column read upward", "XX XX XX XX", "#t{writing-mode:sideways-lr;height:110px;width:auto}", "5,10 20x100"},
      {"a block in it", "<div style='padding:3px'>XX XX XX</div>", "", "3,8 100x20"},
      {"an inner one alone", "<div class=in>XX XX XX</div>", "", "0,5 100x20"},
      {"nothing on it", "<br>XX", "", ""},
      {"a formula alone", "<math><mtext>X</mtext></math>", "", ""},
      {"formulas alone", " <math><mtext>X</mtext></math> <i><math><mtext>X</mtext></math></i> ", "", ""},
      {"text after a line of a formula", "<math><mtext>X</mtext></math> XXXXX", "", ""},
      {"a formula of its own line", "<math style='display:block math'><mtext>X</mtext></math>XX", "", ""},
      {"a formula and a break", "<math><mtext>X</mtext></math><br>XX", "", "0,5 20x20"},
      {"a formula and text", "<math><mtext>X</mtext></math>XX", "", "0,5 60x20"},
      {"a formula in a bordered box", "<i id=i><math><mtext>X</mtext></math></i>", "#i{border-left:5px solid}", "0,5 25x20"},
      {"on no line", "", "", ""},
      // The background goes with the text of a line that its style shifts.
      {"a line raised", "XXXX", "#t::first-line{vertical-align:10px}", "0,5 80x20"},
      {"a line lowered", "XXXX", "#t::first-line{vertical-align:-10px}", "0,15 80x20"},
  };
  for (const Row & row : rows) {
    SCOPED_TRACE(row.name);
    Page p(std::string("<div id=t>") + row.body + "</div>", std::string("#t{width:110px;font:20px/30px Ahem}#t::first-line,.in::first-line{background:red}math{font-family:Ahem}") + row.sheet, false, true);
    Context cx(p);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * r = nullptr;
    GLAY_PaintList * list = nullptr;
    GLAY_Error e{};
    ASSERT_EQ(glay_context_layout(cx.c, &env, &r, &e), GLAY_OK) << (e.message ? e.message : "");
    ASSERT_EQ(glay_context_paint_list(cx.c, r, &list, &e), GLAY_OK) << (e.message ? e.message : "");
    std::string got;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_FIRST_LINE) {
        const auto px = [](GLAY_Unit u) { return std::to_string(static_cast<int>(glay_unit_to_px(u) + (glay_unit_to_px(u) < 0 ? -.5 : .5))); };
        got += (got.empty() ? "" : " ") + px(it->rect.x) + "," + px(it->rect.y) + " " + px(it->rect.width) + "x" + px(it->rect.height);
        EXPECT_NE(glay_box_first_line_style(it->box), nullptr);
      }
    }
    EXPECT_EQ(got, row.want);
    glay_paint_list_destroy(list);
    glay_layout_result_unref(r);
  }
}

TEST(Paint, AFloatNamesItsStep) {
  Page p("<div id=a></div>", std::string(kBase) + "#a{float:left;width:10px;height:20px;margin:3px}");
  Context cx(p);
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"a"}));
  const GLAY_PaintItem * begin = d.first("a", GLAY_PAINT_CONTAINER_BEGIN), * bg = d.first("a", GLAY_PAINT_DECORATIONS);
  ASSERT_TRUE(begin && bg);
  EXPECT_EQ(begin->phase, GLAY_PAINT_PHASE_FLOATS);
  EXPECT_EQ(bg->phase, GLAY_PAINT_PHASE_ROOT);
  EXPECT_EQ(glay_unit_to_px(begin->rect.x), 3);
  EXPECT_EQ(glay_unit_to_px(begin->rect.width), 10);
}
