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

// Columns of `column-fill: auto` (CSS Multi-column Layout 1; design.md section 17). What the browsers lay out is in the corpus
// (`multicol-*`); here is what no page of a browser shows, and what is worked by hand from the text.

#include "../../src/flow/gaps.h"
#include "fragments.h"

#include <cstring>
#include <string>
#include <vector>

using namespace fragments;

namespace {

const std::string kBase = "body{margin:0;font:20px/20px Ahem} .m{column-fill:auto;column-gap:0;width:300px;orphans:1;widows:1}";

std::string high(int h, const std::string & id = "", const std::string & style = "") {
  return "<div" + (id.empty() ? "" : " id=" + id) + " style='height:" + std::to_string(h) + "px;" + style + "'></div>";
}

std::string cols(const std::string & style, const std::string & inner) {
  return "<div id=m class=m style='" + style + "'>" + inner + "</div><div id=z style='height:5px'></div>";
}

struct Laid {
  GLAY_LayoutResult * r = nullptr;
  GLAY_Result result = GLAY_OK;
  std::string field;
  Laid(const Context & cx, const GLAY_Environment & env) {
    GLAY_Error e{};
    result = glay_context_layout(cx.c, &env, &r, &e);
    field = e.field ? e.field : e.message ? e.message : "";
  }
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(r);
  }
};

// Every fragment, in the tree's order: the depth, the place in its parent, the size and the node's name.
std::string tree(const GLAY_LayoutResult * r) {
  struct At {
    const GLAY_Fragment * f;
    GLAY_LogicalOffset o;
    int depth;
  };
  std::string out;
  std::vector<At> todo{{glay_layout_result_fragment(r), {}, 0}};
  while (!todo.empty()) {
    const At at = todo.back();
    todo.pop_back();
    const GLAY_LogicalSize s = glay_fragment_size(at.f);
    const GMARK_Tree_Node * n = glay_fragment_box(at.f) ? static_cast<const GMARK_Tree_Node *>(glay_box_node(glay_fragment_box(at.f))) : nullptr;
    GMARK_Tree_Attribute id{};
    out += std::to_string(at.depth) + " " + px(glay_unit_to_raw(at.o.inline_offset)) + "," + px(glay_unit_to_raw(at.o.block_offset)) + " " +
        px(glay_unit_to_raw(s.inline_size)) + "x" + px(glay_unit_to_raw(s.block_size));
    if (n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(n, nullptr, "id", &id)) {
      out += " " + std::string(id.value, id.value_length);
    }
    out += "\n";
    for (size_t i = glay_fragment_child_count(at.f); i-- > 0;) {
      todo.push_back({glay_fragment_child(at.f, i), glay_fragment_child_offset(at.f, i), at.depth + 1});
    }
  }
  return out;
}

// The rectangles of `#id` on the page, `x,y wxh`, one for each fragment: horizontal text from the left.
std::string of(const Page & p, const GLAY_LayoutResult * r, const std::string & id) {
  struct At {
    const GLAY_Fragment * f;
    int32_t x, y;
  };
  std::string out;
  const void * node = p.el(("#" + id).c_str());
  std::vector<At> todo{{glay_layout_result_fragment(r), 0, 0}};
  while (!todo.empty()) {
    const At at = todo.back();
    todo.pop_back();
    const GLAY_Box * box = glay_fragment_box(at.f);
    if (box && node && glay_box_node(box) == node && !(id == "m" && !out.empty())) { // (the columns are boxes of the element too)
      const GLAY_LogicalSize s = glay_fragment_size(at.f);
      out += (out.empty() ? "" : " ") + px(at.x) + "," + px(at.y) + " " + px(glay_unit_to_raw(s.inline_size)) + "x" + px(glay_unit_to_raw(s.block_size));
    }
    for (size_t i = glay_fragment_child_count(at.f); i-- > 0;) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, i);
      todo.push_back({glay_fragment_child(at.f, i), at.x + glay_unit_to_raw(o.inline_offset), at.y + glay_unit_to_raw(o.block_offset)});
    }
  }
  return out;
}

std::string places(const std::string & body, const std::string & id, const std::string & sheet = "") {
  const Page p(body, kBase + sheet);
  const RecycledContext cx(p);
  const Laid l(cx, viewport());
  EXPECT_EQ(l.result, GLAY_OK) << l.field;
  return l.r ? of(p, l.r, id) : "";
}

void restyle(Page & p, const Context & cx, const char * selector, const std::string & style) {
  GLAY_Change change = {p.el(selector), GLAY_CHANGE_STYLE};
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el(selector), nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
}

struct Row {
  const char * style, * want;
};

// 300px, columns of 60px and gaps of 10px: four columns take 270 of them, and 30 are left.
TEST(Multicol, JustifyContentPlacesColumnsOfTheirWidth) {
  const Row rows[] = {
      {"columns:60px", "0,0 67.5x100 77.5,0 67.5x100 155,0 67.5x50"},
      {"columns:60px;justify-content:stretch", "0,0 67.5x100 77.5,0 67.5x100 155,0 67.5x50"},
      {"columns:60px;justify-content:start", "0,0 60x100 70,0 60x100 140,0 60x50"},
      {"columns:60px;justify-content:center", "15,0 60x100 85,0 60x100 155,0 60x50"},
      {"columns:60px;justify-content:end", "30,0 60x100 100,0 60x100 170,0 60x50"},
      {"columns:60px;justify-content:right", "30,0 60x100 100,0 60x100 170,0 60x50"},
      {"columns:60px;justify-content:space-between", "0,0 60x100 80,0 60x100 160,0 60x50"},
      // 30 / 4 to each column, half on either side of it; 30 / 5 between and around.
      {"columns:60px;justify-content:space-around", "3.75,0 60x100 81.25,0 60x100 158.75,0 60x50"},
      {"columns:60px;justify-content:space-evenly", "6,0 60x100 82,0 60x100 158,0 60x50"},
      // Three of them: 100 left.
      {"columns:3 60px;justify-content:center", "50,0 60x100 120,0 60x100 190,0 60x50"},
      {"columns:3 60px;justify-content:space-between", "0,0 60x100 120,0 60x100 240,0 60x50"},
      // A column no wider than the container.
      {"columns:400px;justify-content:center;height:300px", "0,0 300x250"},
      // Without a column width there is nothing left.
      {"columns:3;width:320px;justify-content:center", "0,0 100x100 110,0 100x100 220,0 100x50"},
  };
  for (const Row & k : rows) {
    EXPECT_EQ(places(cols("height:100px;column-gap:10px;" + std::string(k.style), high(250, "a")), "a"), k.want) << k.style;
  }
}

// One column that holds everything is the block without it.
TEST(Multicol, OneTallColumnIsTheSameBlock) {
  const std::string inner = "XX XXX <b id=a>XXXX</b> X<div id=b style='margin:15px 5px;padding:3px;border:2px solid'><p id=c>XX XX XX</p></div>"
      "<table id=d><tr><td id=e>X<td>XX</table><div id=f style='display:flex'><i id=g>XX</i></div><ul><li id=h>XX</ul>";
  for (const char * size : {"", "height:900px;", "max-height:900px;", "min-height:900px;", "height:900px;box-sizing:border-box;padding:7px;border:3px solid;"}) {
    const Page one(cols(std::string(size) + "columns:1", inner), kBase), none(cols(std::string(size) + "display:flow-root", inner), kBase);
    const RecycledContext a(one), b(none);
    const Laid x(a, viewport()), y(b, viewport());
    ASSERT_EQ(x.result, GLAY_OK) << x.field;
    ASSERT_EQ(y.result, GLAY_OK) << y.field;
    for (const char * id : {"m", "a", "b", "c", "d", "e", "f", "g", "h", "z"}) {
      EXPECT_NE(of(one, x.r, id), "") << id;
      EXPECT_EQ(of(one, x.r, id), of(none, y.r, id)) << size << " " << id;
    }
  }
}

size_t fragments_of(const std::string & places) {
  return static_cast<size_t>(std::count(places.begin(), places.end(), 'x'));
}

// The parts of a box are as high together as the box, whatever the columns' height, and there are no more of them than that takes.
TEST(Multicol, ThePartsAddUp) {
  for (int column = 7; column < 260; column += 13) {
    const std::string at = places(cols("columns:3;height:" + std::to_string(column) + "px", high(250, "a")), "a");
    double sum = 0;
    for (size_t i = at.find('x'); i != std::string::npos; i = at.find('x', i + 1)) {
      sum += std::strtod(at.c_str() + i + 1, nullptr);
    }
    EXPECT_EQ(sum, 250) << column;
    EXPECT_EQ(fragments_of(at), static_cast<size_t>((250 + column - 1) / column)) << column;
  }
}

// At `max_columns` the last column takes the rest and overflows: the content is all there, in boxes that are bounded.
TEST(Multicol, TheLastColumnAllowedTakesTheRest) {
  const Page p(cols("columns:3;height:20px", high(200, "a") + high(10, "b")), kBase);
  GLAY_Limits asked{}, limits{};
  asked.max_columns = 4;
  ASSERT_EQ(glay_limits_resolve(&asked, &limits, nullptr), GLAY_OK);
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  o.strict = true;
  o.limits = &limits;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * r = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &r, &e), GLAY_OK) << (e.message ? e.message : "");
  if (r) {
    EXPECT_EQ(of(p, r, "a"), "0,0 100x20 100,0 100x20 200,0 100x20 300,0 100x140");
    EXPECT_EQ(of(p, r, "b"), "300,140 100x10");
  }
  glay_layout_result_unref(r);
  glay_context_destroy(c);
  // Columns of no height are as high as the least there is, and stop at the limit too.
  const std::string none = places(cols("columns:3;height:0", high(250, "a")), "a");
  EXPECT_EQ(fragments_of(none), 250u);
}

// Work grows with the content and the columns, and not with their product.
TEST(Multicol, WorkIsLinear) {
  auto work = [](int blocks, const std::string & style) {
    std::string inner;
    for (int i = 0; i < blocks; i++) {
      inner += "<div style='height:10px'></div>";
    }
    const Page p(cols(style, inner), kBase);
    const RecycledContext cx(p);
    return glay_test_work(cx, viewport());
  };
  for (const char * style : {"columns:3;height:100px", "columns:3;height:10px", "columns:200;height:100px"}) {
    const Work a = work(400, style), b = work(1600, style);
    EXPECT_LE(b.layouts, 4 * a.layouts) << style;
    EXPECT_LE(b.measures, 4 * a.measures + 4) << style;
  }
}

// A page whose style changes is laid out as one that was made so.
TEST(Multicol, AChangedStyleIsANewPage) {
  const std::string inner = "<ul style='margin:0'><li id=l>XX XX XX</ul>XX XX<span id=a> XX XX</span>" + high(90, "b") + "<div id=c style='break-before:column'>XX</div>";
  const std::string styles[] = {"columns:3;height:60px", "display:flow-root", "columns:3;height:60px", "columns:2;height:60px", "columns:70px;height:60px",
      "columns:3", "columns:3;column-gap:30px;height:60px", "columns:3;max-height:40px", "columns:auto;height:60px", "columns:3;display:list-item;height:60px",
      "columns:3;display:list-item;list-style:inside;height:60px", "columns:3;justify-content:end;column-width:50px;height:60px", "columns:3;display:flex;height:60px",
      "columns:3;column-rule:4px solid;height:60px", "columns:3;direction:rtl;height:60px"};
  const std::string sheet = "#m::before{content:\"XX\"} #m::first-line{line-height:30px} #m::first-letter{font-size:30px}";
  for (const std::string & extra : {std::string(), sheet}) {
    Page p(cols("height:60px", inner), kBase + extra);
    const RecycledContext cx(p);
    for (const std::string & s : styles) {
      restyle(p, cx, "#m", s);
      const Laid now(cx, viewport());
      const Page fresh(cols(s, inner), kBase + extra);
      const RecycledContext other(fresh);
      const Laid anew(other, viewport());
      ASSERT_EQ(now.result, GLAY_OK) << s << ": " << now.field;
      ASSERT_EQ(anew.result, GLAY_OK) << s << ": " << anew.field;
      EXPECT_EQ(tree(now.r), tree(anew.r)) << s << extra;
    }
    // And its content.
    for (const char * h : {"height:10px", "height:200px;break-after:column", "display:none", "height:90px"}) {
      restyle(p, cx, "#b", h);
      const Laid now(cx, viewport());
      const RecycledContext other(p);
      const Laid anew(other, viewport());
      ASSERT_EQ(now.result, GLAY_OK) << h << ": " << now.field;
      ASSERT_EQ(anew.result, GLAY_OK) << h << ": " << anew.field;
      EXPECT_EQ(tree(now.r), tree(anew.r)) << h << extra;
    }
  }
}

TEST(Multicol, AFailedAllocationIsReportedAndLeavesNothing) {
  const Page p(cols("columns:60px;column-gap:10px;justify-content:center;column-rule:2px solid", high(50) + "XX XX<div id=a style='break-before:column'>XX XX XX</div>" + high(70, "b")), kBase);
  std::string want;
  size_t total = 0;
  {
    Counter all;
    {
      const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &all.a);
      const size_t before = all.count;
      const Laid l(cx, viewport());
      ASSERT_EQ(l.result, GLAY_OK) << l.field;
      want = tree(l.r);
      total = all.count - before;
    }
    ASSERT_EQ(all.live, 0u);
  }
  ASSERT_GT(total, 50u);
  for (size_t i = 0; i < total; i++) {
    Counter k;
    {
      const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &k.a);
      k.fail = k.count + i;
      {
        const Laid l(cx, viewport());
        // (A cache that could not grow is no failure: the page is then right.)
        if (l.result == GLAY_OK) {
          EXPECT_EQ(tree(l.r), want) << i;
        }
        else {
          EXPECT_EQ(l.result, GLAY_ERR_OOM) << i << ": " << l.field;
        }
      }
      k.fail = SIZE_MAX;
      const Laid again(cx, viewport());
      ASSERT_EQ(again.result, GLAY_OK) << i << ": " << again.field;
      EXPECT_EQ(tree(again.r), want) << i;
    }
    ASSERT_EQ(k.live, 0u) << i;
  }
}

// One gap between each two columns that exist, those that overflow too, as high as the columns.
TEST(Multicol, TheGapsAreRecorded) {
  const Page p(cols("columns:3;column-gap:30px;column-rule:4px solid;height:20px;padding:5px;width:300px", high(90, "a")), kBase);
  const RecycledContext cx(p);
  const Laid l(cx, viewport());
  ASSERT_EQ(l.result, GLAY_OK) << l.field;
  std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(l.r)};
  const GLAY_FragmentGaps * g = nullptr;
  while (!todo.empty() && !g) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    g = glay_fragment_gaps(f);
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->container, GLAY_GAPS_MULTICOL);
  EXPECT_EQ(g->count[GLAY_GAP_ROW], 0u);
  ASSERT_EQ(g->count[GLAY_GAP_COLUMN], 4u); // five columns of 80
  for (int i = 0; i < 4; i++) {
    const GLAY_LogicalRect & r = g->gaps[GLAY_GAP_COLUMN][i].rect;
    EXPECT_EQ(glay_unit_to_raw(r.offset.inline_offset), (5 + 80 + i * 110) * 64) << i;
    EXPECT_EQ(glay_unit_to_raw(r.size.inline_size), 30 * 64) << i;
    EXPECT_EQ(glay_unit_to_raw(r.offset.block_offset), 5 * 64) << i;
    EXPECT_EQ(glay_unit_to_raw(r.size.block_size), 20 * 64) << i;
  }
}

TEST(Multicol, WhatIsNotBuiltIsRefusedByName) {
  struct Case {
    const char * style, * inner, * want;
  };
  const Case rows[] = {
      {"columns:2;column-fill:balance", "X", "balanced columns (7.M2)"},
      {"columns:2;column-fill:balance-all", "X", "balanced columns (7.M2)"},
      {"columns:2;align-content:center", "X", "align-content of a multi-column container (7.M4)"},
      {"columns:2;margin-trim:block", "X", "margin-trim of a multi-column container (7.M4)"},
      {"columns:2;line-clamp:2", "X", "a line clamp of a multi-column container (7.M4)"},
      {"columns:2;height:20px", "<div class=m style='columns:2;height:50px;width:auto'><div style='height:90px'></div></div>",
          "fragmentation of a multi-column container (7.M3)"},
      {"columns:2;height:20px", "<div style='float:left;height:90px;width:5px'></div><div style='height:90px'></div>", "a float in a fragmentainer (7.B4b)"},
  };
  for (const Case & k : rows) {
    const Page p(cols(k.style, k.inner), kBase);
    const Context cx(p, false);
    const Laid l(cx, viewport());
    EXPECT_EQ(l.result, GLAY_OK) << k.style;
    ASSERT_FALSE(cx.refused.features.empty()) << k.style;
    EXPECT_EQ(cx.refused.features[0], k.want) << k.style;
  }
  // What makes no columns refuses nothing.
  for (const char * style : {"display:flex;columns:2;column-fill:balance", "columns:auto;column-fill:balance", "display:grid;columns:2", "display:contents;columns:2;column-fill:balance"}) {
    const Page p(cols(style, "X"), kBase);
    const Context cx(p, false);
    const Laid l(cx, viewport());
    EXPECT_EQ(l.result, GLAY_OK) << style;
    EXPECT_TRUE(cx.refused.features.empty()) << style << ": " << cx.refused.features[0];
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
