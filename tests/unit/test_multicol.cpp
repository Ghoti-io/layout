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

// Multi-column containers (CSS Multi-column Layout 1; design.md section 17). What the browsers lay out is in the corpus
// (`multicol-*`); here is what no page of a browser shows, and what is worked by hand from the text.

#include "../../src/flow/gaps.h"
#include "fragments.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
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
    if (box && node && glay_box_node(box) == node && glay_fragment_part(at.f) != GLAY_FRAGMENT_AHEAD && !(id == "m" && !out.empty())) { // (the columns are boxes of the element too)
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

// A float in the other writing mode with no room left in a column stays where it is, where any other monolith goes to the next.
TEST(Multicol, AnOrthogonalFloatStaysWhereItIs) {
  struct Case {
    const char * style, * want;
  };
  for (const Case & k : {Case{"writing-mode:vertical-rl", "0,40 80x30"}, Case{"contain:size", "150,0 30x80"}}) {
    EXPECT_EQ(places(cols("columns:2;height:100px", high(40) + "<div id=a style='float:left;width:30px;height:80px;" + k.style + "'></div>"), "a"), k.want)
        << k.style;
  }
}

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

// "This property applies to the first (or last) formatted lines of every column in the multi-column container" (CSS Inline 3, 6.1),
// where the innermost box that asks for a side is the one that has it. A line is 40px, 10 of them above the text and 10 below.
TEST(Multicol, TrimsTheLinesOfEveryColumn) {
  const struct {
    const char * trim, * style, * inner, * a, * b;
  } rows[] = {
      {"none", "", "X<br>X<br><b id=b>X</b><br>X<br>X", "0,0 100x100 100,0 100x100 200,0 100x40", "100,10 20x20"},
      {"trim-both", "", "X<br>X<br>X<br><b id=b>X</b><br>X", "0,0 100x100 100,0 100x60", "100,0 20x20"},
      {"trim-start", "", "X<br>X<br><b id=b>X</b><br>X<br>X", "0,0 100x100 100,0 100x100 200,0 100x30", "100,0 20x20"},
      {"trim-end", "", "X<br>X<br><b id=b>X</b><br>X<br>X", "0,0 100x100 100,0 100x100 200,0 100x30", "100,10 20x20"},
      {"trim-both", "text-box-trim:trim-start", "X<br>X<br>X<br><b id=b>X</b><br>X", "0,0 100x100 100,0 100x70", "100,10 20x20"},
      {"trim-both", "", "X<br>X</div><div>X<br><b id=b>X</b><br>X", "0,0 100x70", "100,0 20x20"},
      {"trim-both", "padding:5px 0;box-decoration-break:clone", "X<br>X<br><b id=b>X</b>", "0,0 100x100 100,0 100x50", "100,15 20x20"},
      {"trim-both;column-fill:balance;height:auto", "", "X<br>X<br><b id=b>X</b><br>X", "0,0 100x60 100,0 100x60", "100,0 20x20"},
  };
  for (const auto & k : rows) {
    const std::string body = cols("columns:3;height:100px;line-height:40px;text-box-edge:text;text-box-trim:" + std::string(k.trim),
        "<div id=a style='" + std::string(k.style) + "'>" + k.inner + "</div>");
    EXPECT_EQ(places(body, "a"), k.a) << k.trim << " " << k.style << " " << k.inner;
    EXPECT_EQ(places(body, "b"), k.b) << k.trim << " " << k.style << " " << k.inner;
  }
}

// Balanced columns are high enough for the edges `box-decoration-break: clone` repeats beside what is in them, as in both browsers. Columns of a
// given height that is less truncate those at the end (CSS Fragmentation 4, 4.4), as in Firefox.
TEST(Multicol, BalancedColumnsKeepRepeatedEdges) {
  const struct {
    const char * style, * inner, * want;
  } rows[] = {
      {"column-fill:balance;height:auto", "X<br>X<br>X", "0,0 100x30 100,0 100x30 200,0 100x30"},
      {"column-fill:balance;height:auto", "<div style='height:20px;contain:size'></div><div style='height:20px;contain:size'></div>", "0,0 100x30 100,0 100x30"},
      {"height:25px", "X<br>X<br>X", "0,0 100x25 100,0 100x25 200,0 100x30"},
  };
  for (const auto & k : rows) {
    const std::string body = cols(std::string("columns:4;width:400px;column-gap:0;line-height:20px;orphans:1;widows:1;") + k.style,
        std::string("<div id=a style='box-decoration-break:clone;border:solid;border-width:5px 0'>") + k.inner + "</div>");
    EXPECT_EQ(places(body, "a"), k.want) << k.style << " " << k.inner;
  }
}

// Where boxes span the columns, the container trims the start of every column of its first row and the end of every one of its last,
// as in Firefox; what they span between is trimmed by none. A box that asks for itself, cloned at breaks, is as anywhere.
TEST(Multicol, AContainerTrimsItsFirstAndItsLastRow) {
  const struct {
    const char * trim, * before, * style, * inner, * after, * a, * b;
  } rows[] = {
      {"trim-both", "", "", "X<br>X<br><b id=b>X</b><br>X", "S", "0,0 100x70 100,0 100x70", "100,0 20x20"},
      {"trim-both", "S", "", "X<br>X<br><b id=b>X</b><br>X", "", "0,10 100x70 100,10 100x70", "100,20 20x20"},
      {"trim-both", "S", "", "X<br>X<br><b id=b>X</b><br>X", "S", "0,10 100x80 100,10 100x80", "100,20 20x20"},
      {"trim-start", "S", "", "X<br>X<br><b id=b>X</b><br>X", "", "0,10 100x80 100,10 100x80", "100,20 20x20"},
      {"trim-end", "", "", "X<br>X<br><b id=b>X</b><br>X", "S", "0,0 100x80 100,0 100x80", "100,10 20x20"},
      {"none", "S", "text-box-trim:trim-both;box-decoration-break:clone", "X<br>X<br><b id=b>X</b><br>X", "S", "0,10 100x60 100,10 100x60", "100,10 20x20"},
  };
  const std::string s = "<div style='column-span:all;height:10px'></div>";
  for (const auto & k : rows) {
    const std::string body = cols("columns:2;width:200px;column-gap:0;column-fill:balance;height:auto;line-height:40px;text-box-edge:text;text-box-trim:" + std::string(k.trim),
        (*k.before ? s : "") + "<div id=a style='" + k.style + "'>" + k.inner + "</div>" + (*k.after ? s : ""));
    EXPECT_EQ(places(body, "a"), k.a) << k.trim << " " << k.before << "|" << k.after << " " << k.style;
    EXPECT_EQ(places(body, "b"), k.b) << k.trim << " " << k.before << "|" << k.after << " " << k.style;
  }
}

// Positioned boxes whose containing block a nested container's columns or a box that spans them divides, as in Chromium: they go on past
// the container's end in columns as high as the outer ones, and one found in a later row than it begins in is laid out in that. The last
// but one was lost, and the row above the spanning box of the last was as high as the positioned box after it needs.
TEST(Multicol, PositionedBoxesInNestedColumnsAndRows) {
  const std::string two = "columns:2;column-gap:0;column-fill:auto;";
  const auto at = [](const std::string & style) { return "<div id=p style='position:absolute;width:25px;" + style + "'></div>"; };
  const std::string s = "<div style='column-span:all;height:20px'></div>";
  const struct {
    std::string inner, p;
  } rows[] = {
      {"<div style='position:relative;height:200px'>" + at("top:50px;height:350px") + "</div>", "0,50 25x50 25,0 25x100 50,0 25x100 75,0 25x100"},
      {"<div style='position:relative'>" + at("top:800px;left:-200px;height:400px") + "</div>", "0,0 25x100 25,0 25x100 50,0 25x100 75,0 25x100"},
      {"<div style='position:relative'>" + at("top:200px;height:100px") + "</div>", "50,0 25x100"},
      {"<div style='height:400px'></div><div style='transform:translateX(0)'><div style='height:400px'></div><div style='position:absolute;width:25px;top:0'>"
       "<div style='height:400px'></div><div id=p style='position:fixed;width:25px;height:400px;top:0'></div></div></div>",
          "100,0 25x100 125,0 25x100 150,0 25x100 175,0 25x100"},
      {"<div style='position:relative;height:360px'><div style='height:180px'></div>" + s + at("top:0;bottom:0") + "</div>", "0,0 25x90 25,0 25x90 50,10 25x90 75,10 25x90"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols(two + "width:100px;height:100px", "<div style='" + two + "width:50px'>" + k.inner + "</div>"), "p"), k.p) << k.inner;
  }
  const std::string body = cols("columns:4;column-gap:0;width:100px;column-fill:balance;height:auto", "<div style='position:relative'>" + high(400, "a") + at("bottom:0;height:400px") +
          "<div style='column-span:all;height:5px'></div>" + high(400) + "</div>");
  EXPECT_EQ(places(body, "a"), "0,0 25x100 25,0 25x100 50,0 25x100 75,0 25x100");
  EXPECT_EQ(places(body, "p"), "0,105 25x100 25,105 25x100 50,105 25x100 75,105 25x100");
}

// A row of columns above a box that spans them is as high as what is positioned in it needs too, whole and wherever it begins; what reads the
// height of its containing block has there the part above that box. (As in Chromium and Firefox, all of these.)
TEST(Multicol, WhatIsPositionedAboveASpanningBoxMakesTheRowHigher) {
  const struct {
    const char * held, * p;
    int row;
  } rows[] = {
      {"", "display:none", 60},
      {"", "top:0;height:130px", 60},
      {"", "top:100px;height:60px", 60},
      {"", "top:0;height:300px", 100},
      {"", "top:200px;height:130px", 110},
      {"", "top:0;bottom:0", 60},
      {"height:360px", "top:0;height:360px", 120},
      {"height:360px", "top:0;bottom:0", 60},
      {"height:360px", "top:0;height:100%", 60},
      {"height:360px", "top:0;height:50%", 60},
      {"height:360px", "bottom:0;height:130px", 60},
      {"height:360px", "bottom:0;height:300px", 60},
      {"height:360px", "bottom:130px;height:130px", 60},
  };
  for (const auto & k : rows) {
    const std::string body = cols("columns:3;column-gap:0;width:240px;column-fill:balance;height:auto", "<div style='position:relative;" + std::string(k.held) + "'>" + high(180, "a") +
            "<div style='position:absolute;width:10px;" + k.p + "'></div><div id=s style='column-span:all;height:20px'></div>" + high(40) + "</div>");
    EXPECT_EQ(places(body, "s"), "0," + std::to_string(k.row) + " 240x20") << k.held << " " << k.p;
  }
}

// What is left of one that began above the spanning box makes the row below that no higher.
TEST(Multicol, WhatGoesOnBelowASpanningBoxMakesThatRowNoHigher) {
  const std::string held = "<div style='position:relative'><div style='position:absolute;width:10px;height:300px'></div>", s = "<div id=s style='column-span:all;height:20px'></div>";
  const std::string one = cols("columns:3;column-gap:0;width:240px;column-fill:balance;height:auto", held + high(180) + s + high(45, "b") + "</div>");
  EXPECT_EQ(places(one, "s"), "0,100 240x20");
  EXPECT_EQ(places(one, "b"), "0,120 80x15 80,120 80x15 160,120 80x15");
  EXPECT_EQ(places(one, "m"), "0,0 240x135");
  const std::string two = cols("columns:2;column-gap:0;column-fill:auto;width:240px;height:100px",
      "<div id=i style='columns:2;column-gap:0;column-fill:auto'>" + held + high(120) + s + high(40, "b") + "</div></div>");
  EXPECT_EQ(places(two, "i"), "0,0 120x100 120,0 120x60");
  EXPECT_EQ(places(two, "b"), "120,20 60x40");
}

// While the height of a row between two such boxes is looked for, only a part of the containing block is there to place a box from its end: no
// earlier fragment is asked to begin it for that. (It was, and the layout failed.)
TEST(Multicol, ABoxPlacedFromTheEndOfADividedBoxWaitsForThatEnd) {
  const std::string s = "<div style='column-span:all;height:20px'></div>";
  const std::string body = cols("columns:2;column-gap:0;column-fill:auto;width:240px;height:100px", "<div style='columns:2;column-gap:0;column-fill:auto'>"
          "<div style='position:relative;height:200px'><div id=p style='position:absolute;width:10px;height:130px;bottom:0'></div>" + s + high(40, "b") + s + "</div></div>");
  EXPECT_EQ(places(body, "b"), "0,20 60x20 60,20 60x20");
  EXPECT_EQ(places(body, "p"), "0,90 10x10 60,60 10x40 120,0 10x80");
}

// What goes on past the end of a box that ended where an outer column does is not lost where a spanning box follows it.
TEST(Multicol, WhatOverflowsAnEndedBoxIsInTheRowAboveASpanningBox) {
  const std::string body = cols("columns:2;column-gap:0;column-fill:auto;width:240px;height:100px", "<div style='columns:1;column-fill:auto'><div style='height:200px'>" +
          high(230, "a") + "<div id=s style='column-span:all;height:20px'></div>" + high(40, "b") + "</div></div>");
  EXPECT_EQ(places(body, "a"), "0,0 120x100 120,0 120x100 240,0 120x30");
  EXPECT_EQ(places(body, "s"), "240,30 120x20");
  EXPECT_EQ(places(body, "b"), "240,50 120x40");
}

// A positioned box is as far down the columns as its place is in its containing block, also where a part of that is higher than its column has room
// (what no break divides is in it, or a line): so much of the part is passed as the column has. (Chromium and Firefox, but for the last, where
// they differ and CSS 2, 10.1 has "the top ... of the padding box of the first" inline box. The layout failed in most of these.)
TEST(Multicol, APlaceIsCountedByTheColumnsAndNotByWhatOverflowsThem) {
  const auto at = [](const std::string & style) { return "<div id=p style='position:absolute;width:20px;" + style + "'></div>"; };
  const auto held = [](const std::string & style, const std::string & inner) { return "<div style='position:relative;" + style + "'>" + inner + "</div>"; };
  const std::string tall = high(130, "", "contain:size"), less = high(80, "", "contain:size"), s = "<div style='column-span:all;height:50px'></div>", line = high(20, "", "contain:size");
  const std::string edges = "padding:10px 0;", clone = edges + "box-decoration-break:clone;";
  const struct {
    std::string inner, p;
  } rows[] = {
      {held("", at("top:55px;height:10px") + tall + high(10)), "0,55 20x5 150,0 20x5"},
      {held("", at("top:60px;height:10px") + tall + high(10)), "150,0 20x10"},
      {held("", at("top:80px;height:10px") + tall + high(10)), "150,20 20x10"},
      {held("", at("top:80px;height:100px") + tall + high(10)), "150,20 20x40 300,0 20x60"},
      {held("", at("top:130px;height:10px") + tall + high(10)), "300,10 20x10"},
      {held("", at("top:190px;height:10px") + tall + high(10)), "450,10 20x10"},
      {held("", at("bottom:0;height:10px") + tall + high(10)), "300,10 20x10"},
      {held("", tall + at("height:10px") + high(10)), "300,10 20x10"},
      {held("height:200px", at("top:80px;height:10px") + tall + high(10)), "150,20 20x10"},
      {held("", at("top:140px;height:30px") + tall + tall + high(10)), "300,20 20x30"},
      // After a break inside it, below something, and in a row that a box that spans the columns has above it.
      {high(20) + held("", at("top:45px;height:10px") + high(10) + less + high(10)), "150,5 20x10"},
      {held("", at("top:130px;height:10px") + high(60) + less + high(10)), "300,10 20x10"},
      {s + held("", at("top:5px;height:10px") + line), "0,55 20x5 150,50 20x5"},
      {s + held("", at("top:10px;height:10px") + line + high(5)), "150,50 20x10"},
      {s + held("", at("top:15px;height:10px") + line + high(5)), "150,55 20x5 300,50 20x5"},
      {s + held("height:20px", at("bottom:0;height:10px") + line + line + line), "150,50 20x10"},
      // Cloned edges are of each part.
      {held(clone, at("top:70px;height:10px") + less + high(10)), "150,10 20x10"},
      {held(clone, at("top:95px;height:10px") + less + high(10)), "150,35 20x10"},
      {held(clone + "height:40px", at("top:75px;height:10px") + high(50)), "150,15 20x10"},
      {held(edges + "height:40px", at("top:75px;height:10px") + high(50)), "150,15 20x10"},
      // One of no height is still in the column that ends where it is.
      {held("", at("top:60px;height:0") + high(100)), "0,60 20x0"},
      {held("", at("top:61px;height:0") + high(100)), "150,1 20x0"},
      {"<div><span style='position:relative'>" + high(20) + less + at("top:90px;height:10px") + "</span></div>", "150,30 20x10"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols("columns:2;column-gap:0;column-fill:auto;width:300px;height:60px", k.inner), "p"), k.p) << k.inner;
  }
}

// While the height of a row is looked for, a box that is placed from the end of its containing block goes by the part of that which is there:
// that answer is of no other row. (It was kept for the row itself, which then asked for the box again, and the layout failed.)
TEST(Multicol, APlaceFoundWhileARowIsMeasuredIsNotKept) {
  const std::string body = cols("columns:2;column-gap:0;column-fill:auto;width:300px;height:60px", "<div style='column-span:all;height:50px'></div>" + high(20, "", "contain:size") +
          "<div id=r style='position:relative;height:20px'><div style='column-span:all'></div><div id=p style='position:absolute;width:20px;bottom:0;height:30px'></div></div>");
  const std::string got = places(body, "p");
  EXPECT_EQ(got.substr(0, got.find(' ', got.find(' ') + 1)), "150,50 20x10") << got;
  double sum = 0;
  for (size_t i = got.find('x'); i != std::string::npos; i = got.find('x', i + 1)) {
    sum += std::strtod(got.c_str() + i + 1, nullptr);
  }
  EXPECT_NEAR(sum, 30, 0.1) << got;
}

// A containing block that a box spanning the columns divides ends above it where its own part does: the blank under that part is none of its
// height. What begins past that end is under the spanning box, and what is placed from the end of the whole goes on right above it. A box that is
// found after the spanning one makes the row above it no higher. (All as in Chromium; the first four and the sixth in Firefox too.)
TEST(Multicol, ABoxBesideASpanningBoxCountsNoBlankAboveIt) {
  const auto doc = [](double head, const std::string & p, double rest) {
    return cols("columns:2;column-gap:0;width:300px;height:60px", high(20, "", "contain:size") + "<div style='position:relative'>" + (head > 0 ? high(head, "", "contain:size") : "") +
            "<div id=s style='column-span:all;height:10px'></div>" + high(rest) + "<div id=p style='position:absolute;width:20px;" + p + "'></div></div>");
  };
  const struct {
    double head;
    std::string p;
    double rest;
    std::string at;
  } rows[] = {
      {0, "top:0;height:30px", 20, "0,30 20x30"},
      {0, "top:15px;height:10px", 60, "0,45 20x10"},
      {0, "top:45px;height:30px", 20, "150,45 20x15 300,30 20x15"},
      {10, "bottom:0;height:10px", 20, "0,40 20x10"},
      {10, "top:15px;height:10px", 20, "0,35 20x10"},
      {10, "bottom:0;height:60px", 60, "0,30 20x30 150,30 20x30"},
      {10, "bottom:0;height:40px", 20, "150,0 20x20 0,30 20x20"},
      {10, "bottom:0;height:80px", 60, "150,0 20x20 0,30 20x30 150,30 20x30"},
      {20, "top:45px;height:30px", 20, "0,55 20x5 150,30 20x25"},
      {10, "top:5px;height:3px", 20, "150,5 20x3"}, // (by the text alone: 5px from where its containing block starts)
      // And what no break divides is placed so.
      {10, "top:5px;height:3px;contain:size", 20, "150,5 20x3"},
      {0, "top:0;height:30px;contain:size", 20, "0,30 20x30"},
      {10, "top:15px;height:10px;contain:size", 20, "0,35 20x10"},
      {10, "bottom:0;height:10px;contain:size", 20, "0,40 20x10"},
      {10, "bottom:0;height:40px;contain:size", 20, "150,0 20x40"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(doc(k.head, k.p, k.rest), "p"), k.at) << k.head << " " << k.p << " " << k.rest;
    EXPECT_EQ(places(doc(k.head, k.p, k.rest), "s"), "0,20 300x10") << k.head << " " << k.p << " " << k.rest;
  }
  // Nor does what no break divides in one that is itself divided.
  const std::string in = cols("columns:2;column-gap:0;width:300px;height:60px", high(20, "", "contain:size") + "<div style='position:relative'>" + high(10, "", "contain:size") +
          "<div id=s style='column-span:all;height:10px'></div>" + high(20) + "<div id=p style='position:absolute;width:20px;bottom:0'>" + high(40, "", "contain:size") + "</div></div>");
  EXPECT_EQ(places(in, "p"), "150,0 20x40");
  EXPECT_EQ(places(in, "s"), "0,20 300x10");
  // One that comes before the spanning box is in the column above it, whose blank end is the containing block's too (both browsers).
  for (const int head : {10, 20}) {
    const std::string body = cols("columns:2;column-gap:0;width:300px;height:60px", high(20, "", "contain:size") + "<div style='position:relative'>" + high(head, "", "contain:size") +
            "<div id=p style='position:absolute;width:20px;top:15px;height:0'></div><div id=s style='column-span:all;height:10px'></div>" + high(20) + "</div>");
    EXPECT_EQ(places(body, "p"), "150,15 20x0") << head;
    EXPECT_EQ(places(body, "s"), "0,20 300x10") << head;
  }
}

// Between two that span the columns the row holds nothing but a positioned box, whose place is in a column above: it is given it once.
TEST(Multicol, ABoxBetweenTwoSpanningBoxesIsPlacedAboveThem) {
  const std::string s = "<div style='column-span:all'></div>", p = "<div id=p style='position:absolute;width:20px;height:5px;top:";
  EXPECT_EQ(places(cols("columns:3", "<div style='position:relative'>X" + s + p + "10px'></div>" + s + "</div>"), "p"), "0,10 20x5");
  EXPECT_EQ(places(cols("columns:2;continue:discard", "<span style='position:relative'>X<div class=m style='columns:2'><div style='column-span:all;break-after:column'></div></div>" +
                p + "0'></div></span>" + s), "p"), "0,0 20x5");
}

// What a container that goes on in the next outer column lacks is asked for by the balanced columns around it: it is no less there than it is in a
// `height` of its own (Chromium).
TEST(Multicol, ANestedContainerSaysWhatRoomItLacks) {
  const std::string s = cols("columns:3;column-gap:0;width:300px", "X<div id=b style='padding:10px 0'><div style='columns:2;column-gap:0;column-fill:auto;height:70px'>X X X" + high(130) +
          "</div></div><div id=s style='column-span:all'></div>");
  EXPECT_EQ(places(s, "b"), "0,20 100x40 100,0 100x50");
  EXPECT_EQ(places(s, "s"), "0,60 300x0");
}

// A container with nothing in it is at the very end of a column, as any such box is; and so with a box in it that spans its columns (both browsers).
TEST(Multicol, AnEmptyContainerAtTheEndOfAColumn) {
  const std::string span = "<div style='column-span:all'></div>", ends = "<div style='column-span:all;break-after:column'></div>";
  for (const std::string & in : {std::string(), span, ends}) {
    const std::string s = cols("columns:3;column-gap:0;column-fill:auto;width:300px;height:60px", high(60) + "<div id=n style='columns:2'>" + in + "</div>" + high(10, "x"));
    EXPECT_EQ(places(s, "n"), "0,60 100x0") << in;
    EXPECT_EQ(places(s, "x"), "100,0 100x10") << in;
  }
  // One with something in it begins in the next.
  const std::string s = cols("columns:3;column-gap:0;column-fill:auto;width:300px;height:60px", high(60) + "<div id=n style='columns:2;column-gap:0'>" + high(20, "x") + "</div>");
  EXPECT_EQ(places(s, "n"), "100,0 100x10");
  const std::string t = cols("columns:3;column-gap:0;column-fill:auto;width:300px;height:60px", high(60) + "<div id=n style='columns:2;column-gap:0'>" + high(20, "x", "column-span:all") + "</div>");
  EXPECT_EQ(places(t, "n"), "100,0 100x20");
}

// A float fills the first column, so that what is under it is at the column's end and has no room: it is in the next column under the rest of the
// float, or, where that has too little room for what no break divides, in the one after (both browsers).
TEST(Multicol, WhatIsUnderAFloatThatFillsTheFirstColumn) {
  const std::string f = "<div style='float:left;width:5px;height:100px'></div>", u = high(100, "u", "contain:size");
  const std::string table = "<div style='display:table;width:100%;table-layout:fixed;border-spacing:0'><div style='display:table-row'><div style='display:table-cell'>";
  const auto doc = [&f](const std::string & x) { return cols("columns:4;column-gap:0;column-fill:auto;width:300px;height:60px", f + x); };
  for (const std::string & x : {table + u + "</div></div></div>", "<div id=x style='display:flow-root;width:100%'>" + u + "</div>", "<div id=x style='display:grid;width:100%'>" + u + "</div>",
           "<div id=x style='clear:left'>" + u + "</div>", "<div style='clear:left'>" + table + u + "</div></div></div></div>"}) {
    EXPECT_EQ(places(doc(x), "u"), "150,0 75x100") << x;
    EXPECT_TRUE(x.find("id=x") == std::string::npos || places(doc(x), "x") == "150,0 75x100") << x << places(doc(x), "x");
  }
}

// A legend is the upper border of its fieldset, whose padding box starts under it: in a later column than the fieldset where the legend is higher
// than what is left of its first. What is positioned is where it is with one long column.
TEST(Multicol, APaddingBoxThatStartsInALaterColumn) {
  const struct {
    const char * p, * at;
  } rows[] = {
      {"height:10px", "100,20 20x10"},
      {"height:90px", "100,20 20x80 200,0 20x10"},
      {"bottom:0;height:10px", "200,70 20x10"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols("columns:4;column-gap:0;column-fill:auto;width:400px;height:100px",
                         "<fieldset style='position:relative;margin:0;border:none;padding:0'><legend style='padding:0'>" + high(120, "") +
                             "<div id=p style='position:absolute;left:0;width:20px;" + k.p + "'></div>" + high(130, "") + "</legend>" + high(30, "") + "</fieldset>"),
                  "p"),
        k.at)
        << k.p;
  }
}

// A box that spans the columns of a container in these spans none of these, also where these go on right before it: they are not balanced for
// it, and what is beside it goes on in the first of them. (As in Chromium; Firefox does not carry out the break before it.)
TEST(Multicol, ASpannerOfAnInnerContainerIsNoneOfTheOuter) {
  const std::string two = "columns:2;column-gap:0;column-fill:auto;";
  const std::string body = cols("columns:3;column-gap:0;column-fill:auto;width:300px;height:60px", "<div id=o style='" + two + "'><div style='" + two + "height:70px'>" + high(130) +
          "<div id=k style='column-span:all;break-before:column;height:50px'></div></div>" + high(70, "y") + "</div>");
  EXPECT_EQ(places(body, "o"), "0,0 100x60 100,0 100x50");
  EXPECT_EQ(places(body, "k"), "100,0 50x50");
  EXPECT_EQ(places(body, "y"), "50,10 50x50 100,0 50x20");
}

// Four that a search of made-up documents found to depend on a condition that no other test did.
TEST(Multicol, RowsOfSmallThings) {
  const std::string two = "columns:2;column-gap:0;width:300px;height:auto;";
  // A flow root holds what would span the columns around it (both browsers).
  const std::string root = cols(two + "column-fill:auto", "<div style='display:flow-root'><div id=p style='column-span:all;height:20px;break-after:column'></div></div>" + high(20));
  EXPECT_EQ(places(root, "p"), "0,0 150x20");
  // A first part with nothing in it stays above the box that spans the columns (both browsers).
  const std::string none = cols(two + "column-fill:auto", high(40, "", "contain:size") + "<div id=a><div><div style='column-span:all'></div></div></div>");
  EXPECT_EQ(places(none, "a"), "0,40 150x0 0,40 150x0");
  // The least room that a container in the columns lacks is what the row above the box is made higher by (both browsers).
  const std::string inner = cols(two + "column-fill:auto", high(20, "", "contain:size") + "<div style='padding:10px 0'><div style='columns:2;column-gap:0;column-fill:auto;height:70px'>" +
          high(60) + high(130) + "</div></div><div id=s style='column-span:all'></div>");
  EXPECT_EQ(places(inner, "s"), "0,55 300x0");
  // A last row whose columns `max-height` limits is as high as they are, also where what made them so has moved to the next (Chromium).
  const std::string most = cols(two + "column-fill:auto;max-height:90px",
      "<div style='column-span:all;height:20px'></div><div style='position:relative;height:20px'><div id=p style='position:absolute;width:20px;top:80px;height:30px'></div></div>");
  EXPECT_EQ(places(most, "m"), "0,0 300x90");
  EXPECT_EQ(places(most, "p"), "150,30 20x30");
}

// Each part of a box is placed once: together they are as high as it is, whatever divides the box it is in, whether that box's height is
// known from the start or less than what it holds, and wherever a positioned one begins. (Every seventh of the shapes: each value of each
// property is met with each of every other.)
TEST(Multicol, EveryBoxIsPlacedOnce) {
  const std::string s = "<div style='column-span:all;height:20px'></div>";
  int shapes = 0, cases = 0, divided = 0, found_later = 0;
  for (const char * outer : {"columns:2;column-fill:auto;height:100px", "columns:3;column-fill:balance;height:auto", "columns:1;column-fill:auto;height:70px"}) {
    for (const char * inner : {"columns:2;column-fill:auto", "columns:2;column-fill:balance", "columns:1;column-fill:auto", "", "columns:2;column-fill:auto;height:150px"}) {
      for (const char * held : {"position:relative", "position:relative;height:200px", "position:relative;height:360px"}) {
        for (const int spans : {0, 1, 2}) {
          for (const int before : {0, 60, 180, 230}) {
            for (const char * at : {"", "top:0", "top:50px", "top:310px", "bottom:0", "bottom:40px"}) {
              if (shapes++ % 7) {
                continue;
              }
              const std::string body = cols("column-gap:0;width:240px;" + std::string(outer), "<div style='column-gap:0;" + std::string(inner) + "'><div style='" + held + "'>" +
                      high(before, "a") + "<div id=p style='position:absolute;width:10px;height:130px;" + at + "'><div id=q style='position:absolute;width:5px;height:90px;top:30px'></div></div>" +
                      (spans > 0 ? s : "") + high(40, "b") + (spans > 1 ? s : "") + "<div id=r style='position:absolute;width:10px;height:75px;" + at + "'></div></div></div>");
              const Page p(body, kBase);
              const RecycledContext cx(p);
              const Laid l(cx, viewport());
              ASSERT_EQ(l.result, GLAY_OK) << l.field << body;
              const std::pair<const char *, double> all[] = {{"a", before}, {"b", 40}, {"p", 130}, {"q", 90}, {"r", 75}};
              for (const auto & k : all) {
                const std::string got = of(p, l.r, k.first);
                double sum = 0;
                int parts = 0;
                for (size_t i = got.find('x'); i != std::string::npos; i = got.find('x', i + 1)) {
                  parts++;
                  sum += std::strtod(got.c_str() + i + 1, nullptr);
                }
                EXPECT_NEAR(sum, k.second, 0.1) << k.first << ": " << got << "\n" << body;
                divided += parts > 1;
              }
              cases++;
              found_later += std::string(at).find("bottom") == 0;
            }
          }
        }
      }
    }
  }
  EXPECT_EQ(cases, (3 * 5 * 3 * 3 * 4 * 6 + 6) / 7);
  EXPECT_GT(divided, cases / 2);
  EXPECT_GT(found_later, 0);
}

// The columns are as low as they can be though what is trimmed at the breaks makes the parts lower together than the whole is (the text,
// "the shortest column height possible", and Firefox; Chromium has the first at 73.33px).
TEST(Multicol, TrimmedLinesAreBalancedToTheLeastHeight) {
  const struct {
    const char * trim;
    int lines;
    const char * a;
  } rows[] = {
      {"trim-both", 6, "0,0 100x60 100,0 100x60 200,0 100x60"},
      {"trim-start", 6, "0,0 100x70 100,0 100x70 200,0 100x70"},
      {"trim-end", 6, "0,0 100x70 100,0 100x70 200,0 100x70"},
      {"none", 6, "0,0 100x80 100,0 100x80 200,0 100x80"},
      {"trim-both", 9, "0,0 100x100 100,0 100x100 200,0 100x100"},
      {"trim-both", 4, "0,0 100x60 100,0 100x60"},
      {"trim-both", 5, "0,0 100x60 100,0 100x60 200,0 100x20"},
  };
  for (const auto & k : rows) {
    std::string lines = "X";
    for (int i = 1; i < k.lines; i++) {
      lines += "<br>X";
    }
    for (const bool own : {false, true}) {
      const std::string trim = "text-box-edge:text;text-box-trim:" + std::string(k.trim);
      const std::string body = cols("columns:3;column-fill:balance;height:auto;orphans:2;widows:2;line-height:40px;" + (own ? "" : trim),
          "<div id=a style='" + (own ? trim + ";box-decoration-break:clone" : "") + "'>" + lines + "</div>");
      EXPECT_EQ(places(body, "a"), k.a) << k.trim << " " << k.lines << " " << own;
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
  // They are counted from the container's first row on.
  const struct {
    const char *style, *a, *b;
  } rows[] = {{"columns:3;height:20px", "0,0 100x20 100,0 100x20 200,0 100x20 300,0 100x140", "300,140 100x10"},
      {"columns:3;column-height:20px;column-wrap:wrap", "0,0 100x20 100,0 100x20 200,0 100x20 0,40 100x140", "0,180 100x10"}};
  for (const auto & k : rows) {
    const Page p(cols(k.style, high(200, "a") + high(10, "b")), kBase);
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
      EXPECT_EQ(of(p, r, "a"), k.a) << k.style;
      EXPECT_EQ(of(p, r, "b"), k.b) << k.style;
    }
    glay_layout_result_unref(r);
    glay_context_destroy(c);
  }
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

// So with one paragraph in many columns: its text is shaped once and kept from column to column, which it is only where the
// columns are laid out with the context's allocator, as a page has them.
TEST(Multicol, LinesInManyColumnsCostWhatTheyAre) {
  for (const char * inside : {"", "padding:3px 0", "overflow:clip"}) {
    size_t before = 0;
    for (const int lines : {100, 200, 400}) {
      std::string text;
      for (int i = 0; i < lines; i++) {
        text += "XX XX<br>";
      }
      Counter c;
      size_t cost = 0;
      {
        const Page p(cols("columns:3;height:40px", "<div id=a style='" + std::string(inside) + "'>" + text + "</div>"), kBase);
        const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &c.a);
        const size_t made = c.count;
        const Laid l(cx, viewport());
        ASSERT_EQ(l.result, GLAY_OK) << l.field;
        cost = c.count - made;
        EXPECT_GE(fragments_of(of(p, l.r, "a")), static_cast<size_t>(lines) / 2) << inside;
      }
      EXPECT_EQ(c.live, 0u) << inside;
      if (before) {
        EXPECT_LE(cost, before * 22 / 10) << lines << " lines, " << before << " before; " << inside;
      }
      before = cost;
    }
  }
}

// A page whose style changes is laid out as one that was made so.
// A height is tried anew only a bounded number of times, whatever the content.
TEST(Multicol, BalancingCostsABoundedNumberOfPages) {
  for (const char * kind : {"divided", "whole", "lines", "steps"}) {
    size_t before = 0;
    for (const int count : {60, 120, 240}) {
      std::string inner;
      for (int i = 0; i < count; i++) {
        inner += *kind == 'd' ? high(17) : *kind == 'w' ? high(17, "", "contain:size") : *kind == 'l' ? "XX XX<br>" : high(10 + i, "", "contain:size");
      }
      Counter c;
      size_t cost = 0;
      {
        const Page p(cols("columns:7;column-fill:balance", inner), kBase);
        const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &c.a);
        const size_t made = c.count;
        const Laid l(cx, viewport());
        ASSERT_EQ(l.result, GLAY_OK) << kind << ": " << l.field;
        cost = c.count - made;
      }
      EXPECT_EQ(c.live, 0u) << kind;
      if (before) {
        EXPECT_LE(cost, before * 3) << count << " of " << kind << ", " << before << " before";
      }
      before = cost;
    }
  }
}

// Columns in columns in columns: an inner container is not balanced anew at each height the outer one tries.
TEST(Multicol, BalancingInBalancingDoesNotMultiply) {
  size_t before = 0;
  std::string inner = high(20, "", "contain:size");
  for (int depth = 1; depth <= 12; depth++) {
    inner = "<div class=m style='columns:2;width:auto;column-fill:balance'>" + high(20, "", "contain:size") + inner + high(31) + "</div>";
    Counter c;
    size_t cost = 0;
    {
      const Page p(inner, kBase);
      const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &c.a);
      const size_t made = c.count;
      const Laid l(cx, viewport());
      ASSERT_EQ(l.result, GLAY_OK) << l.field;
      cost = c.count - made;
    }
    EXPECT_EQ(c.live, 0u);
    if (depth > 4) {
      /* A power of the depth: what doubles with each would be past this from the eighth on. */
      const double more = depth / (depth - 1.0);
      EXPECT_LE(static_cast<double>(cost), static_cast<double>(before) * more * more * more * more) << depth << ", " << before << " before";
    }
    before = cost;
  }
}

TEST(Multicol, BalancedColumnsAtTheLimits) {
  const Page p(cols("columns:9;column-fill:balance", high(50, "a", "contain:size") + high(50, "b", "contain:size") + high(91, "c")), kBase);
  const struct {
    uint64_t columns, restarts;
    GLAY_Result result;
    const char * want;
  } rows[] = {
      {0, 0, GLAY_OK, "0,0 33.328125x50 33.328125,0 33.328125x50 66.671875,0 33.328125x50 100,0 33.328125x41"},
      {3, 0, GLAY_OK, "0,0 33.328125x50 33.328125,0 33.328125x50 33.328125,50 33.328125x20.5 66.671875,0 33.328125x70.5"},
      {1, 0, GLAY_OK, "0,0 33.328125x50 0,50 33.328125x50 0,100 33.328125x91"},
      {3, 2, GLAY_ERR_LIMIT, ""},
  };
  for (const auto & k : rows) {
    GLAY_Limits asked{}, limits{};
    asked.max_columns = k.columns;
    asked.max_restarts = k.restarts;
    ASSERT_EQ(glay_limits_resolve(&asked, &limits, nullptr), GLAY_OK);
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.strict = true;
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    const GLAY_Environment env = viewport();
    GLAY_LayoutResult * r = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(c, &env, &r, &e), k.result) << (e.message ? e.message : "");
    if (r) {
      EXPECT_EQ(of(p, r, "a") + " " + of(p, r, "b") + " " + of(p, r, "c"), k.want) << k.columns;
    }
    else {
      EXPECT_STREQ(e.field, "max_restarts");
    }
    glay_layout_result_unref(r);
    glay_context_destroy(c);
  }
}

// How high balanced columns are, by hand from the text; the pages the browsers have are in the corpus.
struct Balanced {
  const char * style;
  std::string inner;
  const char * want; // of the container
};

std::vector<Balanced> balanced_rows() {
  const auto whole = [](int h, const char * style = "") { return high(h, "", std::string("contain:size;") + style); };
  return {
      {"columns:3", high(90), "0,0 300x30"},
      {"columns:3", whole(30) + whole(30) + whole(30) + whole(30), "0,0 300x60"},
      // With room for the padding and a unit the box could be cut there, 66px high, but between the two no break point is: neither browser looks for that.
      {"columns:3", whole(60) + whole(60) + "<div style='padding:6px 0'>" + high(56) + "</div>", "0,0 300x68"},
      {"columns:3", "<div style='padding-top:50px'>" + high(20) + "</div>", "0,0 300x70"},
      // A box cut anywhere fits as soon as there is any more room: 50 + 20.5 and 70.5.
      {"columns:3", whole(50) + whole(50) + high(91), "0,0 300x70.5"},
      {"columns:3", high(91) + whole(50) + whole(50), "0,0 300x70.5"},
      {"columns:3", "<table cellspacing=0 cellpadding=0><tr><td>" + high(91, "", "width:9px") + "</table>" + whole(50) + whole(50), "0,0 300x70.5"},
      {"columns:3", "<i style='float:left;width:9px'>" + high(91, "") + "</i>" + whole(50, "clear:both") + whole(50), "0,0 300x70.5"},
      {"columns:3", "<div style='display:flex'>" + high(91, "", "width:9px") + "</div>" + whole(50) + whole(50), "0,0 300x70.5"},
      // A row of a table or a flex container is as low as the tallest thing in it, which only its columns say.
      {"columns:3", "<div style='display:flex'><div>" + high(100, "", "width:9px") + "</div><div>" + whole(50, "width:9px") + whole(50) + whole(20) + "</div></div>", "0,0 300x50"},
      {"columns:3", "<table cellspacing=0 cellpadding=0><tr><td>" + high(100, "", "width:9px") + "<td>" + whole(50, "width:9px") + whole(50) + whole(20) + "</table>", "0,0 300x50"},
      // An avoided break is no way to be lower, unless the height may not be more.
      {"columns:3", whole(20) + whole(20, "break-before:avoid") + whole(20), "0,0 300x40"},
      {"columns:3;max-height:30px", whole(20) + whole(20, "break-before:avoid") + whole(20), "0,0 300x30"},
      {"columns:2;orphans:3", "X<br>X<br>X<br>X", "0,0 300x60"},
      {"columns:2;widows:3", "X<br>X<br>X<br>X", "0,0 300x60"},
      // `widows` that cannot be had with `orphans` makes nothing higher, as in both browsers.
      {"columns:2;orphans:2;widows:2", "X<br>X<br>X", "0,0 300x40"},
      // Where so many have no room in a column so low it does, but not at the end of the first column.
      {"columns:4;orphans:1;widows:2", "<p style='margin:0'>X<br>X</p><p style='margin:0'>X<br>X</p>", "0,0 300x40"},
      {"columns:4;orphans:1;widows:2", "X<br>X", "0,0 300x20"},
      {"columns:3;orphans:1;widows:2", "X<br>X<br>X", "0,0 300x40"},
      // The lines of a box that is kept together have room and its end edge has not: the columns are higher by what that lacks, not by what the
      // boxes after it do.
      {"columns:2", high(60) + "<div style='break-inside:avoid;padding:5px 0'>X<br>X</div>" + whole(50) + whole(45), "0,0 300x110"},
      // The box after an avoided break is not cut where nothing in it is before the break: the columns are as high as lets a piece of it in.
      {"columns:2", high(25) + high(50) + high(25, "", "break-before:avoid") + high(50), "0,0 300x100"},
      {"columns:2", high(25) + high(50, "", "break-after:avoid") + high(25) + high(50), "0,0 300x100"},
      {"columns:2", high(25) + high(50) + "<div style='break-before:avoid;height:25px'>X</div>" + high(50), "0,0 300x95"},
      {"columns:2", high(25) + high(50) + "<div style='break-before:avoid'>" + whole(10) + whole(15) + "</div>" + high(50), "0,0 300x85"},
      {"columns:2", high(25) + high(50) + "<div style='break-before:avoid;padding:5px 0'>" + high(15) + "</div>" + high(50), "0,0 300x90"}, // which cuts the inner box, as at 90px set by hand
      {"columns:2", high(25) + high(50, "", "break-before:avoid") + high(25, "", "break-before:avoid") + high(50, "", "break-before:avoid"), "0,0 300x150"},
      {"columns:3", high(30) + high(30) + high(30, "", "break-before:avoid") + high(30) + high(30) + high(30, "", "break-before:avoid"), "0,0 300x90"},
      {"columns:2", "<div style='display:flex;flex-wrap:wrap'>" + high(25, "", "width:150px") + high(50, "", "width:150px") + high(5, "", "width:75px") + high(25, "", "width:75px;break-before:avoid") + high(50, "", "width:150px") + "</div>", "0,0 300x100"},
      // Where the content shared out among them divides it, it is divided.
      {"columns:2", high(25) + high(50) + high(27, "", "break-before:avoid") + high(50), "0,0 300x76"},
      {"columns:3", "<input style='display:block;margin:0;border:0;padding:0;width:100px;height:100px'>", "0,0 300x100"},
      // Of heights: the container's own, and the most and the least it may be.
      // What is blank at the end of a flex container that is kept together is lacked too: the columns are as high as holds it.
      {"columns:2", std::string() + "<div style='display:flex;align-items:start;break-inside:avoid;height:30px'>X</div>" +
              "<div style='display:flex;align-items:start;break-inside:avoid;height:50px'>X</div>" +
              "<div style='display:flex;align-items:start;break-inside:avoid;height:80px'>X</div>" +
              "<div style='display:flex;align-items:start;break-inside:avoid;height:90px'>X</div>", "0,0 300x160"},
      // And what alignment puts above the content: the line is past the column with room left over it.
      {"columns:2", std::string() + "<div style='display:flex;align-items:end;break-inside:avoid;height:30px'>X</div>" +
              "<div style='display:flex;align-items:end;break-inside:avoid;height:50px'>X</div>" +
              "<div style='display:flex;align-items:end;break-inside:avoid;height:80px'>X</div>" +
              "<div style='display:flex;align-items:end;break-inside:avoid;height:90px'>X</div>", "0,0 300x160"},
      {"columns:3;height:200px", high(90), "0,0 300x200"},
      {"columns:3;height:20px", high(90), "0,0 300x20"},
      {"columns:3;min-height:200px", high(90), "0,0 300x200"},
      {"columns:3", "", "0,0 300x0"},
      {"columns:3", whole(20) + whole(90, "break-before:column"), "0,0 300x90"},
      {"columns:3", whole(20) + high(90, "", "break-before:column"), "0,0 300x45"},
  };
}

TEST(Multicol, BalancedColumnsAreAsLowAsTheContentLetsThem) {
  for (const auto & k : balanced_rows()) {
    EXPECT_EQ(places(cols(std::string("column-fill:balance;") + k.style, k.inner), "m"), k.want) << k.style << " " << k.inner;
  }
}

// The boxes that `want` names, in balanced columns 100px wide, as it writes them.
std::string held(const char * name, const std::string & style, const std::string & inner, const std::string & want) {
  const Page p(cols(std::string("columns:3;column-fill:balance;") + style, inner), kBase + "div{min-width:0}");
  const RecycledContext cx(p);
  const Laid l(cx, viewport());
  EXPECT_EQ(l.result, GLAY_OK) << name << " " << l.field;
  if (l.result != GLAY_OK) {
    return "";
  }
  std::string got;
  std::istringstream like(want);
  for (std::string word; like >> word;) {
    if (!std::isalpha(static_cast<unsigned char>(word[0]))) {
      continue;
    }
    got += (got.empty() ? "" : " | ") + word;
    const size_t own = got.size();
    bool beside = false;
    std::istringstream all(of(p, l.r, word));
    double x, y, w, h;
    for (char c; all >> x >> c >> y >> w >> c >> h;) {
      const int left = static_cast<int>(x) % 100;
      const std::string one = " " + std::to_string(static_cast<int>(x) / 100) + ":" + (left ? std::to_string(left) + "," : "") + std::to_string(std::lround(y)) + "+" + std::to_string(std::lround(h));
      if ((h || !beside) && got.find(one, own) == std::string::npos) { // not a box's fragments beside what goes on past its end, nor a table's grid
        got += one;
      }
      beside = true;
    }
  }
  return got;
}

// Columns of no set height are measured in columns without an end, which a forced break in a table ends: there is nothing there for the
// table to fill (CSS Fragmentation 3, 5.3 speaks of "any remaining fragmentainer extent", and there is none). The table is then as high as
// Chromium makes it: a row keeps the height the whole table gave it in the column before the break. Firefox divides no table in columns.
TEST(Multicol, AForcedBreakInATableEndsAColumnWithoutAnEnd) {
  const std::string kids = high(20) + high(20, "b", "break-before:column") + high(20);
  const std::string sheet = " table{border-spacing:0;width:100%} td{padding:0;vertical-align:top}";
  const struct {
    const char * what;
    std::string inner;
    const char * want;
  } cases[] = {
      {"a cell", "<table><tr><td>" + kids + "</td></tr></table>", "60"},
      {"a cell of a table in a cell", "<table><tr><td><table><tr><td>" + kids + "</td></tr></table></td></tr></table>", "60"},
      {"a cell that spans rows", "<table><tr><td rowspan=2>" + kids + "</td><td>" + high(10) + "</td></tr><tr><td>" + high(10) + "</td></tr></table>",
          "60"},
      {"beside a taller cell", "<table><tr><td>" + kids + "</td><td>" + high(90) + "</td></tr></table>", "90"},
      {"a table of a set height", "<table style='height:90px'><tr><td>" + kids + "</td></tr></table>", "90"},
      {"a cell of a set height", "<table><tr><td style='height:90px'>" + kids + "</td></tr></table>", "90"},
      {"between rows",
          "<table><tr><td>" + high(20) + "</td></tr><tr style='break-before:column'><td>" + high(20, "b") + "</td></tr><tr><td>" + high(20) +
              "</td></tr></table>",
          "40"},
  };
  for (const auto & k : cases) {
    for (const char * fill : {"balance", "auto"}) {
      for (const char * outer : {"block", "flow-root", "flex", "grid"}) {
        // (A flex or grid container around the columns measures them first.)
        const std::string body = std::string("<div style='display:") + outer + "'>" +
            "<div id=m class=m style='columns:2;column-fill:" + fill + "'>" + k.inner + "</div></div>";
        EXPECT_EQ(places(body, "m", sheet), std::string("0,0 300x") + k.want) << k.what << " " << fill << " " << outer;
        EXPECT_EQ(places(body, "b", sheet).substr(0, 4), "150,") << k.what << " " << fill << " " << outer;
      }
    }
  }
}

// What is positioned in the columns is content that they hold, as in both browsers: `column:left,top+height` in whole pixels, as Chromium has
// them, but for the static one, where it takes 50px and 45 will do (Firefox divides nothing in a table cell or beside an inline box, and forgets forced breaks in a positioned box).
// Columns that are filled in turn and have no height of their own are as high as what is in them reaches, in both too; but a break that is forced in
// a positioned box counts there as in balanced ones, where Chromium measures the box undivided and Firefox does not divide it.
TEST(Multicol, BalancedColumnsHoldWhatIsPositionedInThem) {
  const struct {
    const char * name, * style, * inner, * want;
  } rows[] = {
      {"taller than the flow, in the first column", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px"
          ";'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 0:0+67 1:0+67 2:0+67 | a 0:0+30 | b 0:30+30 | c 1:0+30"},
      {"begins in the second column", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:40px;height:60px'></div><div id=a style='contain:size;height:30"
          "px;'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 1:7+27 2:0+33 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"bottom 0", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;bottom:0;height:20px'></div><div id=a style='contain:size;height:30"
          "px;'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 2:10+20 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"height 100%", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:100%'></div><div id=a style='contain:size;height:30px;"
          "'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 0:0+30 1:0+30 2:0+30 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"whole and taller than the columns", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:80px;contain:size'></div><div id=a style='contain:size"
          ";height:30px;'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 0:0+80 | a 0:0+30 | b 0:30+30 | c 1:0+30"},
      {"whole, its flow shorter", "",
          "<div id=p style='position:relative;'><div id=x style='contain:size;height:80px;position:absolute;top:0;width:20px'></div><div id=a style='contain:size"
          ";height:30px;'></div></div>",
          "x 0:0+80 | a 0:0+30"},
      {"past the last column", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:80px;height:60px'></div><div id=a style='contain:size;height:30"
          "px;'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 1:33+13 2:0+47 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"past the last column, a box after", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:20px;height:200px'></div><div id=a style='contain:size;height:3"
          "0px;'></div></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div>",
          "x 0:20+53 1:0+73 2:0+73 | a 0:0+30 | b 0:30+30 | c 1:0+30"},
      {"only positioned", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:90px'></div></div>",
          "x 0:0+30 1:0+30 2:0+30"},
      {"static, late", "",
          "<div id=p style='position:relative;'><div id=a style='contain:size;height:30px;'></div><div id=b style='contain:size;height:30px;'></div><div id=x sty"
          "le='position:absolute;width:20px;height:60px'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "a 0:0+30 | b 1:0+30 | x 1:30+15 2:0+45 | c 2:0+30"},
      {"with a height that caps", "height:50px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px"
          ";'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 0:0+50 1:0+50 2:0+50 3:0+50 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"with a height that is less", "height:20px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px"
          ";'></div><div id=b style='contain:size;height:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 0:0+20 1:0+20 2:0+20 3:0+20 4:0+20 5:0+20 6:0+20 7:0+20 8:0+20 9:0+20 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"a forced break in it", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:20px'><div id=d style='contain:size;height:10px;'></div><div id=e "
          "style='contain:size;height:10px;break-before:column'></div></div><div id=a style='contain:size;height:30px;'></div><div id=b style='contain:size;heigh"
          "t:30px;'></div><div id=c style='contain:size;height:30px;'></div></div>",
          "x 0:0+30 1:0+10 | d 0:0+10 | e 1:0+10 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"lines of an inline box", "",
          "<div id=p style=''>X<br><span style='position:relative'>X <div id=x style='position:absolute;width:20px;bottom:0;height:10px'></div>X<br>X X<br>X</spa"
          "n></div>",
          "x 1:30+10"},
      {"blocks in it", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;'><div id=a style='contain:size;height:50px;'></div><div id=b"
          " style='contain:size;height:50px;'></div><div id=c style='contain:size;height:50px;'></div></div></div>",
          "x 0:0+50 1:0+50 2:0+50 | a 0:0+50 | b 1:0+50 | c 2:0+50"},
      {"blocks in it, one avoided", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;'><div id=a style='contain:size;height:30px;'></div><div id=b"
          " style='contain:size;height:30px;break-before:avoid'></div><div id=c style='contain:size;height:30px;'></div></div></div>",
          "x 0:0+30 1:0+30 2:0+30 | a 0:0+30 | b 1:0+30 | c 2:0+30"},
      {"lines in it, orphans 3", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;orphans:3'>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div>",
          "x 0:0+60 1:0+60 2:0+20"},
      {"a tall whole box in it", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;'><div id=a style='contain:size;height:10px;'></div><div id=b"
          " style='contain:size;height:70px;'></div><div id=c style='contain:size;height:10px;'></div></div></div>",
          "x 0:0+70 1:0+70 2:0+10 | a 0:0+10 | b 1:0+70 | c 2:0+10"},
      {"forced, tall pieces", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;'><div id=a style='height:90px'></div><div id=b style='height"
          ":90px;break-before:column'></div></div><div id=d style='contain:size;height:30px;'></div></div>",
          "x 0:0+90 1:0+90 | a 0:0+90 | b 1:0+90 | d 0:0+30"},
      {"forced in both", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;'><div id=a style='height:40px'></div><div id=b style='height"
          ":40px;break-before:column'></div></div><div id=d style='contain:size;height:30px;'></div><div id=e style='contain:size;height:30px;break-before:column"
          "'></div></div>",
          "x 0:0+40 1:0+40 | a 0:0+40 | b 1:0+40 | d 0:0+30 | e 1:0+30"},
      {"forced in it, three times", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:60px;'><div id=a style='height:40px'></div><div id=b style='height"
          ":20px;break-before:column'></div><div id=c style='height:20px;break-before:column'></div><div id=d style='height:50px;break-before:column'></div></div"
          "></div>",
          "x 0:0+50 1:0+50 2:0+50 3:0+50 | a 0:0+40 | b 1:0+20 | c 2:0+20 | d 3:0+50"},
      {"late, top 0", "",
          "<div id=p style='position:relative;'><div id=a style='contain:size;height:30px;'></div><div id=b style='contain:size;height:30px;'></div><div id=c sty"
          "le='contain:size;height:30px;'></div><div id=x style='position:absolute;width:20px;top:0;height:200px'></div></div>",
          "a 0:0+30 | b 0:30+30 | c 1:0+30 | x 0:0+67 1:0+67 2:0+67"},
      {"late, top 0, after a forced break", "",
          "<div id=p style='position:relative;'><div id=a style='contain:size;height:30px;'></div><div id=b style='contain:size;height:30px;break-before:column'>"
          "</div><div id=c style='contain:size;height:30px;'></div><div id=x style='position:absolute;width:20px;top:0;height:200px'></div></div>",
          "a 0:0+30 | b 1:0+30 | c 1:30+30 | x 0:0+100 1:0+100"},
      {"in a relative box in columns, contained by the container", "position:relative",
          "<div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px;'></div><div id=b style='contain:siz"
          "e;height:30px;'></div>",
          "x 0:0+200 | a 0:0+30 | b 1:0+30"},
      {"in a scroll container", "",
          "<div id=s style='overflow:hidden;height:40px'><div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'><"
          "/div></div></div><div id=a style='contain:size;height:30px;'></div>",
          "s 0:0+40 | x 0:0+200 | a 1:0+30"},
      {"in a flex item", "",
          "<div id=s style='display:flex'><div id=p style='position:relative;height:20px;width:60px'><div id=x style='position:absolute;width:20px;top:0;height:2"
          "00px'></div></div></div><div id=a style='contain:size;height:30px;'></div>",
          "s 0:0+20 | x 0:0+67 1:0+67 2:0+67 | a 0:20+30"},
      {"in a cell", "",
          "<div id=s style='display:table'><div id=q style='display:table-cell'><div id=p style='position:relative;height:20px;width:60px'><div id=x style='posit"
          "ion:absolute;width:20px;top:0;height:200px'></div></div></div></div><div id=a style='contain:size;height:30px;'></div>",
          "s 0:0+20 | q 0:0+20 | x 0:0+67 1:0+67 2:0+67 | a 0:20+30"},
      {"of an inline box", "",
          "<div id=p style=''><span style='position:relative'>X<div id=x style='position:absolute;width:20px;top:0;height:200px'></div></span></div><div id=a sty"
          "le='contain:size;height:30px;'></div>",
          "x 0:0+67 1:0+67 2:0+67 | a 0:20+30"},
      {"of an inline box of the container's own", "column-fill:auto;height:60px",
          "X<br>X <span style='position:relative'>X<div id=x style='position:absolute;width:20px;top:0;left:0;height:100px'></div></span>",
          "x 0:40,20+40 1:40,0+60"},
      {"two of them", "",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:100px'></div><div id=y style='position:absolute;top:50"
          "px;left:30px;width:20px;height:200px'></div><div id=a style='contain:size;height:30px;'></div></div>",
          "x 0:0+83 1:0+17 | y 0:30,50+33 1:30,0+83 2:30,0+83 | a 0:0+30"},
      {"below a negative margin", "",
          "<div id=a style='contain:size;height:50px;'></div><div id=p style='position:relative;margin-top:-20px'><div id=x style='position:absolute;width:20px;t"
          "op:0;height:200px'></div></div><div id=b style='contain:size;height:10px;'></div>",
          "a 0:0+50 | x 0:30+47 1:0+77 2:0+77 | b 0:30+10"},
      {"a min-height", "min-height:100px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px"
          ";'></div></div>",
          "x 0:0+67 1:0+67 2:0+67 | a 0:0+30"},
      {"a max-height", "max-height:40px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px"
          ";'></div></div>",
          "x 0:0+40 1:0+40 2:0+40 3:0+40 4:0+40 | a 0:0+30"},
      {"filled in turn, taller than the flow, may be divided", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;h"
          "eight:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+200 | x 0:0+200 | a 0:0+30"},
      {"filled in turn, taller than the flow, whole", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px;contain:size'></div><div id=a style='c"
          "ontain:size;height:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+200 | x 0:0+200 | a 0:0+30"},
      {"filled in turn, begins past the flow", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:90px;height:20px'></div><div id=a style='contain:size"
          ";height:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+110 | x 0:90+20 | a 0:0+30"},
      {"filled in turn, begins past the flow, whole", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:90px;height:20px;contain:size'></div><div id=a style="
          "'contain:size;height:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+110 | x 0:90+20 | a 0:0+30"},
      {"filled in turn, only positioned", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:90px'></div></div>",
          "m 0:0+90 | x 0:0+90"},
      {"filled in turn, blocks", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:20px'><div id=c style='contain:size;height:40px;'></div>"
          "<div id=d style='contain:size;height:40px;'></div><div id=e style='contain:size;height:40px;'></div></div><div id=a style='contain:size;heig"
          "ht:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+120 | x 0:0+120 | a 0:0+30"},
      {"filled in turn, lines", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:20px'>X<br>X<br>X<br>X<br>X</div><div id=a style='contai"
          "n:size;height:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+100 | x 0:0+100 | a 0:0+30"},
      {"filled in turn, the container contains it", "column-fill:auto;position:relative",
          "<div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px;'></div><div id=b style='c"
          "ontain:size;height:30px;'></div>",
          "m 0:0+60 | x 0:0+200 | a 0:0+30"},
      {"filled in turn, max-height above", "column-fill:auto;max-height:300px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;h"
          "eight:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+200 | x 0:0+200 | a 0:0+30"},
      {"filled in turn, max-height between", "column-fill:auto;max-height:100px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;h"
          "eight:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+100 | x 0:0+100 1:0+100 | a 0:0+30"},
      {"filled in turn, max-height between, whole", "column-fill:auto;max-height:100px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:80px;contain:size'></div><div id=a style='co"
          "ntain:size;height:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+80 | x 0:0+80 | a 0:0+30"},
      {"filled in turn, min-height", "column-fill:auto;min-height:100px",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;h"
          "eight:30px;'></div><div id=b style='contain:size;height:30px;'></div></div>",
          "m 0:0+200 | x 0:0+200 | a 0:0+30"},
      {"filled in turn, in flow, past the box it is in", "column-fill:auto",
          "<div id=p style='height:30px'><div id=x style='contain:size;height:200px;'></div></div><div id=a style='contain:size;height:30px;'></div>",
          "m 0:0+200 | x 0:0+200 | a 0:30+30"},
      {"filled in turn, in flow, past the box it is in, which is last", "column-fill:auto",
          "<div id=a style='contain:size;height:30px;'></div><div id=p style='height:30px'><div id=x style='contain:size;height:200px;'></div></div>",
          "m 0:0+230 | a 0:0+30 | x 0:30+200"},
      {"filled in turn, a forced break after it", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;h"
          "eight:30px;'></div></div><div id=b style='contain:size;height:30px;break-before:column'></div>",
          "m 0:0+200 | x 0:0+200 | a 0:0+30 | b 1:0+30"},
      {"filled in turn, a forced break before it", "column-fill:auto",
          "<div id=b style='contain:size;height:30px;'></div><div id=p style='position:relative;break-before:column'><div id=x style='position:absolute"
          ";width:20px;top:0;height:200px'></div><div id=a style='contain:size;height:30px;'></div></div>",
          "m 0:0+200 | b 0:0+30 | x 1:0+200 | a 1:0+30"},
      {"filled in turn, a forced break in what holds it", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;width:20px;top:0;height:200px'></div><div id=a style='contain:size;h"
          "eight:30px;'></div><div id=b style='contain:size;height:30px;break-before:column'></div></div>",
          "m 0:0+200 | x 0:0+200 | a 0:0+30 | b 1:0+30"},
      {"filled in turn, late, a forced break in what holds it", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=a style='contain:size;height:30px;'></div><div id=b style='contain:size;height:30px;break-befor"
          "e:column'></div><div id=x style='position:absolute;width:20px;top:0;height:200px'></div></div>",
          "m 0:0+200 | a 0:0+30 | b 1:0+30 | x 0:0+200"},
      {"filled in turn, a forced break in it", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:20px'><div id=d style='contain:size;height:40px;'></div>"
          "<div id=e style='contain:size;height:50px;break-before:column'></div></div><div id=a style='contain:size;height:30px;'></div></div>",
          "m 0:0+50 | x 0:0+50 1:0+50 | d 0:0+40 | e 1:0+50 | a 0:0+30"},
      {"filled in turn, a forced break in it and none beside", "column-fill:auto",
          "<div id=p style='position:relative;'><div id=x style='position:absolute;top:0;width:20px'><div id=d style='contain:size;height:40px;'></div>"
          "<div id=e style='contain:size;height:50px;break-before:column'></div><div id=f style='contain:size;height:20px;break-before:column'></div></"
          "div></div>",
          "m 0:0+50 | x 0:0+50 1:0+50 2:0+20 | d 0:0+40 | e 1:0+50 | f 2:0+20"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(held(k.name, k.style, k.inner, k.want), k.want) << k.name;
  }
}

// A positioned box that begins above the first fragment of its containing block is as far up the flow: in the column before, where there is one, and
// it goes on from there. As Chromium has it; Firefox leaves all of it in the containing block's own column, above that.
TEST(Multicol, WhatIsPositionedAboveItsContainerIsInTheColumnBefore) {
  const struct {
    const char * name, * style, * inner, * want;
  } rows[] = {
      {"30 at -50, p at 20 of column 2", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30"},
      {"30 at -30", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-30px;'></div></div>",
          "p 100,20 100x50 | f 0,90 20x10 100,0 20x20"},
      {"30 at -20", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-20px;'></div></div>",
          "p 100,20 100x50 | f 100,0 20x30"},
      {"100 at -50", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":100px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30 100,0 20x70"},
      {"monolith of 60 at -50", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":60px;position:absolute;width:20px;top:-50px;contain:size'></div></div>",
          "p 100,20 100x50 | f 0,70 20x60"},
      {"300 at -50", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":300px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30 100,0 20x100 200,0 20x100 300,0 20x70"},
      {"p at the top of column 2", "",
          "<div id=z style='height:100px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,0 100x50 | f 0,50 20x30"},
      {"p goes to column 2, 40 left", "",
          "<div id=z style='height:60px;'></div><div id=p style='position:relative;contain:size;height:50px'><div id=f st"
          "yle='height:30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,0 100x50 | f 100,-50 20x30"},
      {"p goes to column 2 by its monolith", "",
          "<div id=z style='height:60px;'></div><div id=p style='height:auto;position:relative;'><div id=f style='height:"
          "30px;position:absolute;width:20px;top:-50px;'></div><div id=a style='contain:size;height:50px;'></div></div>",
          "p 100,0 100x50 | f 0,50 20x30"},
      {"forced break before p", "",
          "<div id=z style='height:60px;'></div><div id=p style='height:50px;position:relative;break-before:column'><div "
          "id=f style='height:30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,0 100x50 | f 0,50 20x30"},
      {"150 above", "",
          "<div id=z style='height:220px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-150px;'></div></div>",
          "p 200,20 100x50 | f 0,70 20x30"},
      {"above the first column", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-250px;'></div></div>",
          "p 100,20 100x50 | f 0,-130 20x30"},
      {"300 from above the first column", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":300px;position:absolute;width:20px;top:-250px;'></div></div>",
          "p 100,20 100x50 | f 0,-130 20x230 100,0 20x70"},
      {"p moved by relative 30, 10", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;top:30px;left:10px'><div "
          "id=f style='height:30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 110,50 100x50 | f 10,100 20x30"},
      {"a relative box round p moved by 30", "",
          "<div id=z style='height:120px;'></div><div id=q style='height:auto;position:relative;top:30px;left:10px'><div "
          "style='padding-left:7px'><div id=p style='height:50px;position:relative;'><div id=f style='height:100px;positi"
          "on:absolute;width:20px;top:-50px;'></div></div></div></div>",
          "p 117,50 93x50 | f 17,100 20x30 117,30 20x70"},
      {"p clips", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;overflow:clip'><div id=f "
          "style='height:100px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30 100,0 20x70"},
      {"p scrolls", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;overflow:hidden'><div id="
          "f style='height:100px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x50 | f 100,-30 20x100"},
      {"in a box in p that clips", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=q style='height"
          ":40px;overflow:hidden'><div id=f style='height:100px;position:absolute;width:20px;top:-50px;'></div></div></di"
          "v>",
          "p 100,20 100x50 | f 0,70 20x30 100,0 20x70"},
      {"bottom 100% and 10", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":60px;position:absolute;width:20px;bottom:60px'></div></div>",
          "p 100,20 100x50 | f 0,50 20x50 100,0 20x10"},
      {"height 100% of p that goes on", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:150px;position:relative;'><div id=f style='heigh"
          "t:100%;position:absolute;width:20px;top:-50px'></div></div>",
          "p 100,20 100x80 200,0 100x70 | f 0,70 20x30 100,0 20x100 200,0 20x20"},
      {"positioned in a positioned one", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=g style='height"
          ":auto;position:absolute;width:20px;top:0px;'><div id=f style='height:100px;position:absolute;width:20px;top:-5"
          "0px;'></div><div id=h style='height:10px;'></div></div></div>",
          "p 100,20 100x50 | g 100,20 20x10 | f 0,70 20x30 100,0 20x70 | h 100,20 20x10"},
      {"the page 025", "",
          "<div id=p style='height:auto;position:relative;'><div id=g style='height:auto;position:absolute;width:20px;top"
          ":200px;'><div id=f style='height:200px;position:absolute;width:20px;top:-200px;'></div></div></div>",
          "g 200,0 20x0 | f 0,0 20x100 100,0 20x100"},
      {"p an inline box", "",
          "<div id=z style='height:120px;'></div><div>X<span id=p style='position:relative'>X<div id=f style='height:30px"
          ";position:absolute;width:20px;top:-50px;'></div></span></div>",
          "p 120,20 20x20 | f 0,70 20x30"},
      {"p in a flex container", "",
          "<div id=z style='height:120px;'></div><div id=q style='height:auto;display:flex'><div id=p style='height:50px;"
          "position:relative;width:50px'><div id=f style='height:100px;position:absolute;width:20px;top:-50px;'></div></d"
          "iv></div>",
          "p 100,20 50x50 | f 0,70 20x30 100,0 20x70"},
      {"p in a cell", "",
          "<div id=z style='height:120px;'></div><table id=q cellspacing=0 cellpadding=0><tr><td><div id=p style='height:"
          "50px;position:relative;width:50px'><div id=f style='height:100px;position:absolute;width:20px;top:-50px;'></di"
          "v></div></table>",
          "p 100,20 50x50 | f 0,70 20x30 100,0 20x70"},
      {"two in p", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-50px;'></div><div id=g style='height:40px;position:absolute;width:20px"
          ";top:-40px;left:30px'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30 | g 30,80 20x20 130,0 20x20"},
      {"a fixed one in a transformed p", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;transform:translate(0)'><"
          "div id=f style='position:fixed;width:20px;height:30px;top:-50px'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30"},
      {"p at 20 of column 2, border and padding", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;border:5px solid;padding:"
          "7px'><div id=f style='height:30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x74 | f 12,75 20x25 112,0 20x5"},
      {"its margin", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:0px;margin-top:-50px'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30"},
      {"balanced", "height:auto;column-fill:balance;columns:2;width:200px",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,35 100x50 | f 0,70 20x15 100,0 20x15"},
      {"static, a negative margin of its own", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;margin-top:-50px'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30"},
      {"a fixed one in it", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='position:absolute;top:-50px;left:10px;"
          "width:20px;height:40px;padding:3px'><div id=g style='position:fixed;width:5px;height:7px'></div></div></div>",
          "p 100,20 100x50 | f 10,70 26x30 110,0 26x16 | g 13,73 5x7"},
      {"a fixed one in it, p with opacity", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;opacity:.5'><div id=f style='position:absolute;top:-50px;left:10px;"
          "width:20px;height:40px;padding:3px'><div id=g style='position:fixed;width:5px;height:7px'></div></div></div>",
          "p 100,20 100x50 | f 10,70 26x30 110,0 26x16 | g 13,73 5x7"},
      {"static, p moved by 30, 10", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;top:30px;left:10px'><div "
          "id=f style='height:30px;position:absolute;width:20px;margin-top:-50px;'></div></div>",
          "p 110,50 100x50 | f 10,100 20x30"},
      {"static, a box between is moved", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=q style='height"
          ":40px;transform:none;position:relative;top:30px;left:10px'><div id=y style='height:40px;'><div id=f style='hei"
          "ght:30px;position:absolute;width:20px;margin-top:-50px;'></div></div></div></div>",
          "p 100,20 100x50 | f 10,100 20x30"},
      {"static, a box in p, p in a moved one", "",
          "<div id=z style='height:120px;'></div><div id=q style='height:auto;position:relative;top:30px;left:10px'><div "
          "id=p style='height:50px;position:relative;'><div id=y style='height:40px;'><div id=f style='height:30px;positi"
          "on:absolute;width:20px;margin-top:-50px;'></div></div></div></div>",
          "p 110,50 100x50 | f 10,100 20x30"},
      {"p in a cell, balanced", "height:auto;column-fill:balance;columns:2;width:200px",
          "<div id=z style='height:120px;'></div><table cellspacing=0 cellpadding=0><tr><td><div id=p style='height:50px;"
          "position:relative;width:50px'><div id=f style='height:30px;position:absolute;width:20px;top:-50px;'></div></di"
          "v></table>",
          "p 100,35 50x50 | f 0,70 20x15 100,0 20x15"},
      {"p in a cell, balanced, 60 before", "height:auto;column-fill:balance;columns:2;width:200px",
          "<div id=z style='height:60px;'></div><table cellspacing=0 cellpadding=0><tr><td><div id=p style='height:50px;p"
          "osition:relative;width:50px'><div id=f style='height:30px;position:absolute;width:20px;top:-50px;'></div></div"
          "></table>",
          "p 100,5 50x50 | f 0,10 20x30"},
      {"p in a cell in the second of two rows", "",
          "<div id=z style='height:120px;'></div><table cellspacing=0 cellpadding=0><tr><td><div style='height:10px'></di"
          "v><tr><td><div id=p style='height:50px;position:relative;width:50px'><div id=f style='height:100px;position:ab"
          "solute;width:20px;top:-50px;'></div></div></table>",
          "p 100,30 50x50 | f 0,80 20x20 100,0 20x80"},
      {"right to left", "direction:rtl",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;'><div id=f style='height"
          ":30px;position:absolute;width:20px;top:-50px;'></div></div>",
          "p 100,20 100x50 | f 0,70 20x30"},
      {"p after a negative margin", "",
          "<div id=z style='height:120px;'></div><div id=p style='height:50px;position:relative;margin-top:-30px'><div id"
          "=f style='height:30px;position:absolute;width:20px;top:-20px;'></div></div>",
          "p 100,-10 100x50 | f 0,70 20x30"},
  };
  for (const auto & k : rows) {
    const Page p(cols(std::string("columns:6;column-fill:auto;column-gap:0;width:600px;height:100px;orphans:1;widows:1;") + k.style, k.inner),
        kBase + "div{min-width:0}");
    const RecycledContext cx(p);
    const Laid l(cx, viewport());
    ASSERT_EQ(l.result, GLAY_OK) << k.name << " " << l.field;
    std::string got;
    std::istringstream like(k.want);
    for (std::string word; like >> word;) {
      if (std::isalpha(static_cast<unsigned char>(word[0]))) {
        got += (got.empty() ? "" : " | ") + word + " " + of(p, l.r, word);
      }
    }
    EXPECT_EQ(got, k.want) << k.name;
    EXPECT_EQ(glay_layout_result_outputs(l.r)->refusal_count, 0U) << k.name;
  }
}

// `orphans` over a block in an inline box: "block-level box ... inside an inline box" (CSS 2, 9.2.1.1) leaves its lines in two block containers.
// Letters are what each column has: `l` is a line, `B` a block of a line's height, `E` an empty one, `T` one of two lines.
TEST(Multicol, OrphansCountsTheLinesBeforeABlockInAnInlineBox) {
  const struct {
    const char * seq;
    int room, orphans, widows;
    const char * want;
    bool beside; // the block is no inline box's
  } rows[] = {
      // Both pinned browsers.
      {"lBlll", 3, 2, 2, "abc|de", false},
      {"lBllll", 3, 3, 2, "abc|def", false},
      {"lBllll", 4, 3, 2, "abcd|ef", false},
      {"lBllll", 4, 4, 1, "abcd|ef", false},
      {"llBlll", 2, 4, 1, "ab|cd|ef", false}, // over a break
      {"llBlll", 4, 4, 1, "abcd|ef", false},
      {"zlBlll", 4, 3, 1, "yabc|de", false}, // the block is one of three
      {"zBlll", 3, 2, 1, "yab|cd", false},
      {"zTll", 4, 2, 1, "yab|c", false}, // and a taller one is no more
      {"lBlBll", 5, 5, 1, "abcde|f", false},
      // Fewer are the two block containers' of the text: the second begins in the next column. (Chromium moves the first too, Firefox has no `orphans` here.)
      {"zlBlll", 4, 4, 1, "yab|cde", false},
      {"zTlll", 4, 3, 1, "ya|bcd", false},
      {"zlElll", 3, 3, 1, "yab|cde", false},   // an empty block is no line
      {"zlBBlll", 5, 4, 1, "yabc|def", false}, // and two of them are one
      // `widows` is of each block container (Chromium has "ab|cde" and Firefox this).
      {"lllBl", 3, 1, 2, "abc|de", false},
      // Where no inline box is divided, as Chromium.
      {"lBlll", 3, 2, 2, "ab|cde", true},
      {"lBllll", 4, 3, 1, "ab|cdef", true},
      // Its own lines in the columns before are none of those: the third has one line too few for both, and `widows` is dropped.
      {"lllllllB", 2, 2, 2, "ab|cd|ef|gh", false},
  };
  for (const auto & k : rows) {
    std::string inner, before, ids, got;
    char was = 0, next = 'a';
    for (const char * s = k.seq; *s; was = *s++) {
      const std::string id(1, *s == 'z' ? 'y' : next++);
      ids += id;
      if (*s == 'z') {
        before = "<div id=y style='contain:size;height:20px'></div>";
      }
      else if (*s == 'l') {
        inner += (was == 'l' ? "<br><b id=" : "<b id=") + id + ">X</b>";
      }
      else {
        inner += "<div id=" + id + " style='" + (*s == 'B' ? "height:20px" : *s == 'T' ? "contain:size;height:40px" : "") + "'></div>";
      }
    }
    const Page p(cols("column-fill:auto;columns:6;width:600px;height:" + std::to_string(k.room * 20) + "px;orphans:" + std::to_string(k.orphans) +
                          ";widows:" + std::to_string(k.widows), before + "<div>" + (k.beside ? inner : "<span>" + inner + "</span>") + "</div>"), kBase);
    const RecycledContext cx(p);
    const Laid l(cx, viewport());
    ASSERT_EQ(l.result, GLAY_OK) << l.field;
    for (int column = 0; column < 6; column++) {
      std::string has;
      for (const char id : ids) {
        const std::string at = " " + of(p, l.r, std::string(1, id));
        has += at.find(" " + std::to_string(column * 100) + ",") != std::string::npos ? std::string(1, id) : "";
      }
      got += (has.empty() || !column ? "" : "|") + has;
    }
    EXPECT_EQ(got, k.want) << k.seq << " in " << k.room << " " << k.orphans << " " << k.widows << (k.beside ? " beside" : "");
  }
  // They are none of a float's in the second part, which would leave two lines of four here.
  const std::string text = "<span>X<div style='height:20px'></div>X<div id=f style='float:left;width:20px'>X<br>X<br>X<br>X</div></span>";
  EXPECT_EQ(places(cols("columns:6;width:600px;height:80px;orphans:3", "<div>" + text + "</div>"), "f"), "100,0 20x80");
}

// A positioned box is over the edges that `box-decoration-break: clone` repeats, those of its containing block and of the boxes round it, and its containing
// block is the fragments' border boxes end to end, less the first start edge and the last end edge. As Chromium; Firefox keeps clear of those round it.
TEST(Multicol, APositionedBoxIsOverRepeatedEdges) {
  const struct {
    const char * name, * body, * want;
  } rows[] = {
      {"clone, 180 from the padding edge",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:0;height:180px'></div></div></div>",
          "f 10,20 20x80 110,0 20x100"},
      {"clone, 30 at 50",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:50px;height:30px'></div></div></div>",
          "f 10,70 20x30"},
      {"clone, 30 at 70",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:70px;height:30px'></div></div></div>",
          "f 10,90 20x10 110,0 20x20"},
      {"clone, 30 at 85",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:85px;height:30px'></div></div></div>",
          "f 110,5 20x30"},
      {"clone, bottom 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;bottom:0;height:30px'></div></div></div>",
          "f 110,50 20x30"},
      {"clone, 100%",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:0;height:100%'></div></div></div>",
          "f 10,20 20x80 110,0 20x80"},
      {"clone, a child of 80",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;height:auto'><div id=f style='position:absolute;width:20px;top:0;height:30px'></div><div id=k style='height:80px'></div></div></div>",
          "f 10,20 20x30"},
      {"clone, static, after 50",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;height:80px'><div style='height:50px'></div><div id=f style='position:absolute;width:20px;height:30px'></div></div></div>",
          "f 110,40 20x30"},
      {"clone, f clones too",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:0;height:180px;border:solid;border-width:10px 0;box-decoration-break:clone'></div></div></div>",
          "f 10,20 20x80 110,0 20x100 210,0 20x60"},
      {"clone, f with a child of 80 and 80",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px;height:80px;'><div id=f style='position:absolute;width:20px;top:0'><div id=x style='height:80px'></div><div id=y style='height:80px'></div></div></div></div>",
          "f 10,20 20x80 110,0 20x80"},
      {"round it, top 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:30px'></div></div></div></div>",
          "f 0,30 20x30"},
      {"round it, top 0, 60",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:60px'></div></div></div></div>",
          "f 0,30 20x60"},
      {"round it, top 0, 200",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:200px'></div></div></div></div>",
          "f 0,30 20x70 100,0 20x100 200,0 20x30"},
      {"round it, top 35, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:35px;height:20px'></div></div></div></div>",
          "f 0,65 20x20"},
      {"round it, top 60, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:60px;height:20px'></div></div></div></div>",
          "f 0,90 20x10 100,0 20x10"},
      {"round it, top 75, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:75px;height:20px'></div></div></div></div>",
          "f 100,5 20x20"},
      {"round it, top 100, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:100px;height:20px'></div></div></div></div>",
          "f 100,30 20x20"},
      {"round it, bottom 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;bottom:0;height:30px'></div></div></div></div>",
          "f 100,20 20x30"},
      {"round it, 100%",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:100%'></div></div></div></div>",
          "f 0,30 20x70 100,0 20x50"},
      {"round it, top -10, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:-10px;height:20px'></div></div></div></div>",
          "f 0,20 20x20"},
      {"round it, static after 60",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div style='height:60px'></div><div id=f style='position:absolute;width:20px;height:30px'></div></div></div></div>",
          "f 100,50 20x30"},
      {"round it, static after 30, 100",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div style='height:30px'></div><div id=f style='position:absolute;width:20px;height:100px'></div></div></div></div>",
          "f 0,60 20x40 100,0 20x60"},
      {"both, top 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:0;height:30px'></div></div></div></div>",
          "f 0,25 20x30"},
      {"both, top 0, 60",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:0;height:60px'></div></div></div></div>",
          "f 0,25 20x60"},
      {"both, top 0, 200",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:0;height:200px'></div></div></div></div>",
          "f 0,25 20x75 100,0 20x100 200,0 20x25"},
      {"both, top 35, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:35px;height:20px'></div></div></div></div>",
          "f 0,60 20x20"},
      {"both, top 60, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:60px;height:20px'></div></div></div></div>",
          "f 0,85 20x15 100,0 20x5"},
      {"both, top 75, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:75px;height:20px'></div></div></div></div>",
          "f 100,0 20x20"},
      {"both, top 100, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:100px;height:20px'></div></div></div></div>",
          "f 100,25 20x20"},
      {"both, bottom 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;bottom:0;height:30px'></div></div></div></div>",
          "f 100,25 20x30"},
      {"both, 100%",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:0;height:100%'></div></div></div></div>",
          "f 0,25 20x75 100,0 20x55"},
      {"both, top -10, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='box-decoration-break:clone;border:solid;border-width:10px 0'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:15px 0;height:100px'><div id=f style='position:absolute;width:20px;top:-10px;height:20px'></div></div></div></div>",
          "f 0,15 20x20"},
      {"its own, top 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:30px'></div></div></div>",
          "f 0,20 20x30"},
      {"its own, top 0, 60",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:60px'></div></div></div>",
          "f 0,20 20x60"},
      {"its own, top 0, 200",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:200px'></div></div></div>",
          "f 0,20 20x80 100,0 20x100 200,0 20x20"},
      {"its own, top 35, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:35px;height:20px'></div></div></div>",
          "f 0,55 20x20"},
      {"its own, top 60, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:60px;height:20px'></div></div></div>",
          "f 0,80 20x20"},
      {"its own, top 75, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:75px;height:20px'></div></div></div>",
          "f 0,95 20x5 100,0 20x15"},
      {"its own, top 100, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:100px;height:20px'></div></div></div>",
          "f 100,20 20x20"},
      {"its own, bottom 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;bottom:0;height:30px'></div></div></div>",
          "f 100,50 20x30"},
      {"its own, 100%",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:100%'></div></div></div>",
          "f 0,20 20x80 100,0 20x80"},
      {"its own, top -10, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:-10px;height:20px'></div></div></div>",
          "f 0,10 20x20"},
      {"its own, 40 before, top 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='height:20px'></div><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:30px'></div></div></div>",
          "f 0,40 20x30"},
      {"its own, 40 before, top 0, 60",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='height:20px'></div><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:60px'></div></div></div>",
          "f 0,40 20x60"},
      {"its own, 40 before, top 0, 200",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='height:20px'></div><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:200px'></div></div></div>",
          "f 0,40 20x60 100,0 20x100 200,0 20x40"},
      {"its own, 40 before, top 100, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='height:20px'></div><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:100px;height:20px'></div></div></div>",
          "f 100,40 20x20"},
      {"its own, 40 before, bottom 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='height:20px'></div><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;bottom:0;height:30px'></div></div></div>",
          "f 200,30 20x30"},
      {"its own, 40 before, 100%",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div style='height:20px'></div><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:100%'></div></div></div>",
          "f 0,40 20x60 100,0 20x100 200,0 20x60"},
      {"its own, three, top 0, 260",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:260px'></div></div></div>",
          "f 0,20 20x80 100,0 20x100 200,0 20x80"},
      {"its own, three, 100%",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:100%'></div></div></div>",
          "f 0,20 20x80 100,0 20x100 200,0 20x80"},
      {"its own, three, bottom 0, 30",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:120px'><div id=f style='position:absolute;width:20px;bottom:0;height:30px'></div></div></div>",
          "f 200,50 20x30"},
      {"its own, three, top 170, 20",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:120px'><div id=f style='position:absolute;width:20px;top:170px;height:20px'></div></div></div>",
          "f 100,90 20x10 200,0 20x10"},
      {"its own, lines, static",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:auto'>X<br>X<br>X<div id=f style='position:absolute;width:20px;height:30px'></div><br>X</div></div>",
          "f 100,50 20x30"},
      {"its own, a child in f",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:50px'><div id=x style='height:20px'></div><div id=y style='height:20px'></div></div></div></div>",
          "f 0,70 20x30 100,0 20x10"},
      {"round it, the third column",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:180px;height:20px'></div></div></div></div>",
          "f 200,10 20x20"},
      {"round it, the end of the second",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:160px;height:20px'></div></div></div></div>",
          "f 100,90 20x10 200,0 20x10"},
      {"its own, a box in the box, top:120px;height:20px",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:180px'><div id=g style='position:absolute;left:0;width:9px;top:120px;height:20px'></div></div></div></div>",
          "f 0,20 20x80 100,0 20x100; g 100,40 9x20"},
      {"its own, a box in the box, top:60px;height:40px",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:180px'><div id=g style='position:absolute;left:0;width:9px;top:60px;height:40px'></div></div></div></div>",
          "f 0,20 20x80 100,0 20x100; g 0,80 9x20 100,0 9x20"},
      {"its own, a box in the box, bottom:0;height:120px",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=p style='position:relative;box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;height:80px'><div id=f style='position:absolute;width:20px;top:0;height:180px'><div id=g style='position:absolute;left:0;width:9px;bottom:0;height:120px'></div></div></div></div>",
          "f 0,20 20x80 100,0 20x100; g 0,80 9x20 100,0 9x100"},
      {"round it, a box in the box, top:120px;height:20px",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:180px'><div id=g style='position:absolute;left:0;width:9px;top:120px;height:20px'></div></div></div></div></div>",
          "f 0,30 20x70 100,0 20x100 200,0 20x10; g 100,50 9x20"},
      {"round it, a box in the box, top:60px;height:40px",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:180px'><div id=g style='position:absolute;left:0;width:9px;top:60px;height:40px'></div></div></div></div></div>",
          "f 0,30 20x70 100,0 20x100 200,0 20x10; g 0,90 9x10 100,0 9x30"},
      {"round it, a box in the box, bottom:0;height:120px",
          "<div class=m style='column-fill:auto;columns:6;width:600px;height:100px;'><div id=o style='box-decoration-break:clone;border:solid;border-width:20px 0;padding:10px 0;'><div id=p style='position:relative;height:120px'><div id=f style='position:absolute;width:20px;top:0;height:180px'><div id=g style='position:absolute;left:0;width:9px;bottom:0;height:120px'></div></div></div></div></div>",
          "f 0,30 20x70 100,0 20x100 200,0 20x10; g 0,90 9x10 100,0 9x100 200,0 9x10"},
  };
  for (const auto & k : rows) {
    std::string got;
    for (const char id : std::string("fg")) {
      const std::string at = places(std::string("<div style='display:flow-root;position:relative;width:300px'>") + k.body + "</div>", std::string(1, id));
      got += at.empty() ? "" : (got.empty() ? "" : "; ") + std::string(1, id) + " " + at;
    }
    EXPECT_EQ(got, k.want) << k.name;
  }
}

// A break that is avoided, in columns that are in columns: what is before it goes on in the next outer column, where there is room for both, and the lines
// of a flex container do as blocks do, but not the rows of a grid. Not where something that no break divides crosses the end in the second line. As Chromium; Firefox takes the break.
TEST(Multicol, AnAvoidedBreakInNestedColumns) {
  const struct {
    const char * name, * body, * want;
  } rows[] = {
      {"block: the page",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:150px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 60,0 30x50; c 60,50 30x50 90,0 30x100"},
      {"block: nothing avoided",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:150px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 30,50 30x50; c 60,0 30x100 90,0 30x50"},
      {"block: a small box after",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:20px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 60,0 30x50; c 60,50 30x20"},
      {"block: three before, three columns",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:3;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:50px;width:100%;break-after:avoid;'></div><div id=d style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,50 20x50; b 20,50 20x50; c 60,0 20x50; d 60,50 20x50"},
      {"block: avoided at the first column",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:50px;width:100%;break-after:avoid;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:50px;width:100%;'></div></div></div></div>",
          "a 60,0 30x50; b 60,50 30x50; c 90,0 30x50"},
      {"block: no more room in the next",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:0px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:50px;width:100%;'></div><div id=b style='height:100px;width:100%;break-after:avoid;'></div><div id=c style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,0 30x50; b 0,50 30x50 30,0 30x50; c 30,50 30x50"},
      {"block: one inner column",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:1;column-fill:auto;column-gap:0'><div id=g><div id=a style='height:20px;width:100%;'></div><div id=b style='height:30px;width:100%;break-after:avoid;'></div><div id=c style='height:40px;width:100%;'></div></div></div></div>",
          "a 0,50 60x20; b 60,0 60x30; c 60,30 60x40"},
      {"block: one column alone",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=g><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:150px;width:100%;'></div></div></div>",
          "a 0,0 60x50; b 60,0 60x50; c 120,0 60x50 180,0 60x50 240,0 60x50"},
      {"block: one column alone, less above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:70px'><div style='height:20px'></div><div id=g><div id=a style='height:20px;width:100%;'></div><div id=b style='height:40px;width:100%;break-after:avoid;'></div><div id=c style='height:40px;width:100%;'></div></div></div>",
          "a 0,20 60x20; b 0,40 60x30 60,0 60x10; c 60,10 60x40"},
      {"row, lines: the page",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:150px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 60,0 30x50; c 60,50 30x50 90,0 30x100"},
      {"row, lines: nothing avoided",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:150px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 30,50 30x50; c 60,0 30x100 90,0 30x50"},
      {"row, lines: a small box after",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:20px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 60,0 30x50; c 60,50 30x20"},
      {"row, lines: three before, three columns",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:3;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:50px;width:100%;break-after:avoid;'></div><div id=d style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,50 20x50; b 20,50 20x50; c 60,0 20x50; d 60,50 20x50"},
      {"row, lines: avoided at the first column",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;break-after:avoid;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:50px;width:100%;'></div></div></div></div>",
          "a 60,0 30x50; b 60,50 30x50; c 90,0 30x50"},
      {"row, lines: no more room in the next",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:0px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:100px;width:100%;break-after:avoid;'></div><div id=c style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,0 30x50; b 0,50 30x50 30,0 30x50; c 30,50 30x50"},
      {"row, lines: one inner column",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:1;column-fill:auto;column-gap:0'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;'></div><div id=b style='height:30px;width:100%;break-after:avoid;'></div><div id=c style='height:40px;width:100%;'></div></div></div></div>",
          "a 0,50 60x20; b 60,0 60x30; c 60,30 60x40"},
      {"row, lines: one column alone",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:150px;width:100%;'></div></div></div>",
          "a 0,0 60x50; b 60,0 60x50; c 120,0 60x50 180,0 60x50 240,0 60x50"},
      {"row, lines: one column alone, less above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:70px'><div style='height:20px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;'></div><div id=b style='height:40px;width:100%;break-after:avoid;'></div><div id=c style='height:40px;width:100%;'></div></div></div>",
          "a 0,20 60x20; b 0,40 60x30 60,0 60x10; c 60,10 60x40"},
      {"grid: the page",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:150px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 30,50 30x50; c 60,0 30x100 90,0 30x50"},
      {"grid: nothing avoided",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:150px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 30,50 30x50; c 60,0 30x100 90,0 30x50"},
      {"grid: a small box after",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:20px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 30,50 30x50; c 60,0 30x20"},
      {"grid: three before, three columns",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:3;column-fill:auto;column-gap:0'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:50px;width:100%;break-after:avoid;'></div><div id=d style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,50 20x50; b 20,50 20x50; c 40,50 20x50; d 60,0 20x50"},
      {"grid: avoided at the first column",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;break-after:avoid;'></div><div id=b style='height:50px;width:100%;'></div><div id=c style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,50 30x50; b 30,50 30x50; c 60,0 30x50"},
      {"grid: no more room in the next",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:0px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:100px;width:100%;break-after:avoid;'></div><div id=c style='height:50px;width:100%;'></div></div></div></div>",
          "a 0,0 30x50; b 0,50 30x50 30,0 30x50; c 30,50 30x50"},
      {"grid: one column alone",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=g style='display:grid'><div id=a style='height:50px;width:100%;'></div><div id=b style='height:50px;width:100%;break-after:avoid;'></div><div id=c style='height:150px;width:100%;'></div></div></div>",
          "a 0,0 60x50; b 60,0 60x50; c 120,0 60x50 180,0 60x50 240,0 60x50"},
      {"grid: one column alone, less above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:70px'><div style='height:20px'></div><div id=g style='display:grid'><div id=a style='height:20px;width:100%;'></div><div id=b style='height:40px;width:100%;break-after:avoid;'></div><div id=c style='height:40px;width:100%;'></div></div></div>",
          "a 0,20 60x20; b 0,40 60x30 60,0 60x10; c 60,10 60x40"},
      {"row, lines, itself: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;break-inside:avoid;'></div></div></div>",
          "a 60,0 60x20; b 60,20 60x25"},
      {"row, lines, itself: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;break-inside:avoid;'></div></div></div>",
          "a 60,0 60x40; b 60,40 60x10 120,0 60x15"},
      {"row, lines, itself: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;break-inside:avoid;'></div></div></div></div>",
          "a 30,50 30x20; b 30,70 30x25"},
      {"row, lines, itself: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;break-inside:avoid;'></div></div></div></div>",
          "a 60,0 30x40; b 60,40 30x25"},
      {"row, lines, contained: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;contain:size;'></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, lines, contained: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;contain:size;'></div></div></div>",
          "a 60,0 60x40; b 120,0 60x25"},
      {"row, lines, contained: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;contain:size;'></div></div></div></div>",
          "a 0,60 30x20; b 30,50 30x25"},
      {"row, lines, contained: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;contain:size;'></div></div></div></div>",
          "a 30,50 30x40; b 60,0 30x25"},
      {"row, lines, a child: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, lines, a child: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 60,0 60x40; b 120,0 60x25"},
      {"row, lines, a child: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;contain:size'></div></div></div></div></div>",
          "a 0,60 30x20; b 30,50 30x25"},
      {"row, lines, a child: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;contain:size'></div></div></div></div></div>",
          "a 30,50 30x40; b 60,0 30x25"},
      {"row, lines, a child in a height: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, lines, a child in a height: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 60,0 60x40; b 120,0 60x25"},
      {"row, lines, a child in a height: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'><div style='height:25px;contain:size'></div></div></div></div></div>",
          "a 0,60 30x20; b 30,50 30x25"},
      {"row, lines, a child in a height: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'><div style='height:25px;contain:size'></div></div></div></div></div>",
          "a 30,50 30x40; b 60,0 30x25"},
      {"row, lines, a child, avoided: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;break-inside:avoid'></div></div></div></div>",
          "a 60,0 60x20; b 60,20 60x25"},
      {"row, lines, a child, avoided: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;break-inside:avoid'></div></div></div></div>",
          "a 60,0 60x40; b 60,40 60x10 120,0 60x15"},
      {"row, lines, a child, avoided: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;break-inside:avoid'></div></div></div></div></div>",
          "a 30,50 30x20; b 30,70 30x25"},
      {"row, lines, a child, avoided: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;break-inside:avoid'></div></div></div></div></div>",
          "a 60,0 30x40; b 60,40 30x25"},
      {"row, lines, divided: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'></div></div></div>",
          "a 0,10 60x20; b 0,30 60x20 60,0 60x5"},
      {"row, lines, divided: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'></div></div></div>",
          "a 60,0 60x40; b 60,40 60x10 120,0 60x15"},
      {"row, lines, divided: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'></div></div></div></div>",
          "a 0,60 30x20; b 0,80 30x20 30,50 30x5"},
      {"row, lines, divided: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;height:25px;'></div></div></div></div>",
          "a 30,50 30x40; b 30,90 30x10 60,0 30x15"},
      {"row, lines, padding above: alone, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;padding-top:3px;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 0,10 60x20; b 60,0 60x28"},
      {"row, lines, padding above: alone, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;padding-top:3px;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 60,0 60x40; b 120,0 60x28"},
      {"row, lines, padding above: nested, over",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;padding-top:3px;'><div style='height:25px;contain:size'></div></div></div></div></div>",
          "a 0,60 30x20; b 30,50 30x28"},
      {"row, lines, padding above: nested, at",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='height:50px'></div><div style='columns:2;column-fill:auto;column-gap:0'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:40px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;padding-top:3px;'><div style='height:25px;contain:size'></div></div></div></div></div>",
          "a 30,50 30x40; b 60,0 30x28"},
      {"row, a child: three lines, alone",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='height:20px;width:100%;break-after:avoid;'></div><div id=b style='width:100%;'><div style='height:25px;contain:size'></div></div><div id=c style='width:100%;height:20px'></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25; c 60,25 60x20"},
      {"row, two items, itself and a child",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:50%;height:25px;break-inside:avoid;'></div><div id=c style='width:50%;'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 0,10 60x20; b 60,0 30x25; c 90,0 30x25"},
      {"row, two items, a child and itself",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:50%;'><div style='height:25px;contain:size'></div></div><div id=c style='width:50%;height:25px;break-inside:avoid;'></div></div></div>",
          "a 0,10 60x20; b 60,0 30x25; c 90,0 30x25"},
      {"row, two items, itself and divided",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:50%;height:25px;break-inside:avoid;'></div><div id=c style='width:50%;height:25px;'></div></div></div>",
          "a 60,0 60x20; b 60,20 30x25; c 90,20 30x25"},
      {"row, two items, a child and divided",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:50%;'><div style='height:25px;contain:size'></div></div><div id=c style='width:50%;height:25px;'></div></div></div>",
          "a 0,10 60x20; b 60,0 30x25; c 90,0 30x25"},
      {"row, a line of text",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;line-height:25px'>X</div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, two lines, orphans 2",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;orphans:2;line-height:15px'>X<br>X</div></div></div>",
          "a 60,0 60x20; b 60,20 60x30"},
      {"row, an image",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;'><img src='/img/60x30.png' style='display:block;height:25px;width:20px'></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, a scroller",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;'><div style='height:25px;overflow:hidden'></div></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, avoided round a contained one",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;break-inside:avoid'><div style='height:25px;contain:size'></div></div></div></div>",
          "a 0,10 60x20; b 60,0 60x25"},
      {"row, 20 and a contained one of 25",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;'><div style='height:15px'></div><div style='height:25px;contain:size'></div></div></div></div>",
          "a 0,10 60x20; b 0,30 60x20 60,0 60x25"},
      {"row, a small contained one, then avoided",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:50px'><div id=z style='height:10px'></div><div id=g style='display:flex;flex-wrap:wrap'><div id=a style='width:100%;height:20px;break-after:avoid'></div><div id=b style='width:100%;'><div style='height:5px;contain:size'></div><div style='height:20px;break-inside:avoid;break-before:avoid'></div></div></div></div>",
          "a 60,0 60x20; b 60,20 60x25"},
  };
  for (const auto & k : rows) {
    std::string got;
    for (const char id : std::string("abcd")) {
      const std::string at = places(std::string("<div style='display:flow-root;position:relative;width:300px'>") + k.body + "</div>", std::string(1, id));
      got += at.empty() ? "" : (got.empty() ? "" : "; ") + std::string(1, id) + " " + at;
    }
    EXPECT_EQ(got, k.want) << k.name;
  }
}

// A positioned box that begins before the positioned box that contains it, in columns that are in columns: also where that box begins in the first
// column of a later row of them. As Chromium; Firefox does not divide it.
TEST(Multicol, APositionedBoxBeforeItsContainerInNestedColumns) {
  const struct {
    const char * name, * body, * want;
  } rows[] = {
      {"nested: the page",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:400px'><div id=b style='position:absolute;width:20px;top:-400px;height:400px'></div></div></div></div></div>",
          "a 120,0 20x0; b 0,0 20x100 30,0 20x100 60,0 20x100 90,0 20x100"},
      {"nested: 200 above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:400px'><div id=b style='position:absolute;width:20px;top:-200px;height:200px'></div></div></div></div></div>",
          "a 120,0 20x0; b 60,0 20x100 90,0 20x100"},
      {"nested: 50 above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:400px'><div id=b style='position:absolute;width:20px;top:-50px;height:50px'></div></div></div></div></div>",
          "a 120,0 20x0; b 90,50 20x50"},
      {"nested: 30 above, a box with a height",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:210px;height:20px'><div id=b style='position:absolute;width:20px;top:-30px;height:50px'></div></div></div></div></div>",
          "a 60,10 20x20; b 30,80 20x20 60,0 20x30"},
      {"nested: 150 above, the same",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:210px;height:20px'><div id=b style='position:absolute;width:20px;top:-150px;height:50px'></div></div></div></div></div>",
          "a 60,10 20x20; b 0,60 20x40 30,0 20x10"},
      {"nested: 150 above, in flow",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div style='height:210px'></div><div id=r style='position:relative;height:20px'><div id=b style='position:absolute;width:20px;top:-150px;height:50px'></div></div></div></div>",
          "b 0,60 20x40 30,0 20x10"},
      {"nested: bottom",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:210px;height:20px'><div id=b style='position:absolute;width:20px;bottom:150px;height:50px'></div></div></div></div></div>",
          "a 60,10 20x20; b 0,30 20x50"},
      {"nested: three deep",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:2;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:310px;height:20px'><div id=b style='position:absolute;width:20px;top:-100px;height:20px'><div id=c style='position:absolute;width:20px;top:-100px;height:20px'></div></div></div></div></div></div>",
          "a 90,10 20x20; b 60,10 20x20; c 30,10 20x20"},
      {"nested, three: the page",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:3;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:400px'><div id=b style='position:absolute;width:20px;top:-400px;height:400px'></div></div></div></div></div>",
          "a 80,0 20x0; b 0,0 20x100 20,0 20x100 40,0 20x100 60,0 20x100"},
      {"nested, three: 200 above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:3;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:400px'><div id=b style='position:absolute;width:20px;top:-200px;height:200px'></div></div></div></div></div>",
          "a 80,0 20x0; b 40,0 20x100 60,0 20x100"},
      {"nested, three: 50 above",
          "<div class=m style='columns:4;column-fill:auto;column-gap:0;width:240px;height:100px'><div style='columns:3;column-fill:auto;column-gap:0;'><div id=r style='position:relative;'><div id=a style='position:absolute;width:20px;top:400px'><div id=b style='position:absolute;width:20px;top:-50px;height:50px'></div></div></div></div></div>",
          "a 80,0 20x0; b 60,50 20x50"},
  };
  for (const auto & k : rows) {
    std::string got;
    for (const char id : std::string("abc")) {
      const std::string at = places(std::string("<div style='display:flow-root;position:relative;width:300px'>") + k.body + "</div>", std::string(1, id));
      got += at.empty() ? "" : (got.empty() ? "" : "; ") + std::string(1, id) + " " + at;
    }
    EXPECT_EQ(got, k.want) << k.name;
  }
}

// A box that a flex or grid container aligns, contained by a box round the columns that the container goes on in: it is in the column that has the edge
// or the point it is aligned by, and hangs from that. As in Chromium, but where that is in the second column and no more than a column's height into the
// container: there a box that a grid aligns, or that a flex container centers, stays in the first, below its end. Firefox aligns it in the first alone.
TEST(Multicol, AnAlignedPositionIsInTheColumnThatHasIt) {
  const struct {
    const char * name, * body, * want;
  } rows[] = {
      {"column flex, center",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:flex;flex-direction:column;ju"
          "stify-content:center;'><div id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 100,75 20x50"},
      {"column flex, end",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:flex;flex-direction:column;ju"
          "stify-content:flex-end;'><div id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 300,50 20x50"},
      {"row flex, center",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:flex;align-items:center;'><di"
          "v id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 100,75 20x50"},
      {"row flex, end",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:flex;align-items:end;'><div i"
          "d=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 300,50 20x50"},
      {"column flex, end, padding under it",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:flex;flex-direction:column;ju"
          "stify-content:flex-end;box-sizing:border-box;padding-bottom:60px;border-bottom:20px solid'><div id=f style='po"
          "sition:absolute;width:20px;height:50px;'></div></div></div>",
          "f 300,-30 20x50"},
      {"column flex, center, padding under it",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:flex;flex-direction:column;ju"
          "stify-content:center;box-sizing:border-box;padding-bottom:60px;border-bottom:20px solid'><div id=f style='posi"
          "tion:absolute;width:20px;height:50px;'></div></div></div>",
          "f 100,35 20x50"},
      {"grid, end, padding under it",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:end;box-sizi"
          "ng:border-box;padding-bottom:60px;border-bottom:20px solid'><div id=f style='position:absolute;width:20px;heig"
          "ht:50px;'></div></div></div>",
          "f 300,-30 20x50"},
      {"grid, center",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:center;'><di"
          "v id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 100,75 20x50"},
      {"grid, end",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:end;'><div i"
          "d=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 300,50 20x50"},
      {"grid, start",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:start;'><div"
          " id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 0,0 20x50"},
      {"grid, end, 150 high",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:end;'><div i"
          "d=f style='position:absolute;width:20px;height:150px;'></div></div></div>",
          "f 300,-50 20x150"},
      {"grid, center, 100 high",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:center;'><di"
          "v id=f style='position:absolute;width:20px;height:100px;'></div></div></div>",
          "f 100,50 20x100"},
      {"grid 380, center: over a break",
          "<div class=m style='position:relative'><div id=g style='height:380px;display:grid;align-items:center;'><di"
          "v id=f style='position:absolute;width:20px;height:100px;'></div></div></div>",
          "f 100,40 20x100"},
      {"after 30",
          "<div class=m style='position:relative'><div style='height:30px'></div><div id=g style='height:400px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:50p"
          "x;'></div></div></div>",
          "f 200,5 20x50"},
      {"padding and border",
          "<div class=m style='position:relative'><div id=g style='height:300px;display:flex;flex-direction:column;ju"
          "stify-content:center;padding:20px 0 0 7px;border:solid 5px'><div id=f style='position:absolute;width:20px;heig"
          "ht:50px;'></div></div></div>",
          "f 112,50 20x50"},
      {"padding, near the start",
          "<div class=m style='position:relative'><div id=g style='height:60px;display:flex;flex-direction:column;jus"
          "tify-content:center;padding-top:80px'><div id=f style='position:absolute;width:20px;height:50px;'></div></div>"
          "</div>",
          "f 100,-15 20x50"},
      {"higher than the container",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:40px;display"
          ":flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:120p"
          "x;'></div></div></div>",
          "f 100,-50 20x120"},
      {"its margins",
          "<div class=m style='position:relative'><div id=g style='height:400px;display:grid;align-items:end;'><div i"
          "d=f style='position:absolute;width:20px;height:50px;margin:10px 0 30px'></div></div></div>",
          "f 300,20 20x50"},
      {"in a box in the columns",
          "<div class=m style='position:relative'><div style='padding:10px'><div id=g style='height:400px;display:gri"
          "d;align-items:end;'><div id=f style='position:absolute;width:20px;height:50px;'></div></div></div></div>",
          "f 410,-40 20x50"},
      {"goes on past the columns",
          "<div class=m style='position:relative'><div id=g style='height:800px;display:grid;align-items:end;'><div i"
          "d=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 700,50 20x50"},
      {"right to left",
          "<div class=m style='position:relative;direction:rtl'><div id=g style='height:400px;display:flex;flex-direc"
          "tion:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:50px;'></div></div><"
          "/div>",
          "f 100,75 20x50"},
      {"grid of its rows, end",
          "<div class=m style='position:relative'><div id=g style='display:grid;align-items:end;grid-template-rows:80"
          "px 80px 80px'><div id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 200,-10 20x50"},
      {"column flex of its items, end",
          "<div class=m style='position:relative'><div id=g style='display:flex;flex-direction:column;justify-content"
          ":flex-end;'><div id=f style='position:absolute;width:20px;height:50px;'></div><div style='height:80px'></div><"
          "div style='height:80px'></div><div style='height:80px'></div></div></div>",
          "f 200,-10 20x50"},
      {"grid of its rows, end, padding under it",
          "<div class=m style='position:relative'><div id=g style='grid-template-rows:80px 80px 80px;display:grid;align-items:end;box-sizing:border-box;"
          "padding-bottom:30px;border-bottom:10px solid'><div id=f style='position:absolute;width:20px;height:50px;'></div></div></div>",
          "f 200,-10 20x50"},
      {"z 90, h 40, center",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:40px;display"
          ":flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10px"
          ";'></div></div></div>",
          "f 100,5 20x10"},
      {"z 60, h 100, center",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:100px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,5 20x10"},
      {"z 60, h 160, center",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:160px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,35 20x10"},
      {"z 60, h 220, center",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:220px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,65 20x10"},
      {"z 30, h 160, center",
          "<div class=m style='position:relative'><div style='height:30px'></div><div id=g style='height:160px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,5 20x10"},
      {"z 30, h 240, center",
          "<div class=m style='position:relative'><div style='height:30px'></div><div id=g style='height:240px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,45 20x10"},
      {"z 30, h 300, center",
          "<div class=m style='position:relative'><div style='height:30px'></div><div id=g style='height:300px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,75 20x10"},
      {"z 90, h 180, center",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:180px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,75 20x10"},
      {"z 90, h 198, center",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:198px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,84 20x10"},
      {"z 90, h 204, center",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:204px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,87 20x10"},
      {"z 90, h 220, center",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:220px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 100,95 20x10"},
      {"z 90, h 260, center",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:260px;displa"
          "y:flex;flex-direction:column;justify-content:center;'><div id=f style='position:absolute;width:20px;height:10p"
          "x;'></div></div></div>",
          "f 200,15 20x10"},
      {"z 90, h 40, end",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:40px;display"
          ":flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,20 20x10"},
      {"z 60, h 90, end",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:90px;display"
          ":flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,40 20x10"},
      {"z 60, h 110, end",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:110px;displa"
          "y:flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,60 20x10"},
      {"z 30, h 80, end",
          "<div class=m style='position:relative'><div style='height:30px'></div><div id=g style='height:80px;display"
          ":flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,0 20x10"},
      {"z 30, h 120, end",
          "<div class=m style='position:relative'><div style='height:30px'></div><div id=g style='height:120px;displa"
          "y:flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,40 20x10"},
      {"z 90, h 108, end",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:108px;displa"
          "y:flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,88 20x10"},
      {"z 90, h 112, end",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:112px;displa"
          "y:flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 200,-8 20x10"},
      {"z 90, h 210, end",
          "<div class=m style='position:relative'><div style='height:90px'></div><div id=g style='height:210px;displa"
          "y:flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 200,90 20x10"},
      {"z 60, h 10, end",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:10px;display"
          ":flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 0,60 20x10"},
      {"z 60, h 90, grid, end",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:90px;display"
          ":grid;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,40 20x10"},
      {"z 60, h 160, grid, center",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='height:160px;displa"
          "y:grid;align-items:center;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,35 20x10"},
      {"z 60, rows of 45 and 45, grid, end",
          "<div class=m style='position:relative'><div style='height:60px'></div><div id=g style='display:grid;align-"
          "items:end;grid-template-rows:45px 45px'><div id=f style='position:absolute;width:20px;height:10px;'></div></di"
          "v></div>",
          "f 100,40 20x10"},
      {"z 60, h 90, end, contained in the columns",
          "<div class=m style=''><div style='position:relative'><div style='height:60px'></div><div id=g style='heigh"
          "t:90px;display:flex;align-items:end;'><div id=f style='position:absolute;width:20px;height:10px;'></div></div>"
          "</div></div>",
          "f 100,40 20x10"},
      {"padding 80, h 60, end",
          "<div class=m style='position:relative'><div id=g style='height:60px;display:flex;align-items:end;padding-t"
          "op:80px'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,30 20x10"},
      {"padding 80, h 110, end",
          "<div class=m style='position:relative'><div id=g style='height:110px;display:flex;align-items:end;padding-"
          "top:80px'><div id=f style='position:absolute;width:20px;height:10px;'></div></div></div>",
          "f 100,80 20x10"},
  };
  for (const auto & k : rows) { // (places are from the inline start)
    const Page p(k.body, kBase + "div{min-width:0}.m{columns:6;column-fill:auto;width:600px;height:100px}");
    const RecycledContext cx(p);
    const Laid l(cx, viewport());
    ASSERT_EQ(l.result, GLAY_OK) << k.name << " " << l.field;
    EXPECT_EQ("f " + of(p, l.r, "f"), k.want) << k.name;
    EXPECT_EQ(glay_layout_result_outputs(l.r)->refusal_count, 0U) << k.name;
  }
}

// What no break divides in a positioned box: columns are as high as lets it end where it is, or, in one that breaks, begin the next column. As
// Chromium has them. Firefox differs in the first (300px), "in the second of three" (120px) and "its container goes on" (130px, `f` whole).
TEST(Multicol, BalancedColumnsHoldWhatNoBreakDividesInAPositionedBox) {
  const auto p = [](const std::string & kids, int h, const char * style = "") {
    return "<div id=p style='position:relative;height:" + std::to_string(h) + "px;" + style + "'>" + kids + "</div>";
  };
  const auto whole = [](const char * id, int h, const std::string & style = "") { return high(h, id, "contain:size;" + style); };
  const auto f = [&](int h, int top, const char * id = "f") { return whole(id, h, "position:absolute;width:20px;top:" + std::to_string(top) + "px"); };
  const auto holds = [](const std::string & kids, const char * style) { return std::string("<div id=f style='position:absolute;width:20px;") + style + "'>" + kids + "</div>"; };
  const struct {
    const char * name;
    int columns;
    std::string inner;
    const char * want, * style = "";
  } rows[] = {
      {"below others, whole", 2, whole("z", 100) + p(whole("f", 100, "position:absolute;width:20px"), 100) + "<div style='position:relative'>" + whole("g", 100, "position:absolute;width:20px") + "</div>",
          "m 0:0+200 | z 0:0+100 | p 0:100+100 | f 0:100+100 | g 1:0+100"},
      {"holds one that avoids breaks", 2, whole("z", 100) + p(holds(high(200, "g", "break-inside:avoid"), ""), 200), "m 0:0+200 | p 0:100+100 1:0+100 | f 0:100+100 1:0+100 | g 0:100+100 1:0+100"},
      {"crosses", 2, p(f(60, 70), 200), "m 0:0+130 | p 0:0+130 1:0+70 | f 0:70+60"},
      {"has room", 2, p(f(60, 30), 200), "m 0:0+100 | f 0:30+60"},
      {"may be divided", 2, p(high(60, "f", "position:absolute;width:20px;top:70px"), 200), "m 0:0+100 | f 0:70+30 1:0+30"},
      {"avoids breaks, and has no room", 2, p(high(60, "f", "position:absolute;width:20px;top:70px;break-inside:avoid"), 200), "m 0:0+100 | f 0:70+30 1:0+30"},
      {"two", 2, p(f(60, 70) + f(60, 130, "g"), 200), "m 0:0+130 | f 0:70+60 | g 1:0+60"},
      {"in the second column", 2, p(f(60, 170), 200), "m 0:0+115 | f 1:55+60"},
      {"in the first of three", 3, p(f(60, 50), 200), "m 0:0+110 | f 0:50+60"},
      {"in the second of three", 3, p(f(60, 170), 300), "m 0:0+130 | f 1:40+60"},
      {"a height that caps", 2, p(f(60, 70), 200), "m 0:0+110 | f 0:70+60", "max-height:110px"},
      {"a height that does not", 2, p(f(60, 70), 200), "m 0:0+130 | f 0:70+60", "max-height:150px"},
      {"longer than a column", 2, p(f(150, 50), 200), "m 0:0+200 | p 0:0+200 | f 0:50+150"},
      {"holds one that goes on", 2, p(holds(whole("h", 20) + whole("g", 60), "top:70px"), 200), "m 0:0+100 | f 0:70+30 1:0+60 | h 0:70+20 | g 1:0+60"},
      {"its container goes on", 2, p(holds(whole("g", 60), "top:70px"), 200), "m 0:0+100 | f 0:70+30 1:0+60 | g 1:0+60"},
      {"from the end", 2, p(whole("f", 60, "position:absolute;width:20px;bottom:70px"), 200), "m 0:0+130 | f 0:70+60"},
      {"beside pieces", 2, p(f(60, 70) + whole("a", 120) + whole("b", 80), 200, "height:auto"), "m 0:0+130 | f 0:70+60 | a 0:0+120 | b 1:0+80"},
      {"in a flex container", 2, p(f(60, 70), 200, "display:flex"), "m 0:0+130 | p 0:0+130 1:0+70 | f 0:70+60"},
      {"lines", 2, p(holds("XX<br>XX<br>XX", "width:40px;top:80px;orphans:2"), 200), "m 0:0+100 | f 0:80+20 1:0+40"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(held(k.name, "columns:" + std::to_string(k.columns) + ";width:" + std::to_string(k.columns * 100) + "px;" + k.style, k.inner, k.want), k.want) << k.name;
  }
}

// How high `#m` is, in units, and how many columns it has.
struct Filled {
  int32_t height = -1;
  size_t columns = 0;
  bool over = false; ///< Something in a column ends below it.
  bool edge = false; ///< A box is cut after the start edges of the one it is in: such a height is not looked for where a lower one parted the two.
  bool bare = false; ///< The edges of a box are in a column without anything that is in the box: no break point is there (CSS Fragmentation 3, 4.1).
  std::string tree;
};

int32_t lowest(const GLAY_Fragment * f) {
  int32_t low = glay_unit_to_raw(glay_fragment_size(f).block_size);
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    low = std::max(low, glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset) + lowest(glay_fragment_child(f, i)));
  }
  return low;
}

/* A box is cut in the fragment that its parent begins in, after the parent's start padding. */
bool cut_after_edge(const GLAY_Fragment * f) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * c = glay_fragment_child(f, i);
    const GLAY_Box * box = glay_fragment_box(c);
    if ((!i && box && glay_box_parent(box) && glay_box_first_child(glay_box_parent(box)) == box && glay_fragment_break_token(c) &&
            glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset) > 0) || cut_after_edge(c)) {
      return true;
    }
  }
  return false;
}

bool bare_edges(const GLAY_Fragment * f) {
  const size_t n = glay_fragment_child_count(f);
  const GLAY_Box * box = glay_fragment_box(f);
  if (!n && box && glay_box_first_child(box) && glay_unit_to_raw(glay_fragment_size(f).block_size) > 0) {
    return true;
  }
  for (size_t i = 0; i < n; i++) {
    if (bare_edges(glay_fragment_child(f, i))) {
      return true;
    }
  }
  return false;
}

Filled filled(const std::string & style, const std::string & inner) {
  const Page p(cols(style, inner), kBase);
  const RecycledContext cx(p);
  const Laid l(cx, viewport());
  Filled out;
  EXPECT_EQ(l.result, GLAY_OK) << l.field << " " << style << " " << inner;
  if (!l.r) {
    return out;
  }
  const void * node = p.el("#m");
  std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(l.r)};
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * box = glay_fragment_box(f);
    if (box && glay_box_node(box) == node) {
      out.height = glay_unit_to_raw(glay_fragment_size(f).block_size);
      out.columns = glay_fragment_child_count(f);
      out.over = lowest(f) > out.height;
      out.bare = bare_edges(f);
      out.edge = cut_after_edge(f);
      break;
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  out.tree = tree(l.r);
  return out;
}

std::string set_to(int32_t raw) {
  char text[64];
  snprintf(text, sizeof text, ";column-fill:auto;height:%.6fpx", raw / 64.0);
  return text;
}

// A height that balancing finds is one that does by the rules of columns of a set height, and the same columns.
TEST(Multicol, AFoundHeightIsTheSameSetByHand) {
  size_t least = 0, other = 0;
  for (const auto & k : balanced_rows()) {
    const std::string style = k.style;
    if (style.find("height") != std::string::npos || !strcmp(k.want, "0,0 300x0")) {
      continue;
    }
    const Filled found = filled("column-fill:balance;" + style, k.inner), set = filled(style + set_to(found.height), k.inner);
    EXPECT_EQ(found.tree, set.tree) << k.style << " " << k.inner;
    // One unit less, and a column more is needed, or something undivided has no room, or the edges of a box are parted from what is in it; but where a break is avoided, or `widows` is not met, that is what is wrong with it.
    const size_t count = static_cast<size_t>(atoi(k.style + strlen("columns:")));
    const bool rules = (style + k.inner).find("avoid") != std::string::npos || (style + k.inner).find("ws:") != std::string::npos || k.inner.find("X") != std::string::npos;
    const Filled less = filled(style + set_to(found.height - 1), k.inner);
    EXPECT_TRUE(rules || less.columns > count || less.over || less.bare || less.edge || k.inner.find("before:column") != std::string::npos) << k.style << " " << k.inner;
    (less.columns > count || less.over || less.bare ? least : other)++;
  }
  EXPECT_GE(least, 10u);
  EXPECT_GE(other, 5u);
}

// And so of pages made by chance: boxes divided anywhere or not at all, with padding, lines, avoided breaks.
TEST(Multicol, FoundHeightsOfManyPagesAreTheSameSetByHand) {
  uint32_t seed = 7;
  const auto draw = [&seed](uint32_t below) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % below;
  };
  size_t ruled = 0;
  for (int page = 0; page < 240; page++) {
    const bool rules = page % 2;
    const uint32_t count = 2 + draw(3);
    std::string inner, style = "columns:" + std::to_string(count) + ";orphans:" + std::to_string(rules ? 1 + draw(3) : 1) + ";widows:" + std::to_string(rules ? 1 + draw(3) : 1);
    for (uint32_t n = 2 + draw(6); n; n--) {
      const uint32_t kind = draw(rules ? 5 : 4);
      const std::string avoid = rules && !draw(3) ? "break-before:avoid;" : "";
      if (kind < 2) {
        inner += high(static_cast<int>(5 + draw(90)), "", avoid + (kind ? "contain:size" : ""));
      }
      else if (kind == 2) {
        inner += "<div style='" + avoid + "padding:" + std::to_string(draw(12)) + "px 0'>" + high(static_cast<int>(5 + draw(60)), "", draw(2) ? "contain:size" : "") + "</div>";
      }
      else if (kind == 3) {
        inner += "<div style='" + avoid + "'>X" + (draw(2) ? "<br>X" : "") + (draw(2) ? "<br>X<br>X" : "") + "</div>";
      }
      else {
        inner += "<div style='break-inside:avoid;" + avoid + "'>" + high(20) + high(static_cast<int>(5 + draw(40))) + "</div>";
      }
    }
    const Filled found = filled("column-fill:balance;" + style, inner), set = filled(style + set_to(found.height), inner);
    EXPECT_EQ(found.tree, set.tree) << style << " " << inner;
    EXPECT_LE(found.columns, count) << style << " " << inner;
    EXPECT_FALSE(found.over) << style << " " << inner;
    const Filled less = filled(style + set_to(found.height - 1), inner);
    EXPECT_TRUE(rules || less.columns > count || less.over || less.bare || less.edge) << style << " " << inner;
    ruled += less.columns <= count && !less.over && !less.bare;
  }
  EXPECT_GE(ruled, 5u);
}

TEST(Multicol, AChangedStyleIsANewPage) {
  // With text in the container, and with blocks alone, where nothing but the columns asks for other boxes.
  const std::string blocks = high(90, "b") + "<div id=c style='break-before:column'>XX XX</div>", text = "<ul style='margin:0'><li id=l>XX XX XX</ul>XX XX<span id=a> XX XX</span>" + blocks;
  const std::string styles[] = {"columns:3;height:60px", "display:flow-root", "columns:3;height:60px", "columns:2;height:60px", "columns:70px;height:60px",
      "columns:3", "columns:3;column-fill:balance", "columns:2;column-fill:balance", "columns:2;column-fill:balance;max-height:40px", "columns:3;column-fill:balance;height:60px",
      "columns:3;column-fill:balance-all;orphans:2;widows:2", "columns:3;column-gap:30px;height:60px", "columns:3;max-height:40px", "columns:auto;height:60px", "columns:3;display:list-item;height:60px",
      "columns:3;display:list-item;list-style:inside;height:60px", "columns:3;justify-content:end;column-width:50px;height:60px", "columns:3;display:flex;height:60px",
      "columns:3;column-rule:4px solid;height:60px", "columns:3;direction:rtl;height:60px", "columns:3;height:60px;text-align:end;text-indent:10px", "columns:3;height:60px",
      "columns:auto;display:flow-root;height:60px;text-indent:10px",
      // (Nothing but the columns: neither the box's mode nor an inherited value is another.)
      "columns:auto;display:flow-root;height:60px", "columns:3;display:flow-root;height:60px", "display:flow-root;height:60px"};
  const std::string sheet = "#m::before{content:\"XX\"} #m::first-line{line-height:30px} #m::first-letter{font-size:30px}";
  for (const auto & [inner, extra] : {std::pair<std::string, std::string>{text, ""}, {text, sheet}, {blocks, ""}}) {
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

// An outside marker is the container's, beside its first column, and what an inside one is on is a column's.
TEST(Multicol, TheMarkerIsBesideTheColumns) {
  for (const bool outside : {true, false}) {
    const Page p(cols(std::string("columns:3;height:60px;display:list-item;list-style:") + (outside ? "decimal outside" : "decimal inside"), high(90, "b")), kBase);
    const RecycledContext cx(p);
    const Laid l(cx, viewport());
    ASSERT_EQ(l.result, GLAY_OK) << l.field;
    const GLAY_Fragment * container = nullptr;
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(l.r)};
    while (!todo.empty() && !container) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      container = glay_fragment_box(f) && glay_box_node(glay_fragment_box(f)) == p.el("#m") ? f : nullptr;
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    ASSERT_NE(container, nullptr);
    int markers = 0, columns = 0;
    for (size_t i = 0; i < glay_fragment_child_count(container); i++) {
      const GLAY_Box * b = glay_fragment_box(glay_fragment_child(container, i));
      ASSERT_NE(b, nullptr);
      if (glay_box_pseudo(b) == GLAY_PSEUDO_MARKER) {
        markers++;
        EXPECT_LT(glay_unit_to_raw(glay_fragment_child_offset(container, i).inline_offset), 0);
      }
      else {
        columns++;
      }
    }
    EXPECT_EQ(markers, outside ? 1 : 0);
    EXPECT_EQ(columns, 2);
  }
}

TEST(Multicol, AFailedAllocationIsReportedAndLeavesNothing) {
  const std::string flow = high(50) + "XX XX<div id=a style='break-before:column'>XX XX XX</div>" + high(70, "b");
  // Boxes that begin before what contains them, and one that is aligned in a later column.
  const std::string placed = high(120) + "<div style='opacity:.5;position:relative;height:50px'><div style='position:absolute;top:-50px;width:20px;height:100px'><i style='position:absolute;"
                             "top:-50px;height:20px;width:9px'></i></div></div><div style='display:grid;align-items:end'><b style='position:absolute;height:20px;width:9px'></b>" + high(150) + "</div>";
  const std::string at = "columns:60px;column-gap:10px;justify-content:center;column-rule:2px solid;";
  for (const auto & [style, inner] : {std::pair(at + "column-fill:auto", flow), std::pair(at + "column-fill:balance", flow), std::pair(at + "column-fill:auto;height:100px;position:relative", placed)}) {
    const Page p(cols(style, inner), kBase);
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
}

// One gap between each two columns that exist, those that overflow too, as high as the columns.
TEST(Multicol, TheGapsAreRecorded) {
  // (Under a limit, a box that nothing divides reaches past the columns and makes them no higher.)
  for (const char * height : {"height:20px", "column-fill:auto;max-height:20px"}) {
    const Page p(cols(std::string("columns:3;column-gap:30px;column-rule:4px solid;padding:5px;width:300px;") + height,
                     "<div style='position:relative'><div style='position:absolute;contain:size;width:5px;height:50px'></div></div>" + high(90, "a")),
        kBase);
    const RecycledContext cx(p);
    const Laid l(cx, viewport());
    ASSERT_EQ(l.result, GLAY_OK) << height << " " << l.field;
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
    EXPECT_EQ(g->total[GLAY_GAP_COLUMN], 4u);
    for (int i = 0; i < 4; i++) {
      const GLAY_LogicalRect & r = g->gaps[GLAY_GAP_COLUMN][i].rect;
      EXPECT_EQ(g->gaps[GLAY_GAP_COLUMN][i].number, (size_t)i);
      EXPECT_EQ(glay_unit_to_raw(r.offset.inline_offset), (5 + 80 + i * 110) * 64) << i;
      EXPECT_EQ(glay_unit_to_raw(r.size.inline_size), 30 * 64) << i;
      EXPECT_EQ(glay_unit_to_raw(r.offset.block_offset), 5 * 64) << i;
      EXPECT_EQ(glay_unit_to_raw(r.size.block_size), 20 * 64) << i;
    }
  }
}

// The gaps of the first container that has any: number, where it is across the columns, and what is beside it along them, `|` where a box
// that spans the columns lies across. `all`: those of all containers.
std::string gaps(const std::string & body, bool all = false) {
  const Page p(body, kBase);
  const RecycledContext cx(p);
  const Laid l(cx, viewport());
  EXPECT_EQ(l.result, GLAY_OK) << l.field;
  std::vector<const GLAY_Fragment *> todo;
  std::string out;
  if (l.r) {
    todo.push_back(glay_layout_result_fragment(l.r));
  }
  while (!todo.empty() && (all || out.empty())) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_FragmentGaps * g = glay_fragment_gaps(f);
    for (size_t i = 0; g && i < g->count[GLAY_GAP_COLUMN]; i++) {
      const GLAY_Gap & k = g->gaps[GLAY_GAP_COLUMN][i];
      const auto px = [](GLAY_Unit u) { return glay_unit_to_raw(u) / 64; };
      int at = px(k.rect.offset.block_offset);
      out += (out.empty() ? "" : i ? " " : " ; ") + std::to_string(k.number) + "/" + std::to_string(g->total[GLAY_GAP_COLUMN]) + "@" + std::to_string(px(k.rect.offset.inline_offset)) + ":";
      for (size_t t = 0, run = 0; t <= k.junction_count; t++) {
        run += k.runs[run].end <= t;
        const unsigned flags = k.runs[run].flags;
        const int end = t < k.junction_count ? px(k.junctions[t].start) : px(k.rect.offset.block_offset) + px(k.rect.size.block_size);
        out += std::to_string(at) + (flags & GLAY_GAP_CROSSED ? "|" : flags & GLAY_GAP_AFTER ? "=" : flags & GLAY_GAP_BEFORE ? "<" : "-");
        out += t == k.junction_count ? std::to_string(end) : k.junctions[t].crossing != GLAY_GAP_NONE ? std::to_string(end) + "+" : "";
        if (t < k.junction_count && k.junctions[t].crossing != GLAY_GAP_NONE) {
          const GLAY_Gap & row = g->gaps[GLAY_GAP_ROW][k.junctions[t].crossing];
          EXPECT_EQ(px(row.rect.offset.block_offset), end);
          EXPECT_EQ(px(row.rect.offset.block_offset) + px(row.rect.size.block_size), px(k.junctions[t].end));
        }
        at = t < k.junction_count ? px(k.junctions[t].end) : end;
        if (flags & GLAY_GAP_CROSSED) {
          EXPECT_EQ(flags, (unsigned)GLAY_GAP_CROSSED | GLAY_GAP_BEFORE | GLAY_GAP_AFTER);
        }
      }
    }
    // A row gap: its place, how long it is, and what is above and below each column.
    for (size_t i = 0; g && i < g->count[GLAY_GAP_ROW]; i++) {
      const GLAY_Gap & k = g->gaps[GLAY_GAP_ROW][i];
      out += " " + std::to_string(k.number) + "/" + std::to_string(g->total[GLAY_GAP_ROW]) + "@" + std::to_string(glay_unit_to_raw(k.rect.offset.block_offset) / 64) + "x" +
             std::to_string(glay_unit_to_raw(k.rect.size.inline_size) / 64) + ":";
      for (size_t t = 0, run = 0; t <= k.junction_count; t++) {
        run += k.runs[run].end <= t;
        const unsigned flags = k.runs[run].flags;
        out += flags == (unsigned)(GLAY_GAP_BEFORE | GLAY_GAP_AFTER) ? "=" : flags & GLAY_GAP_BEFORE ? "<" : flags & GLAY_GAP_AFTER ? ">" : "-";
        if (t < k.junction_count) {
          const GLAY_LogicalRect & c = g->gaps[GLAY_GAP_COLUMN][k.junctions[t].crossing].rect;
          EXPECT_EQ(glay_unit_to_raw(c.offset.inline_offset), glay_unit_to_raw(k.junctions[t].start));
          EXPECT_EQ(glay_unit_to_raw(c.offset.inline_offset) + glay_unit_to_raw(c.size.inline_size), glay_unit_to_raw(k.junctions[t].end));
        }
      }
    }
    if (g && !g->count[GLAY_GAP_ROW] && g->total[GLAY_GAP_ROW]) {
      out += " none of " + std::to_string(g->total[GLAY_GAP_ROW]);
    }
    for (size_t i = glay_fragment_child_count(f); i--;) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  return out;
}

// `rule-visibility-items: all` draws where no column has content, and `rule-break: none` past what spans the columns (CSS Gap Decorations 1, 3.2
// and 3.4): one gap goes through all rows, as wide as the container has columns.
TEST(Multicol, AGapGoesThroughAllRows) {
  const std::string s = high(20, "", "column-span:all"), rule = "column-rule:4px solid;";
  const struct {
    std::string style, inner, want;
  } rows[] = {
      {"columns:3;height:100px", high(20), "0/2@100:0<100 1/2@200:0-100"},
      {"columns:3;height:100px", high(30) + s + high(200), "0/2@100:0=10|30=100 1/2@200:0=10|30=100"},
      // Three columns in the second row, and a line in the first.
      {"columns:3;height:100px", "X" + s + high(170), "0/2@100:0<20|40=100 1/2@200:0-20|40=100"},
      {"columns:3", "X" + s + "X<br>X" + s, "0/2@100:0<20|40=60 1/2@200:0-20|40<60"},
      // Those that overflow are beside no box that spans the columns.
      {"columns:2;height:100px", "X" + s + high(160), "0/2@150:0<20|40=100 1/2@300:40=100"},
      {"columns:2;height:100px;justify-content:center;column-width:100px", "X" + s + high(160), "0/2@150:0<20 0/2@100:40=100 1/2@200:40=100"},
      // In an outer column the last row is as high as there is room for.
      {"columns:1", "X", ""},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(gaps(cols(rule + k.style, k.inner)), k.want) << k.style << " " << k.inner;
  }
  // Between rows that wrap is a row gap, and none under the last.
  const std::string set = rule + "row-gap:10px;column-fill:auto;column-height:20px;", span = high(5, "", "column-span:all");
  const struct {
    std::string style, inner, want;
  } wrapped[] = {
      {"columns:3", high(100), "0/2@100:0=20+30=50 1/2@200:0=20+30<50 0/1@20x300:==<"},
      {"columns:3", high(130), "0/2@100:0=20+30=50+60<80 1/2@200:0=20+30=50+60-80 0/2@20x300:=== 1/2@50x300:=<<"},
      {"columns:1", high(30), " 0/1@20x300:="},
      // What spans the columns is above and below all of them.
      {"columns:3", high(60) + span + high(10), "0/2@100:0=20+30|35<50 1/2@200:0=20+30|35-50 0/1@20x300:==="},
      {"columns:3", high(45) + span + high(10), "0/2@100:0=15|20+30<50 1/2@200:0=15|20+30-50 0/1@20x300:=<<"},
      {"columns:3;column-wrap:nowrap", high(70), "0/3@100:0=20 1/3@200:0=20 2/3@300:0=20"},
  };
  for (const auto & k : wrapped) {
    EXPECT_EQ(gaps(cols(k.style + ";" + set, k.inner)), k.want) << k.style << " " << k.inner;
  }
  // What is noted of them where there is little to be between.
  const struct {
    std::string style, inner, want;
  } few[] = {
      {"columns:2;column-height:0;column-fill:balance", high(15, "", "column-span:all"), ""},
      {"columns:2;column-height:20px;column-wrap:nowrap;column-fill:balance", high(30) + span, "0/1@150:0=15"},
      {"columns:2;column-height:40px;height:30px", high(20) + high(5, "", "column-span:all;margin-bottom:5px") + high(0, "", "column-span:all;margin:5px 0") + high(60), "0/1@150:0=10|25=40+50<90 0/1@40x300:=<"},
      {"columns:2;column-height:50px;height:55px", high(20), "0/1@150:0<50"},
      {"columns:2;column-height:0", high(3), "0/1@150:0=0+10<10 0/1@0x300:=<"},
      {"columns:2;column-height:10px", high(30) + high(25, "", "column-span:all"), "0/1@150:0=10+20=30+40|65<70 0/2@10x300:== 1/2@30x300:=="},
      {"columns:2;column-wrap:wrap;column-height:auto;column-fill:balance", high(60) + high(15, "", "column-span:all;margin-bottom:10px"), "0/1@150:0=30|55<55"},
      {"columns:2;column-height:auto", span + high(30), "0/1@150:5<35"},
      // Lines overflow a row less high than they are, and what spans the columns is under the last.
      {"columns:1;column-height:1px;column-fill:balance;row-gap:20px", "<div style='line-height:10px'>X<br>X<br>X</div>" + span, " 0/3@1x300:= 1/3@22x300:= 2/3@43x300:="},
      {"columns:2;column-height:1px;row-gap:20px", "<div style='line-height:10px'>X<br>X<br>X</div>" + high(45, "", "column-span:all;margin-bottom:25px"), "0/1@150:0=1+21<22+42|87 0/2@1x300:=< 1/2@22x300:=>"},
      {"columns:3;column-wrap:wrap;column-height:50px;column-fill:balance;row-gap:20px", "<div style='line-height:10px'>X<br>X<br>X</div>" + high(0, "", "column-span:all;margin-bottom:25px"), "0/2@100:0=10|35<50 1/2@200:0=10|35-50"},
      // The columns are where the first row of them has them.
      {"columns:2;column-width:100px;column-height:20px;justify-content:end", high(20, "", "column-span:all") + high(30), "0/1@200:0|20+30=50 0/1@20x300:=="},
  };
  for (const auto & k : few) {
    EXPECT_EQ(gaps(cols(set + k.style, k.inner)), k.want) << k.style << " " << k.inner;
  }
  // In the next outer column they are counted on.
  EXPECT_EQ(gaps(cols("columns:3;height:75px", "<div style='columns:2;column-gap:0;" + set + "'>" + high(250) + "</div>"), true), "0/1@50:0=20+30=50 0/2@20x100:== ; 0/1@50:0=20+30=50 2/4@20x100:== ; 0/1@50:0=20+30=50 4/6@20x100:== ; 0/1@50:0<20 none of 6");
  const std::string rest = high(50) + "<div style='position:relative'><div style='position:absolute;width:20px;height:200px'></div></div>";
  EXPECT_EQ(gaps(cols("columns:2;height:100px", "<div style='columns:2;column-gap:0;" + set + "'>" + rest + "</div>"), true), "0/1@75:0=20+30=50 0/1@20x150:== ; 0/1@75:0=20 none of 1 ; 0/1@75:0=20 none of 1 ; 0/1@75:0=20 none of 1 ; 0/1@75:0=20 none of 1 ; 0/1@75:0<20 none of 1");
  // A break falls in one, which is in neither fragment.
  EXPECT_EQ(gaps(cols("columns:3;height:100px", high(70) + "<div style='columns:2;" + set + "'>" + high(100) + "</div>")), "0/1@40:0=20 none of 1");
  EXPECT_EQ(gaps(cols("columns:3;height:100px", "<div style='columns:2;column-gap:0;height:250px;column-rule:4px solid'>X</div>")), "0/1@50:0<100");
  EXPECT_EQ(gaps(cols("columns:3;height:100px", high(90) + "<div style='columns:2;column-gap:0;height:50px;column-rule:4px solid'>" + high(20) + "</div>")),
      "0/1@50:0=10");
}

// Rows where little decides: an end that content reaches in a row, rows of no height, forced breaks in a balanced row, margins at a row's start.
TEST(Multicol, TheEdgesOfRows) {
  const std::string all = "column-span:all;";
  const struct {
    std::string style, inner, want;
  } rows[] = {
      {"columns:2;column-height:30px;row-gap:20px;height:55px", high(60, "", "break-inside:avoid") + high(120) + high(0, "s", all + "margin-bottom:25px"), "0,130 300x0 / 0,0 300x55"},
      {"columns:2;column-height:0;column-wrap:wrap", high(15, "", all + "margin-bottom:10px") + high(30, "s", all + "margin:5px 0"), "0,45 300x30 / 0,0 300x60"},
      {"columns:2;column-height:0;column-wrap:wrap", high(15, "", all) + high(30, "", all) + high(2, "s", "break-before:column"), "0,60 150x1 150,60 150x1 / 0,0 300x60"},
      {"columns:2;column-height:50px;column-fill:balance;row-gap:10px;max-height:10px",
          high(60) + high(10, "", "break-before:column") + high(0, "s", all + "margin-top:12px") + high(60), "0,77 300x0 / 0,0 300x10"},
      {"columns:100px;column-height:1px;column-wrap:wrap;row-gap:5px", high(70, "", all + "margin-bottom:30px") + high(70, "s", all + "margin-top:10px"), "0,112 300x70 / 0,0 300x181"},
      {"columns:1;column-fill:balance;margin-trim:block-end", high(0, "", "margin-bottom:10px") + high(30, "", all + "margin-bottom:25px") + high(5, "", all + "margin:5px 0") + high(60, "s", "margin-top:10px;break-inside:avoid"), "0,85 300x60 / 0,0 300x145"},
      {"columns:2;column-height:50px;column-wrap:wrap;row-gap:10px;margin-trim:block-end",
          high(20, "", "break-inside:avoid") + high(0, "", "margin-top:10px") + high(10, "", "margin-top:10px;break-before:column") + high(15, "s", all + "margin-bottom:10px") + high(60, "", "margin-top:10px;break-before:column") + high(60, "", "break-after:column"), "0,30 300x15 / 0,0 300x170"},
      // No clamp point is between two boxes that span the columns.
      {"columns:2;continue:collapse;max-height:30px", high(20, "", all) + high(20, "s", all), "0,20 300x20 / 0,0 300x30"},
      // Forced breaks fill a row, and more is left.
      {"columns:2;column-wrap:wrap;column-fill:balance", high(90) + high(10, "", "break-before:column") + high(30, "s", "break-before:column"), "0,110 150x15 150,110 150x15 / 0,0 300x125"},
      {"columns:3;column-wrap:wrap;column-fill:balance", high(10) + high(90, "", "break-before:column") + high(10, "", "break-before:column") + high(30, "s", "break-before:column"), "0,110 100x10 100,110 100x10 200,110 100x10 / 0,0 300x120"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols(k.style, k.inner), "s") + " / " + places(cols(k.style, k.inner), "m"), k.want) << k.style << " " << k.inner;
  }
  // A row whose columns all end at forced breaks is balanced (Chromium).
  std::string ones;
  for (int i = 0; i < 5; i++) {
    ones += high(1, "", "break-before:column");
  }
  EXPECT_EQ(places(cols("columns:2;column-height:20px;column-fill:balance;row-gap:5px", "<div id=a>" + ones + "</div>"), "a"), "0,0 150x1 150,0 150x1 0,25 150x1 150,25 150x1 0,50 150x1");
  // One that ends at a forced break is filled where a column of it ends at no such break (Chromium).
  const std::string ends = cols("columns:100px;column-height:40px;column-fill:balance;row-gap:10px;height:90px;margin-trim:block-start",
      high(100, "a", "margin-top:10px;break-after:column") + high(250, "b") + high(0, "s", all + "margin-bottom:25px"));
  EXPECT_EQ(places(ends, "a"), "0,0 100x40 100,0 100x40 200,0 100x20");
  EXPECT_EQ(places(ends, "s"), "0,153.34375 300x0");
  const std::string short_ends = cols("columns:2;column-height:40px;column-fill:balance;min-height:140px",
      high(35, "a") + high(20, "b", "break-after:column") + high(35) + high(5, "s", all + "margin:5px 0") + high(5, "", "margin-bottom:30px"));
  EXPECT_EQ(places(short_ends, "a"), "0,0 150x35");
  EXPECT_EQ(places(short_ends, "b"), "0,35 150x5 150,0 150x15");
  EXPECT_EQ(places(short_ends, "s"), "0,82.5 300x5");
  // What is left of a positioned box takes one row of each fragmentainer around, as high as it has room to be, and no other (Chromium).
  const struct {
    int outer;
    std::string style;
    int high;
    std::string want;
  } left[] = {
      {20, "", 60, "0,0 20x20 75,0 20x20 150,0 20x20"},
      {30, "", 150, "0,0 20x30 75,0 20x30 150,0 20x30 225,0 20x30 300,0 20x30"},
      {60, "", 300, "0,0 20x40 75,0 20x40 150,0 20x40 225,0 20x40 300,0 20x40 375,0 20x40 450,0 20x40 525,0 20x20"},
      {100, "", 180, "0,0 20x40 75,0 20x40 150,0 20x40 225,0 20x40 300,0 20x20"},
      {30, ";column-height:auto;height:40px", 150, "0,0 20x30 75,0 20x30 150,0 20x30 225,0 20x30 300,0 20x30"},
  };
  for (const auto & k : left) {
    const std::string page = cols("columns:2;height:" + std::to_string(k.outer) + "px", "<div style='columns:2;column-gap:0;column-height:40px;column-wrap:wrap;row-gap:10px" + k.style +
        "'><div style='position:relative'><div id=s style='position:absolute;width:20px;height:" + std::to_string(k.high) + "px'></div></div></div>");
    EXPECT_EQ(places(page, "s"), k.want) << k.outer << k.style;
  }
  // The columns after what is left of a box that spans them, which had ended, are not what a trimmed margin moves.
  EXPECT_EQ(places(cols("columns:3;height:50px", "<div style='columns:2;column-gap:0;margin-trim:block-end'><div style='column-span:all;height:20px'>" + high(70) + "</div>" + high(100, "s") + "</div>"), "s"), "0,20 50x30 50,20 50x30 100,0 50x20 150,0 50x20");
  // In an outer column a row of no height has no other place to be.
  EXPECT_EQ(places(cols("columns:2;height:30px", high(5) + "<div style='columns:2;column-height:0'>" + high(2, "s", "break-inside:avoid") + "</div>"), "s"), "0,5 65x1 85,5 65x1");
}

// What a box that spans the columns asks for of columns, it asks for of those around: it is in none of its container's (CSS Fragmentation 4,
// #break-between, and `break-before` "on a first in-flow child box are propagated to its container"). Chromium does so before such a box and
// not after one that columns follow, or through a box around one; Firefox has no forced breaks between columns.
TEST(Multicol, ASpannerBreaksTheColumnsAround) {
  const std::string before = "column-span:all;break-before:column", after = "column-span:all;break-after:column";
  const struct {
    std::string inner, id, want;
  } rows[] = {
      {high(40, "a") + high(40, "s", before) + high(40, "b"), "s", "100,0 100x40"},
      {high(40, "a") + high(40, "s", before) + high(40, "b"), "b", "100,40 50x20 150,40 50x20"},
      {high(40, "s", after) + high(40, "b"), "b", "100,0 50x20 150,0 50x20"},
      {high(40, "s", after) + high(40, "b", "column-span:all"), "b", "100,0 100x40"},
      {high(40, "a") + "<div>" + high(40, "s", before) + "</div>", "s", "100,0 100x40"},
      // As the first and as the last thing in it, before and after the container.
      {high(40, "s", before), "m", "100,0 100x40"},
      {"<div>" + high(40, "s", before) + "</div>", "m", "100,0 100x40"},
      {"<div style='column-span:all'>" + high(40, "s", "break-before:column") + "</div>", "m", "100,0 100x40"},
      {high(40, "s", after), "z", "100,0 100x9"},
      {"<div>" + high(40, "s", after) + "</div>", "z", "100,0 100x9"},
      // What is in the columns breaks those, and a row ends before what spans it anyway.
      {high(40, "a", "break-after:column") + high(40, "s", "column-span:all"), "s", "0,50 100x40"},
      {high(40, "a", "break-before:column"), "m", "0,30 100x20"},
      {"<div style='columns:1'><div style='column-span:all'></div>" + high(40, "s", before) + "</div>", "m", "0,30 100x40"},
      // An avoided break is carried out as well.
      {high(180, "a") + high(90, "s", "column-span:all;break-before:avoid;contain:size"), "m", "100,0 100x180"},
  };
  for (const auto & k : rows) {
    const std::string page = "<div class=m style='columns:3;height:200px'>" + high(30) + "<div id=m style='columns:2;column-gap:0'>" + k.inner +
        "</div><div id=z style='height:9px'></div></div>";
    EXPECT_EQ(places(page, k.id), k.want) << k.inner;
  }
}

// Columns of 100px: what stands in which is both browsers'.
TEST(Multicol, WhereColumnsBreak) {
  const struct {
    const char * style, * inner, * id, * want;
  } rows[] = {
      // What is left of an inline box beside a block in it is not there, so no break is after it.
      {"height:100px", "<span><div id=a style='break-before:column;height:50px'></div></span><span><div id=b style='break-before:column;height:50px'></div></span>",
          "a", "0,0 100x50"},
      {"height:100px", "<span><div id=a style='break-before:column;height:50px'></div></span><span><div id=b style='break-before:column;height:50px'></div></span>",
          "b", "100,0 100x50"},
      {"height:100px", "<div style='height:30px'></div><div id=a><span><div style='break-before:column;height:50px'></div></span></div>", "a", "100,0 100x50"},
      {"height:100px", "<div style='height:30px'></div><div id=a style='border-top:9px solid'><span><div style='contain:size;height:91px'></div></span></div>", "a",
          "100,0 100x100"},
      // A forced break stays in a box with layout containment, and at its edge does nothing.
      {"height:100px", "<div style='height:30px'></div><div id=a style='contain:layout'><div style='break-before:column;height:20px'></div></div>", "a", "0,30 100x20"},
      {"height:100px", "<div style='height:30px'></div><div id=a><div style='break-before:column;height:20px'></div></div>", "a", "100,0 100x20"},
      // Nor does one that only a flex container in it knows of, as its lines are known to it alone.
      {"height:100px", "<div style='height:30px'></div><div id=a style='contain:layout'><div style='display:flex;flex-wrap:wrap'><div style='break-before:column;width:100px;height:20px'></div></div></div><div id=n style='height:9px'></div>", "a", "0,30 100x20"},
      {"height:100px", "<div style='height:30px'></div><div id=a style='contain:layout'><div style='display:flex;flex-wrap:wrap'><div style='break-after:column;width:100px;height:20px'></div></div></div><div id=n style='height:9px'></div>", "n", "0,50 100x9"},
      {"height:100px", "<div style='height:30px'></div><div id=a style=''><div style='display:flex;flex-wrap:wrap'><div style='break-before:column;width:100px;height:20px'></div></div></div><div id=n style='height:9px'></div>", "a", "100,0 100x20"},
      {"height:100px", "<div style='height:30px'></div><div id=a style=''><div style='display:flex;flex-wrap:wrap'><div style='break-after:column;width:100px;height:20px'></div></div></div><div id=n style='height:9px'></div>", "n", "100,0 100x9"},
      // `orphans` gives way before `break-before: avoid` does, and not where the box may move.
      {"height:50px;orphans:2;widows:2", "<div>X</div><div id=a style='break-before:avoid'>X<br>X</div>", "a", "0,20 100x30 100,0 100x20"},
      {"height:50px;orphans:2;widows:2", "<div>X</div><div style='break-before:avoid'><div id=a>X<br>X</div></div>", "a", "0,20 100x30 100,0 100x20"},
      {"height:50px;orphans:2;widows:2", "<div>X</div><div id=a>X<br>X</div>", "a", "100,0 100x40"},
      // An inline box in the columns themselves contains what is positioned, also from a later column.
      {"height:100px", "<div style='height:40px'></div>X<span style='position:relative'>X<div style='contain:size;height:90px'></div><div id=a style='position:absolute;top:0;left:0;width:9px;height:30px'></div></span>", "a",
          "20,40 9x30"},
      // What overflows a box that ends in this column may lie on its repeated edge.
      {"height:100px", "<div style='border:solid;border-width:15px 0;box-decoration-break:clone;height:100px'><div id=a style='height:155px'></div></div>", "a",
          "0,15 100x70 100,15 100x85"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols(std::string("columns:3;") + k.style, k.inner), k.id), k.want) << k.style << " " << k.inner;
  }
}

// A positioned box from a child that no break divides is where its containing block has it, if that is whole and has it in this column.
TEST(Multicol, APositionedBoxInAContainingBlockThatIsWhole) {
  const struct {
    const char * style, * inner, * want;
  } rows[] = {
      // The container is the containing block, which its columns do not divide: a fixed box in columns in columns.
      {"columns:2;height:100px;width:100px;transform:translateX(0)",
          "<div class=m style='columns:2;width:50px'><div style='position:relative'><div style='position:absolute'><div id=a style='position:fixed;height:100%;width:100%;top:-20px'></div></div></div></div>",
          "0,-20 100x100"},
      {"columns:2;height:100px;width:100px;transform:translateX(0)",
          "<div class=m style='columns:2;width:50px'><div style='position:relative'><div style='position:absolute'><div id=a style='position:fixed;height:200px;width:9px;top:-20px'></div></div></div></div>",
          "0,-20 9x200"},
      {"columns:2;height:40px;position:relative", "X<br>X<br><b style='display:inline-block'>X<i id=a style='position:absolute;top:30%;height:50%;width:9px'></i></b>", "170,12 9x20"},
      // An inline box of lines that are all in this column, from an atomic inline.
      {"columns:2;height:100px", "X <span style='position:relative'>X<br><b style='display:inline-block'>X<i id=a style='position:absolute;top:0;left:0;height:50px;width:9px'></i></b></span>",
          "40,0 9x50"},
      {"columns:2;height:40px", "X<br>X<div style='position:relative'><b style='display:inline-block'>X<i id=a style='position:absolute;height:100%;width:9px'></i></b><br>X</div>", "170,0 9x40"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols(k.style, k.inner), "a"), k.want) << k.style << " " << k.inner;
  }
}

// An anchor that is positioned itself goes on after its containing block has ended, and a box placed by it waits for all of it.
TEST(Multicol, AnAnchorThatGoesOnPastItsContainingBlock) {
  const std::string on = "<div id=a style='position:absolute;position-anchor:--a;top:anchor(top);bottom:anchor(bottom);left:anchor(left);right:anchor(right)'></div>";
  const struct {
    std::string inner;
    const char * want;
  } rows[] = {
      {"<div style='position:relative'><div style='position:relative'><div style='anchor-name:--a;position:absolute;left:10px;width:10px;top:70px;height:100px'></div>" +
              high(50) + "</div>" + on + "</div>",
          "10,70 10x30 110,0 10x70"},
      {"<div style='position:relative'><div style='position:relative'><div style='anchor-name:--a;position:absolute;left:10px;width:10px;top:70px;height:250px'></div>" +
              high(50) + "</div>" + on + "</div>",
          "10,70 10x30 110,0 10x100 210,0 10x100 310,0 10x20"},
      {"<div style='position:relative'><div style='height:50px'>" + high(40) + "<div style='anchor-name:--a;margin-left:10px;width:10px;height:100px'></div></div>" + on + "</div>",
          "10,40 10x60 110,0 10x40"},
      // The last of two of a name, which is found after its column and goes back to it.
      {"<div style='position:relative'>" + high(20, "", "anchor-name:--a;margin-left:10px;width:10px") + high(200) +
              "<div style='anchor-name:--a;position:absolute;left:30px;width:20px;top:130px;height:30px'></div>" + on + "</div>",
          "130,30 20x30"},
      // The same where that is in another containing block, which ends with the outer one or before it.
      {"<div style='position:relative'><div style='position:relative'>" + high(20, "", "anchor-name:--a;margin-left:10px;width:10px") + high(200) +
              "<div style='anchor-name:--a;position:absolute;left:30px;width:20px;top:130px;height:30px'></div></div>" + on + "</div>",
          "130,30 20x30"},
      {"<div style='position:relative'><div style='position:relative'>" + high(20, "", "anchor-name:--a;margin-left:10px;width:10px") + high(200) +
              "<div style='anchor-name:--a;position:absolute;left:30px;width:20px;top:130px;height:30px'></div></div>" + high(150) + on + "</div>",
          "130,30 20x30"},
      // The same of one inside a box that goes back.
      {"<div style='position:relative'>" + high(20, "", "anchor-name:--a;margin-left:10px;width:10px") + high(200) +
              "<div style='position:absolute;left:30px;top:130px'><div style='anchor-name:--a;width:20px;height:30px'></div></div>" + on + "</div>",
          "130,30 20x30"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols("columns:3;height:100px", k.inner), "a"), k.want) << k.inner;
  }
}

// An inline box in which only a positioned box goes on still contains what is fixed to it there.
TEST(Multicol, AnInlineBoxContainsWhatIsInABoxThatGoesOnWithoutIt) {
  EXPECT_EQ(places(cols("columns:3;height:100px", high(200) + "<span style='filter:blur(0)'>" + high(200) + "<div style='position:absolute'>" + high(200) +
                                                      "<div id=a style='position:fixed;top:0;left:0;width:20px;height:150px'></div></div></span>"), "a"),
      "200,0 20x100 300,0 20x50");
  // The text ends in the first column.
  EXPECT_EQ(places(cols("columns:3;height:100px", high(50) + "<span style='filter:blur(0)'>" + high(20) + "<div style='position:absolute'>" + high(200) +
                                                      "<div id=a style='position:fixed;top:0;left:0;width:20px;height:150px'></div></div></span>"), "a"),
      "0,50 20x50 100,0 20x100");
}

// A box in a rendered legend is contained by the whole padding box of the fieldset, one in its content by what is below the legend.
TEST(Multicol, APositionedBoxInALegend) {
  const struct {
    int legend, content;
    const char * fieldset, * box, * whole, * broken;
    bool below;
  } rows[] = {
      {60, 50, "", "top:0;height:30px", "2,0 20x30", "2,0 20x30", false},
      {60, 50, "", "top:0;height:100%", "2,0 20x110", "2,0 20x100 102,0 20x10", false},
      {60, 50, "", "bottom:0;height:30px", "2,80 20x30", "2,80 20x20 102,0 20x10", false},
      {60, 50, "", "top:0;height:30px", "0,60 20x30", "0,60 20x30", true},
      {60, 50, "border:10px solid", "top:0;height:30px", "12,10 20x30", "12,10 20x30", false},
      {60, 0, "min-height:80px", "bottom:0;height:30px", "2,50 20x30", "2,50 20x30", false},
      {60, 50, "display:grid", "grid-row:1/2;top:0;height:100%", "2,0 20x110", "2,0 20x100 102,0 20x10", false},
      {250, 0, "", "top:50px;height:100px", "2,50 20x100", "2,50 20x50 102,0 20x50", false},
      {250, 0, "", "top:0;height:100%", "2,0 20x250", "2,0 20x100 102,0 20x100 202,0 20x50", false},
      {250, 0, "", "bottom:0;height:30px", "2,220 20x30", "202,20 20x30", false},
  };
  for (const auto & k : rows) {
    const std::string box = std::string("<div id=a style='position:absolute;width:20px;") + k.box + "'></div>";
    const std::string set = std::string("<fieldset style='position:relative;margin:0;padding:0;border:0;") + k.fieldset + "'><legend>" + high(k.legend) + (k.below ? "" : box) +
        "</legend>" + (k.content ? high(k.content) : "") + (k.below ? box : "") + "</fieldset>";
    EXPECT_EQ(places("<div style='width:100px'>" + set + "</div>", "a"), k.whole) << set;
    EXPECT_EQ(places(cols("columns:3;height:100px", set), "a"), k.broken) << set;
  }
  // One in a positioned box there too.
  EXPECT_EQ(places("<fieldset style='transform:translateX(0);width:100px;margin:0;padding:0;border:0'><legend>" + high(60) +
                       "<div style='position:absolute;top:5px'><div id=a style='position:fixed;top:0;height:100%;width:9px;left:0'></div></div></legend>" + high(50) + "</fieldset>", "a"),
      "0,0 9x110");
}

// `overflow` is the table wrapper's too, which cuts the positioned boxes it contains, so none goes on after it.
TEST(Multicol, ATableThatClipsEndsWhatItContains) {
  const std::string box = "<div id=a style='position:absolute;width:20px;height:300px'></div>";
  const struct {
    const char * style, * inner, * want;
  } rows[] = {
      {"", "", "0,0 20x100 100,0 20x100 200,0 20x100"},
      {"overflow:clip", "", "0,0 20x100 100,0 20x200"},
      {"contain:paint", "", "0,0 20x100 100,0 20x200"},
      {"overflow-x:clip", "", "0,0 20x100 100,0 20x100 200,0 20x100"},
      {"overflow:clip", "<div style='display:table-caption;height:20px'></div>", "0,20 20x80 100,0 20x100 200,0 20x120"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(cols("columns:3;height:100px", std::string("<div style='display:table;position:relative;width:100%;height:200px;") + k.style + "'>" + k.inner + box + "</div>"), "a"),
        k.want)
        << k.style << k.inner;
  }
}

// Where a box that clips ends, nothing in it is divided and no break is forced. Both browsers for a `height`, and Chromium for the rest
// (probes ce1 to ce3), but for where it reports the boxes after the first one.
TEST(Multicol, WhatABoxClipsAfterItsEndIsNotDivided) {
  const std::string blocks = high(40) + high(40) + "<div id=a style='height:40px'></div>";
  const auto a = [](const std::string & style, const std::string & inner = "") { return "<div id=a style='" + style + "'>" + inner + "</div>"; };
  const struct {
    std::string style, inner, want;
    const char * b;
    int before = 0;
  } rows[] = {
      {"height:50px", a("height:250px"), "0,0 100x250", "0,0 100x50"},
      {"height:150px", a("height:350px"), "0,0 100x100 100,0 100x250", "0,0 100x100 100,0 100x50"},
      {"height:50px;overflow:visible", a("height:250px"), "0,0 100x100 100,0 100x100 200,0 100x50", "0,0 100x50 100,0 100x0 200,0 100x0"},
      {"height:50px;overflow:visible clip", a("height:250px"), "0,0 100x250", "0,0 100x50"},
      {"height:50px;overflow:clip visible", a("height:250px"), "0,0 100x100 100,0 100x100 200,0 100x50", "0,0 100x50 100,0 100x0 200,0 100x0"},
      {"height:50px;overflow:visible;contain:paint", a("height:250px"), "0,0 100x250", "0,0 100x50"},
      {"height:50px", blocks, "0,80 100x40", "0,0 100x50"},
      {"height:50px", high(70) + a("height:30px;break-before:column"), "0,70 100x30", "0,0 100x50"},
      {"height:50px", high(30) + a("height:90px;break-inside:avoid"), "0,30 100x90", "0,0 100x50"},
      {"height:50px", a("height:250px;width:20px;float:left"), "0,0 20x250", "0,0 100x50"},
      {"height:50px;position:relative", a("height:250px;width:20px;position:absolute;top:20px"), "0,20 20x250", "0,0 100x50"},
      {"height:50px", "<div style='display:flex'>" + a("height:250px;width:20px") + "</div>", "0,0 20x250", "0,0 100x50"},
      {"height:50px;display:flex;flex-direction:column", a("height:250px;flex:none"), "0,0 100x250", "0,0 100x50"},
      {"height:50px;display:grid", a("height:250px"), "0,0 100x250", "0,0 100x50"},
      {"height:50px;display:flex;flex-direction:column", "<div style='height:20px;flex:none'></div>" + a("height:20px;flex:none;break-before:column"), "0,20 100x20", "0,0 100x50"},
      {"height:50px", "<div style='columns:2;column-gap:0;column-fill:auto'>" + a("height:250px") + "</div>", "0,0 50x250", "0,0 100x50"},
      {"height:50px;padding-bottom:30px", a("height:250px"), "0,0 100x250", "0,0 100x80"},
      {"height:130px;padding:10px 0;box-decoration-break:clone", a("height:350px"), "0,10 100x80 100,10 100x270", "0,0 100x100 100,0 100x70"},
      {"max-height:50px", a("height:250px"), "0,0 100x250", "0,0 100x50"},
      {"height:150px;position:relative", a("height:400px;width:20px;position:absolute;top:60px"), "0,60 20x40 100,0 20x360", "0,0 100x100 100,0 100x50"},
      {"position:relative", a("height:400px;width:20px;position:absolute") + high(150), "0,0 20x100 100,0 20x300", "0,0 100x100 100,0 100x50"},
      // It is where its content's margin takes it, and is found to fit there, or not to.
      {"height:50px;margin-top:10px", a("height:250px;margin-top:15px"), "0,45 100x250", "0,45 100x50", 30},
      {"height:50px;margin-top:10px", a("height:250px;margin-top:25px"), "0,65 100x35 100,0 100x215", "0,65 100x35 100,0 100x15", 40},
      // It is as high as what is in it, of which something goes on.
      {"", "<div style='height:50px'>" + a("height:250px") + "</div>", "0,0 100x250", "0,0 100x50"},
      {"", "<div style='height:50px'>" + a("height:250px") + "</div>" + high(30), "0,0 100x250", "0,0 100x80"},
      {"", "<div style='height:150px'>" + a("height:350px") + "</div>", "0,0 100x100 100,0 100x250", "0,0 100x100 100,0 100x50"},
      {"", "<div style='height:300px'>" + high(300) + a("height:200px") + "</div>", "200,100 100x200", "0,0 100x100 100,0 100x100 200,0 100x100"},
      {"", "<div style='display:flex;flex-direction:column;height:300px'>" + a("height:500px;flex-shrink:0") + "</div>",
          "0,0 100x100 100,0 100x100 200,0 100x300", "0,0 100x100 100,0 100x100 200,0 100x100"},
      {"", high(50) + a("height:250px;width:20px;float:left"), "0,50 20x250", "0,0 100x50"},
      {"min-height:50px", "<div style='height:20px'>" + a("height:250px") + "</div>", "0,0 100x250", "0,0 100x50"},
  };
  for (const auto & k : rows) {
    const std::string doc = cols("columns:4;width:400px;height:100px", (k.before ? high(k.before) : "") + "<div id=b style='overflow:clip;" + k.style + "'>" + k.inner + "</div>" + high(5));
    EXPECT_EQ(places(doc, "a"), k.want) << k.style << " " << k.inner;
    EXPECT_EQ(places(doc, "b"), k.b) << k.style << " " << k.inner;
  }
  // Nor is a break forced for the columns around these.
  EXPECT_EQ(places(cols("columns:4;width:400px;height:100px", "<div class=m style='width:auto;columns:2;height:80px'><div style='overflow:clip;height:50px'>" + high(20) +
                a("height:20px;break-before:column") + "</div></div>"), "a"), "0,20 50x20");
  // Balanced columns need no room for it.
  EXPECT_EQ(places(cols("columns:4;width:400px;column-fill:balance", "<div style='overflow:clip;height:50px'>" + a("height:250px;break-inside:avoid") + "</div>" + high(150)), "a"),
      "0,0 100x250");
  EXPECT_EQ(places(cols("columns:4;width:400px;column-fill:balance", "<div style='overflow:clip;height:50px'>" + a("height:250px;break-inside:avoid") + "</div>" + high(150, "c")), "c"),
      "100,0 100x50 200,0 100x50 300,0 100x50");
}

// An outside marker stands beside the first line of its item, in whichever column that is.
TEST(Multicol, AMarkerGoesWithTheFirstLine) {
  for (const int before : {80, 60}) {
    const Page p(cols("columns:3;height:100px", high(before) + "<div id=a style='display:list-item;list-style:decimal outside'>" + high(10) + "<div>X</div></div>"), kBase);
    const RecycledContext cx(p);
    const Laid l(cx, viewport());
    ASSERT_EQ(l.result, GLAY_OK) << l.field;
    std::string found;
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(l.r)};
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      const GLAY_Box * b = glay_fragment_box(f);
      const bool item = b && glay_box_node(b) == p.el("#a") && glay_box_pseudo(b) == GLAY_PSEUDO_NONE;
      size_t markers = 0;
      for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
        const GLAY_Fragment * k = glay_fragment_child(f, i);
        todo.push_back(k);
        markers += glay_fragment_box(k) && glay_box_pseudo(glay_fragment_box(k)) == GLAY_PSEUDO_MARKER;
      }
      if (item) {
        found += std::to_string(markers);
      }
    }
    EXPECT_EQ(found, before == 80 ? "01" : "1") << before;
  }
}

// "When a forced break occurs there, adjoining margins before the break are truncated" (CSS Fragmentation 3, 5.2): they make no column higher.
TEST(Multicol, AMarginBeforeAForcedBreakIsNoHeight) {
  for (const char * fill : {"auto", "balance"}) {
    EXPECT_EQ(places(cols(std::string("columns:2;column-fill:") + fill, high(20, "", "margin-bottom:30px") + high(10, "", "break-before:column")), "m"), "0,0 300x20") << fill;
  }
}

// CSS Multi-column 1, 8.2: a container in a column goes on in the next one, a row of its columns in each.
TEST(Multicol, AContainerInAColumnGoesOnInTheNext) {
  struct Case {
    const char * outer, * inner;
    int high;
    const char * m2, * d;
  };
  const Case rows[] = {
      {"columns:3;height:100px", "columns:2", 300, "0,0 100x100 100,0 100x100", "0,0 50x100 50,0 50x100 100,0 50x100"},
      // What ends there is shared out.
      {"columns:3;height:100px", "columns:2;column-fill:balance", 300, "0,0 100x100 100,0 100x50", "0,0 50x100 50,0 50x100 100,0 50x50 150,0 50x50"},
      // Its own height ends in the second column: there the rest overflows it to the side.
      {"columns:3;height:100px", "columns:2;height:120px", 300, "0,0 100x100 100,0 100x20", "0,0 50x100 50,0 50x100 100,0 50x20 150,0 50x20 200,0 50x20 250,0 50x20 300,0 50x20"},
      // And so does a max-height that is met.
      {"columns:3;height:100px", "columns:2;max-height:120px", 240, "0,0 100x100 100,0 100x20", "0,0 50x100 50,0 50x100 100,0 50x20 150,0 50x20"},
      // No column is given a height, so there is one, in both.
      {"columns:3", "columns:2", 300, "0,0 100x300", "0,0 50x300"},
      {"columns:3;column-fill:balance", "columns:2;column-fill:balance", 300, "0,0 100x50 100,0 100x50 200,0 100x50",
          "0,0 50x50 50,0 50x50 100,0 50x50 150,0 50x50 200,0 50x50 250,0 50x50"},
  };
  for (const auto & k : rows) {
    const std::string page = cols(k.outer, "<div class=m id=m2 style='width:auto;" + std::string(k.inner) + "'>" + high(k.high, "d") + "</div>");
    EXPECT_EQ(places(page, "m2"), k.m2) << k.outer << " " << k.inner;
    EXPECT_EQ(places(page, "d"), k.d) << k.outer << " " << k.inner;
  }
}

// "Content in the normal flow that appears before the element is automatically balanced across all columns in the immediately preceding
// multi-column line before the element appears."
TEST(Multicol, ASpannerEndsARowOfColumns) {
  const std::string s = high(20, "s", "column-span:all"), a = high(60, "a"), b = high(60, "b");
  const struct {
    std::string style, inner, a, s, b;
  } rows[] = {
      {"columns:2", a + s + b, "0,0 150x30 150,0 150x30", "0,30 300x20", "0,50 150x60"},
      {"columns:2;column-fill:balance", a + s + b, "0,0 150x30 150,0 150x30", "0,30 300x20", "0,50 150x30 150,50 150x30"},
      {"columns:2", s + a, "0,20 150x60", "0,0 300x20", ""},
      // The box around it is in both rows, and its own height is what the two take.
      {"columns:2", "<div id=b>" + a + s + high(60) + "</div>", "0,0 150x30 150,0 150x30", "0,30 300x20", "0,0 150x30 150,0 150x30 0,50 150x60"},
      // Its margins adjoin nothing in the columns.
      {"columns:2", high(60, "a", "margin-bottom:10px") + high(20, "s", "column-span:all;margin:10px 0") + b, "0,0 150x35 150,0 150x25", "0,45 300x20", "0,75 150x60"},
      // The columns under it have what is left of the container's height.
      {"columns:2;height:100px", a + s + b, "0,0 150x30 150,0 150x30", "0,30 300x20", "0,50 150x50 150,50 150x10"},
      // It spans nothing out of the columns' own formatting context, or as a float.
      {"columns:2", "<div style='display:flow-root'>" + s + "</div>" + a, "0,20 150x60", "0,0 150x20", ""},
      {"columns:2;height:80px", "<div style='display:flow-root'>" + high(100, "a") + s + "</div>", "0,0 150x80 150,0 150x20", "150,20 150x20", ""},
      {"columns:2", "<div id=a style='float:left'>" + high(20, "s", "column-span:all;width:40px") + "</div>", "0,0 40x20", "0,0 40x20", ""},
      // What no break divides overflows the row, which is no higher than the container.
      {"columns:2;height:40px", high(60, "a", "contain:size") + s, "0,0 150x60", "0,40 300x20", ""},
      {"columns:2", high(20, "s", "column-span:all;float:left;width:30px") + a, "0,0 150x60", "0,0 30x20", ""},
      {"columns:2", "<div style='transform:translateX(0)'>" + s + "</div>" + a, "0,20 150x60", "0,0 150x20", ""},
      // What comes after a box that has ended above it is under it.
      {"columns:2", "<div style='max-height:40px'>" + high(60) + s + a + "</div>" + b, "0,50 150x60", "0,30 300x20", "0,50 150x60"},
  };
  for (const auto & k : rows) {
    const std::string page = cols(k.style, k.inner);
    EXPECT_EQ(places(page, "a"), k.a) << k.style << " " << k.inner;
    EXPECT_EQ(places(page, "s"), k.s) << k.style << " " << k.inner;
    EXPECT_EQ(places(page, "b"), k.b) << k.style << " " << k.inner;
  }
}

// A container of a set height whose rows leave little or nothing of it: the
// text gives the columns after the spanner what is left, and lets no column
// take nothing for ever. Each holds one pixel, as in Chromium and in Firefox,
// and the columns that do not fit stand beside the others.
TEST(Multicol, ColumnsWithNoHeightLeftHoldAPixelEach) {
  const auto pixels = [](int y) {
    std::string out;
    for (int i = 0; i < 60; i++) {
      out += (i ? " " : "") + std::to_string(150 * i) + "," + std::to_string(y) + " 150x1";
    }
    return out;
  };
  const struct {
    std::string style;
    int before, span;
    std::string a, s;
    int y;
  } rows[] = {
      {"", 300, 20, "0,0 150x100 150,0 150x100 300,0 150x100", "0,100 300x20", 120},
      {";column-fill:balance", 300, 20, "0,0 150x100 150,0 150x100 300,0 150x100", "0,100 300x20", 120},
      // Five pixels are left, and the spanner is not divided for them.
      {"", 190, 20, "0,0 150x95 150,0 150x95", "0,95 300x20", 115},
      {"", 60, 120, "0,0 150x30 150,0 150x30", "0,30 300x120", 150},
  };
  for (const auto & k : rows) {
    const std::string page = cols("columns:2;height:100px" + k.style, high(k.before, "a") + high(k.span, "s", "column-span:all") + high(60, "b"));
    EXPECT_EQ(places(page, "a"), k.a) << k.before << " " << k.span;
    EXPECT_EQ(places(page, "s"), k.s) << k.before << " " << k.span;
    EXPECT_EQ(places(page, "b"), pixels(k.y)) << k.before << " " << k.span;
  }
}

// Three containers, one in another, and none with a height: the text balances
// each, so that eight columns share the content, as in Chromium. (Firefox makes
// the outer one a pixel high, and three hundred columns beside each other.)
TEST(Multicol, ThreeContainersWithNoHeightAreBalancedTogether) {
  const std::string in = "<div class=m style='width:auto;columns:2;column-fill:balance'>";
  const std::string page = cols("columns:2;column-fill:balance", in + in + high(320, "a") + "</div></div>");
  EXPECT_EQ(places(page, "a"), "0,0 37.5x40 37.5,0 37.5x40 75,0 37.5x40 112.5,0 37.5x40 150,0 37.5x40 187.5,0 37.5x40 225,0 37.5x40 262.5,0 37.5x40");
}

// What overflows a box that spans the columns goes on in the outer columns, beside all that follows the box; both browsers.
// "When an unforced break occurs before or after a block-level box, any margins adjoining the break are truncated to zero" (CSS Fragmentation 3,
// 5.2): under a row of columns that goes on from the outer column before, the spanner's margin adjoins none; where nothing is left for a row it does.
TEST(Multicol, ASpannerKeepsItsMarginUnderAResumedRow) {
  const struct {
    int above;
    const char * s, * b;
  } rows[] = {{260, "150,40 150x20", "150,70 75x10 225,70 75x10"}, {200, "150,0 150x20", "150,30 75x10 225,30 75x10"}};
  for (const auto & k : rows) {
    const std::string page = cols("columns:2;height:100px", "<div style='columns:2;column-gap:0'>" + high(k.above) + high(20, "s", "column-span:all;margin:10px 0") + high(20, "b") + "</div>");
    EXPECT_EQ(places(page, "s"), k.s) << k.above;
    EXPECT_EQ(places(page, "b"), k.b) << k.above;
  }
}

TEST(Multicol, WhatOverflowsASpannerGoesOnInTheNextColumn) {
  const std::string span = "column-span:all", in = "<div id=m class=m style='width:auto;columns:2'>";
  const auto tall = [&](int h, const std::string & id, const std::string & inner) {
    return "<div id=" + id + " style='column-span:all;height:" + std::to_string(h) + "px'>" + inner + "</div>";
  };
  const std::string one = cols("columns:2;height:100px", in + tall(50, "s", high(50) + high(50) + high(100, "c")) + high(10, "t", span) + high(80, "e") + "</div>");
  EXPECT_EQ(places(one, "s"), "0,0 150x50 150,0 150x0");
  EXPECT_EQ(places(one, "c"), "150,0 150x100");
  EXPECT_EQ(places(one, "t"), "0,50 150x10");
  // Of two that do, and one still to come.
  const std::string two = cols("columns:4;height:100px", in + tall(10, "s", high(10) + high(360, "b") + high(30, "c")) +
      tall(100, "t", high(100) + high(240, "f") + high(20, "g")) + high(240, "u", span) + "</div>");
  EXPECT_EQ(places(two, "s"), "0,0 75x10 75,0 75x0 150,0 75x0 225,0 75x0");
  EXPECT_EQ(places(two, "b"), "0,10 75x90 75,0 75x100 150,0 75x100 225,0 75x70");
  EXPECT_EQ(places(two, "c"), "225,70 75x30");
  EXPECT_EQ(places(two, "t"), "0,10 75x90 75,0 75x10 150,0 75x0 225,0 75x0");
  EXPECT_EQ(places(two, "f"), "75,10 75x90 150,0 75x100 225,0 75x50");
  EXPECT_EQ(places(two, "g"), "225,50 75x20");
}

// Nothing that follows a box that spans the columns is before it: not where that is in a box that has ended above it either.
TEST(Multicol, WhatFollowsASpannerIsAfterItWhereverItsBoxEnds) {
  const std::string page = cols("columns:2;column-fill:balance", "<div style='height:0'>" + high(60, "a") + high(50, "s", "column-span:all") + "</div>" + high(40, "q"));
  EXPECT_EQ(places(page, "a"), "0,0 150x30 150,0 150x30");
  EXPECT_EQ(places(page, "s"), "0,30 300x50");
  EXPECT_EQ(places(page, "q"), "0,80 150x20 150,80 150x20");
}

// `contain: inline-size` leaves out of the container's sizes what spans its columns too.
TEST(Multicol, AContainedContainerIsNoWiderForASpanner) {
  const std::string in = high(200, "a", "width:25px") + high(50, "s", "column-span:all;width:400px");
  EXPECT_EQ(places(cols("columns:4;contain:inline-size;width:fit-content;border:solid;border-width:0 50px;column-fill:balance", in), "m"), "0,0 100x100");
  EXPECT_EQ(places(cols("columns:4;width:fit-content;border:solid;border-width:0 50px;column-fill:balance", in), "m"), "0,0 500x100");
}

// An inline box that contains fixed-position boxes keeps a block in it from spanning, as a block does.
TEST(Multicol, AnInlineBoxWithAFilterHoldsNoSpanner) {
  EXPECT_EQ(places(cols("columns:3;height:100px", "<span style='filter:grayscale(1)'>" + high(50, "s", "column-span:all") + "</span>"), "s"), "0,0 100x50");
  EXPECT_EQ(places(cols("columns:3;height:100px", "<span style='filter:grayscale(1)'><i><div>" + high(50, "s", "column-span:all") + "</div></i></span>"), "s"), "0,0 100x50");
  EXPECT_EQ(places(cols("columns:3;height:100px", "<span style='color:red'>" + high(50, "s", "column-span:all") + "</span>"), "s"), "0,0 300x50");
  EXPECT_EQ(places(cols("columns:3;height:100px;filter:grayscale(1)", "<span>" + high(50, "s", "column-span:all") + "</span>"), "s"), "0,0 300x50");
}

// Columns are as high as what is in them, what overflows a box that has ended with it (both browsers in the first fragment, and Chromium in those
// after it), and no higher than the outer column for a box that no break divides (Chromium).
TEST(Multicol, ARowIsAsHighAsWhatIsInItsColumns) {
  const auto page = [](const std::string & outer, const std::string & inner, const std::string & style = "") {
    return cols("columns:3;width:300px;height:" + outer, "<div id=i class=m style='width:auto;columns:2;" + style + "'>" + inner + "</div><div id=q style='height:10px'></div>");
  };
  const auto over = [](int h, int o) { return "<div style='height:" + std::to_string(h) + "px'>" + high(o, "a") + "</div>"; };
  EXPECT_EQ(places(cols("columns:2", over(30, 60)), "m"), "0,0 300x60");
  EXPECT_EQ(places(page("100px", over(30, 60)), "q"), "0,60 100x10");
  EXPECT_EQ(places(page("100px", over(150, 270)), "i"), "0,0 100x100 100,0 100x70");
  EXPECT_EQ(places(page("100px", over(200, 250)), "i"), "0,0 100x100 100,0 100x50");
  EXPECT_EQ(places(page("100px", over(200, 250)), "q"), "100,50 100x10");
  EXPECT_EQ(places(page("100px", over(200, 250), "column-fill:balance"), "i"), "0,0 100x100 100,0 100x25");
  // A margin above what spans the columns is not shared out among them.
  EXPECT_EQ(places(cols("columns:2", "<div style='margin:20px 0'>" + high(20, "s", "column-span:all") + high(60, "b") + "</div>"), "s"), "0,20 300x20");
  const std::string whole = "<div id=a style='height:100px;contain:size'></div>";
  EXPECT_EQ(places(page("90px", whole), "i"), "0,0 100x90");
  EXPECT_EQ(places(page("90px", whole), "a"), "0,0 50x100");
  EXPECT_EQ(places(page("90px", whole, "column-fill:balance"), "i"), "0,0 100x90");
  EXPECT_EQ(places(page("90px", whole), "q"), "100,0 100x10");
}

// A row of columns in what is left of an outer one breaks against a rule rather than leave it for a break that is avoided too, and goes on
// there up to what has no room; Chromium.
TEST(Multicol, ARowStaysWhereTheBreakBeforeItIsNoBetter) {
  const std::string out = "columns:2;width:100px;height:", in = "<div id=i class=m style='width:auto;break-before:avoid;columns:";
  // Two lines each in a column of its own, against `orphans`, rather than a break before the container.
  std::string page = cols(out + "140px", high(50) + in + "2;line-height:50px;orphans:2;widows:2'><span id=p>X</span><br><span id=q>X</span></div>" + high(100, "e"));
  EXPECT_EQ(places(page, "i"), "0,50 50x90");
  EXPECT_EQ(places(page, "e"), "50,0 50x100");
  // `break-inside: avoid` in it is as bad as the break before it, and comes later.
  page = cols(out + "100px", high(70, "", "contain:size") + in + "5'>" + high(60, "b", "break-inside:avoid") + "</div>" + high(100, "e"));
  EXPECT_EQ(places(page, "b"), "0,70 10x30 10,70 10x30");
  EXPECT_EQ(places(page, "e"), "50,0 50x100");
  // With that break in the row, one against `orphans` between two lines does not end it, and in a row without it does.
  const std::string lines = "<div style='font-size:0;line-height:0;orphans:2;widows:2'><div id=p style='display:inline-block;vertical-align:top;width:5px;height:30px'></div><br><div id=q style='display:inline-block;vertical-align:top;width:5px;height:30px'></div></div>";
  page = cols(out + "100px", high(70, "", "contain:size") + in + "5'>" + high(60, "b", "break-inside:avoid") + lines + "</div>" + high(100, "e"));
  EXPECT_EQ(places(page, "p"), "20,70 5x30");
  EXPECT_EQ(places(page, "q"), "30,70 5x30");
  page = cols(out + "100px", high(70, "", "contain:size") + in + "5'>" + high(60, "b") + lines + "</div>");
  EXPECT_EQ(places(page, "b"), "0,70 10x30 10,70 10x30");
  EXPECT_EQ(places(page, "p"), "50,0 5x30");
  // The second line has no room beside the first, which has.
  page = cols("columns:1;width:50px;height:100px", high(5) + "<div id=i class=m style='columns:2;width:11px'>X<div style='display:inline-block;width:50px;height:100px'></div></div>");
  EXPECT_EQ(places(page, "i"), "0,5 11x95 50,0 11x100");
}

// What has no room in a row of nested columns, and would have more in the next outer column, goes there alone: what is beside it goes on in the
// columns that are left (Chromium). There are five columns of 50px, 10px wide, and after those five of 100px from 50px on.
TEST(Multicol, WhatHasNoRoomInARowLeavesTheRestOfItToWhatIsBesideIt) {
  const auto page = [](const std::string & inner) {
    return cols("columns:2;width:100px;height:100px", high(50) + "<div id=n class=m style='width:auto;columns:5'>" + inner + "</div>");
  };
  const std::string a = high(50, "a"), whole = "contain:size;", f = high(100, "f", "float:left;width:100%");
  const auto box = [](const std::string & style, const std::string & inner) { return "<div id=b style='" + style + "'>" + inner + "</div>"; };
  const auto line = [](const std::string & id) { return "<div id=" + id + " style='display:inline-block;vertical-align:top;width:5px;height:30px'></div><br>"; };
  const std::string tall = "<div id=g style='display:inline-block;vertical-align:top;width:5px;height:80px'></div>";
  const auto cells = [](const std::string & one, const std::string & two) {
    const std::string cell = "<div style='display:table-cell'>";
    return "<div style='display:table;width:100%;table-layout:fixed'><div style='display:table-row'>" + cell + one + "</div>" + cell + two + "</div></div></div>";
  };
  const struct {
    std::string inner, id, at;
  } rows[] = {
      {a + f + high(100, "g", whole), "f", "10,50 10x50 20,50 10x50"},
      {a + f + high(100, "g", whole), "g", "50,0 10x100"},
      // Past the row too.
      {a + high(400, "f", "float:left;width:100%") + high(100, "g", whole), "f", "10,50 10x50 20,50 10x50 30,50 10x50 40,50 10x50 50,0 10x100 60,0 10x100"},
      // The box around it has nothing for the columns that are left, and is in them.
      {box("", a + high(100, "g", whole)), "b", "0,50 10x50 10,50 10x50 20,50 10x50 30,50 10x50 40,50 10x50 50,0 10x100"},
      // One that begins with it goes along.
      {a + f + box("", high(100, "g", whole)), "b", "50,0 10x100"},
      {a + f + high(80, "g", "break-inside:avoid"), "f", "10,50 10x50 20,50 10x50"},
      {a + f + high(80, "g", "break-inside:avoid"), "g", "50,0 10x80"},
      {a + f + high(30, "g", whole + "break-after:avoid") + high(30, "h", whole), "f", "10,50 10x50 20,50 10x50"},
      {a + f + high(30, "g", whole + "break-after:avoid") + high(30, "h", whole), "g", "50,0 10x30"},
      // Lines that may not part, in a box that has begun.
      {box("font-size:0;line-height:0;orphans:2;widows:2", a + line("g") + line("h")), "b", "0,50 10x50 10,50 10x50 20,50 10x50 30,50 10x50 40,50 10x50 50,0 10x60"},
      // The items of a flex line go each by itself, where the line has nothing before it in a container that has begun.
      {"<div style='display:flex;flex-wrap:wrap'>" + high(50, "a", "width:100%") + high(100, "g", "width:50%;break-inside:avoid") + high(300, "h", "width:50%") + "</div>", "g", "50,0 5x100"},
      {"<div style='display:flex;flex-wrap:wrap'>" + high(50, "a", "width:100%") + high(100, "g", "width:50%;break-inside:avoid") + high(300, "h", "width:50%") + "</div>", "h",
          "15,50 5x50 25,50 5x50 35,50 5x50 45,50 5x50 55,0 5x100"},
      {"<div style='display:flex;flex-wrap:wrap'>" + high(50, "a", "width:100%") + high(100, "g", "width:50%;contain:size") + high(300, "h", "width:50%") + "</div>", "h",
          "15,50 5x50 25,50 5x50 35,50 5x50 45,50 5x50 55,0 5x100"},
      // With an undivided float, or a later row of a grid, all of the container goes (both browsers); under a box that spans the columns, the row.
      {a + high(100, "g", whole + "float:left;width:100%") + high(200, "h"), "n", "50,0 50x100"},
      {a + high(100, "g", whole + "float:left;width:100%") + high(200, "h"), "g", "60,0 10x100"},
      {a + "<div style='float:left;width:100%'>" + high(100, "g", whole) + "</div>" + high(200, "h"), "g", "60,0 10x100"},
      {box("display:grid", a + high(100, "g", whole)), "n", "50,0 50x100"},
      {box("display:grid", a + high(100, "g", whole)), "g", "60,0 10x100"},
      {a + box("display:grid", high(100, "g", whole)), "n", "0,50 50x50 50,0 50x100"},
      {a + high(100, "g", "break-inside:avoid;float:left;width:100%") + high(200, "h"), "g", "60,0 10x100"},
      {box("display:grid", a + high(100, "g", "break-inside:avoid")), "g", "60,0 10x100"},
      // What begins with an item that has no room, and a line that is alone in its box.
      {a + "<div id=b style='display:flex'>" + high(200, "h", "width:50%") + high(100, "g", whole + "width:50%") + "</div>" + high(50, "e"), "b", "50,0 10x100 60,0 10x100"},
      {a + "<div id=b style='display:flex'>" + high(200, "h", "width:50%") + high(100, "g", whole + "width:50%") + "</div>" + high(50, "e"), "e", "70,0 10x50"},
      {a + f + box("font-size:0;line-height:0", tall), "g", "50,0 5x80"},
      {a + f + box("font-size:0;line-height:0", tall), "b", "10,50 10x50 20,50 10x50 30,50 10x50 40,50 10x50 50,0 10x80"},
      // A cell that goes on, a float that does and a flow root: what is in each goes on by itself.
      {cells(a + high(100, "g", whole), high(400, "h")), "g", "50,0 5x100"},
      {cells(a + high(100, "g", whole), high(400, "h")), "h", "5,50 5x50 15,50 5x50 25,50 5x50 35,50 5x50 45,50 5x50 55,0 5x100 65,0 5x50"},
      {cells(a + high(80, "g", "break-inside:avoid"), high(400, "h")), "g", "50,0 5x80"},
      {cells(a + high(80, "g", "break-inside:avoid"), high(400, "h")), "h", "5,50 5x50 15,50 5x50 25,50 5x50 35,50 5x50 45,50 5x50 55,0 5x100 65,0 5x50"},
      {"<div style='float:left;width:100%'>" + a + high(100, "g", whole) + "</div>" + high(400, "h"), "h", "0,50 10x50 10,50 10x50 20,50 10x50 30,50 10x50 40,50 10x50 50,0 10x100 60,0 10x50"},
      {"<div style='float:left;width:100%'>" + a + high(100, "g", whole) + "</div>" + high(400, "h"), "g", "50,0 10x100"},
      // An item that goes on, and a table that begins with what has no room.
      {"<div style='display:flex'><div id=b style='width:100%'>" + a + f + high(100, "g", whole) + "</div></div>" + high(50, "h"), "f", "10,50 10x50 20,50 10x50"},
      {"<div style='display:flex'><div id=b style='width:100%'>" + a + f + high(100, "g", whole) + "</div></div>" + high(50, "h"), "b",
          "0,50 10x50 10,50 10x50 20,50 10x50 30,50 10x50 40,50 10x50 50,0 10x100"},
      {a + f + "<div id=b style='display:table;width:100%'>" + high(100, "g", whole) + "</div>" + high(50, "h"), "g", "50,0 10x100"},
      {a + f + "<div id=b style='display:table;width:100%'>" + high(100, "g", whole) + "</div>" + high(50, "h"), "h", "60,0 10x50"},
      // A positioned box has its place, and overflows the column there.
      {box("position:relative", a + "<div id=e style='position:absolute;top:50px;width:100%'>" + high(100, "", whole) + "</div>" + f + high(100, "g", whole)), "e", "10,50 10x100"},
      // What overflows a float is of it, so all of the container goes.
      {a + "<div id=b style='float:left;width:100%;height:10px'>" + high(100, "g", whole) + "</div>" + high(50, "h"), "n", "50,0 50x100"},
      // Too few `widows` alone are borne (both browsers).
      {a + "<div id=b style='orphans:2;widows:2'>X<br>X<br>X</div>", "b", "10,50 10x50 20,50 10x20"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(page(k.inner), k.id), k.at) << k.id << " " << k.inner;
  }
  const std::string under = cols("columns:2;width:100px;height:100px", "<div id=n class=m style='width:auto;columns:5'>" + high(10, "s", "column-span:all") + high(40, "a") +
          high(100, "g", whole + "float:left;width:100%") + high(50, "h") + "</div>");
  EXPECT_EQ(places(under, "a"), "50,0 10x40");
  EXPECT_EQ(places(under, "g"), "60,0 10x100");
}

// The header and the footer of a table are repeated in all the columns it is in or in none, by the first (Chromium): the rows have what is left.
TEST(Multicol, ColumnsOfSeveralHeightsRepeatAHeaderByTheFirst) {
  const std::string table = "<div id=m class=m style='columns:1;width:auto;height:250px'><div style='display:table'><div style='display:table-header-group;break-inside:avoid'>" +
      high(20) + "</div><div style='display:table-footer-group;break-inside:avoid'>" + high(20) + "</div>" + high(130, "r", "width:20px") + "</div></div>";
  EXPECT_EQ(places(cols("columns:3;height:100px", table), "r"), "0,20 20x60 100,20 20x60 200,20 20x10");
  EXPECT_EQ(places(cols("columns:3;height:100px", high(50) + table), "r"), "0,70 20x30 100,0 20x100");
}

// Each row begins where the one above ended: none looks at those again.
TEST(Multicol, ManySpannersCostNoMoreThanTheirNumber) {
  for (const bool nested : {false, true}) {
    size_t before = 0;
    for (const int count : {40, 80, 160}) {
      std::string inner;
      for (int i = 0; i < count; i++) {
        inner += high(17) + high(5, "", "column-span:all");
      }
      inner = nested ? "<div>" + inner + "</div>" : inner;
      Counter c;
      size_t cost = 0;
      {
        const Page p(cols("columns:3", inner), kBase);
        const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &c.a);
        const size_t made = c.count;
        const Laid l(cx, viewport());
        ASSERT_EQ(l.result, GLAY_OK) << l.field;
        cost = c.count - made;
      }
      EXPECT_EQ(c.live, 0u);
      if (before) {
        EXPECT_LE(cost, before * 5 / 2) << count << " " << nested << ", " << before << " before";
      }
      before = cost;
    }
  }
}

// CSS Multi-column 2, `column-height` and `column-wrap`: rows of columns under each other, on a grid from the content's start.
TEST(Multicol, ColumnsWrapIntoRowsOfASetHeight) {
  const auto s = [](int h, const std::string & style = "") { return high(h, "s", "column-span:all;" + style); };
  const struct {
    std::string style, inner, m, a, s;
  } rows[] = {
      // Every full row is filled, and the last one balanced.
      {"column-height:20px", high(50, "a"), "0,0 300x50", "0,0 150x20 150,0 150x20 0,30 150x5 150,30 150x5", ""},
      {"column-height:20px;column-fill:auto", high(50, "a"), "0,0 300x50", "0,0 150x20 150,0 150x20 0,30 150x10", ""},
      {"column-height:20px", "", "0,0 300x20", "", ""},
      {"column-height:20px;column-wrap:nowrap;column-fill:auto", high(50, "a"), "0,0 300x20", "0,0 150x20 150,0 150x20 300,0 150x10", ""},
      {"column-height:0", high(3, "a"), "0,0 300x10", "0,0 150x1 150,0 150x1 0,10 150x1", ""},
      // The container's own height is no limit of them, and with `wrap` alone it is theirs.
      {"column-height:20px;height:30px;column-fill:auto", high(50, "a"), "0,0 300x30", "0,0 150x20 150,0 150x20 0,30 150x10", ""},
      {"column-wrap:wrap;height:20px;column-fill:auto", high(50, "a"), "0,0 300x20", "0,0 150x20 150,0 150x20 0,30 150x10", ""},
      {"column-wrap:wrap;max-height:20px;column-fill:auto", high(50, "a"), "0,0 300x20", "0,0 150x20 150,0 150x20 0,30 150x10", ""},
      // Without a height a forced break past the count begins a row.
      {"column-wrap:wrap", high(5) + high(7, "", "break-before:column") + high(6, "a", "break-before:column"), "0,0 300x20", "0,17 150x3 150,17 150x3", ""},
      // What spans the columns takes part of a row,
      {"column-height:40px;column-fill:auto", high(20) + s(10) + high(70, "a"), "0,0 300x90", "0,20 150x20 150,20 150x20 0,50 150x30", "0,10 300x10"},
      // and what does not fit under what is above it begins the next, but for one that is at a row's start.
      {"column-height:40px;column-fill:auto", high(40) + s(25) + high(20, "a"), "0,0 300x90", "0,75 150x15 150,75 150x5", "0,50 300x25"},
      {"column-height:20px;column-fill:auto", s(25) + high(20, "a"), "0,0 300x50", "0,30 150x20", "0,0 300x25"},
      {"column-height:20px;column-fill:auto", high(20) + s(5) + s(5, "margin-top:6px"), "0,0 300x50", "", "0,10 300x5"},
      {"column-height:20px", s(25), "0,0 300x20", "", "0,0 300x25"}, // (its end is in the gap)
      {"column-height:20px", s(30), "0,0 300x30", "", "0,0 300x30"},
  };
  for (const auto & k : rows) {
    const std::string page = cols("columns:2;row-gap:10px;column-fill:balance;" + k.style, k.inner);
    EXPECT_EQ(places(page, "m"), k.m) << k.style << " " << k.inner;
    EXPECT_EQ(places(page, "a"), k.a) << k.style << " " << k.inner;
    EXPECT_EQ(places(page, "s"), k.s) << k.style << " " << k.inner;
  }
}

// In a column of a context around: the first row is divided there, and one under another goes on in the next with a grid that begins at its top.
TEST(Multicol, RowsOfASetHeightInAColumn) {
  const struct {
    std::string inner;
    int before, high;
    const char * m2, * d;
  } rows[] = {
      {"column-height:30px", 0, 300, "0,0 100x100 100,0 100x100 200,0 100x30", "0,0 50x30 50,0 50x30 0,40 50x30 50,40 50x30 100,0 50x30 150,0 50x30 100,40 50x30 150,40 50x30 200,0 50x30 250,0 50x30"},
      {"column-height:150px", 0, 220, "0,0 100x100 100,0 100x50", "0,0 50x100 50,0 50x100 100,0 50x20"},
      {"column-height:30px", 80, 100, "0,80 100x20 100,0 100x50", "0,80 50x20 50,80 50x20 100,0 50x10 150,0 50x10 100,20 50x30 150,20 50x10"},
      // The gap ends with the column it begins in.
      {"column-height:30px", 65, 100, "0,65 100x35 100,0 100x30", "0,65 50x30 50,65 50x30 100,0 50x30 150,0 50x10"},
      // The container's height is a row's, also what is left of it.
      {"column-wrap:wrap;height:120px", 0, 240, "0,0 100x100 100,0 100x20", "0,0 50x100 50,0 50x100 100,0 50x20 150,0 50x20"},
      {"column-height:30px;height:120px", 0, 300, "0,0 100x100 100,0 100x20 200,0 100x0", "0,0 50x30 50,0 50x30 0,40 50x30 50,40 50x30 100,0 50x30 150,0 50x30 100,40 50x30 150,40 50x30 200,0 50x30 250,0 50x30"},
  };
  for (const auto & k : rows) {
    const std::string page = cols("columns:3;height:100px", (k.before ? high(k.before) : std::string()) + "<div class=m id=m2 style='width:auto;columns:2;row-gap:10px;" + k.inner +
                                                                "'>" + high(k.high, "d") + "</div>");
    EXPECT_EQ(places(page, "m2"), k.m2) << k.inner << " " << k.before;
    EXPECT_EQ(places(page, "d"), k.d) << k.inner << " " << k.before;
  }
}

// CSS Box Alignment 3, 5.1.2, and CSS Box 4: the rows and what spans them are aligned as one, and their margins at the edges trimmed.
TEST(Multicol, WhatIsInTheColumnsIsAlignedAndTrimmed) {
  const std::string margins = "margin:10px 0;", s = high(20, "s", "column-span:all;" + margins);
  const struct {
    std::string style, inner, m, a, s;
  } rows[] = {
      {"height:100px;align-content:center", high(40, "a"), "0,0 300x100", "0,40 150x20 150,40 150x20", ""},
      {"height:100px;align-content:end", high(20, "a") + high(10, "s", "column-span:all"), "0,0 300x100", "0,80 150x10 150,80 150x10", "0,90 300x10"},
      {"height:100px;align-content:end;column-fill:auto", high(40, "a"), "0,0 300x100", "0,60 150x40", ""},
      {"height:100px;align-content:end", high(300, "a"), "0,0 300x100", "0,0 150x100 150,0 150x100 300,0 150x100", ""},
      {"align-content:center", high(40, "a"), "0,0 300x20", "0,0 150x20 150,0 150x20", ""},
      {"margin-trim:block", high(20, "a", margins), "0,0 300x10", "0,0 150x10 150,0 150x10", ""},
      {"margin-trim:block", s, "0,0 300x20", "", "0,0 300x20"},
      {"margin-trim:block-start", s, "0,0 300x30", "", "0,0 300x20"},
      {"margin-trim:block-end", s, "0,0 300x30", "", "0,10 300x20"},
      {"margin-trim:block", high(40, "a") + s, "0,0 300x50", "0,0 150x20 150,0 150x20", "0,30 300x20"},
      {"margin-trim:block", s + high(40, "a"), "0,0 300x50", "0,30 150x20 150,30 150x20", "0,0 300x20"},
      {"margin-trim:block", "<div>" + s + "</div>", "0,0 300x40", "", "0,10 300x20"},
      // "'max-lines' has no effect when applied to multi-column containers", and nor has what is made of it.
      {"line-clamp:1", high(40, "a"), "0,0 300x20", "0,0 150x20 150,0 150x20", ""},
  };
  for (const auto & k : rows) {
    const std::string page = cols("columns:2;column-fill:balance;" + k.style, k.inner);
    EXPECT_EQ(places(page, "m"), k.m) << k.style << " " << k.inner;
    EXPECT_EQ(places(page, "a"), k.a) << k.style << " " << k.inner;
    EXPECT_EQ(places(page, "s"), k.s) << k.style << " " << k.inner;
  }
}

// A positioned box whose containing block is a table row or a row group that columns divide: the row's pieces end to end, as
// Chromium has it (Firefox does not divide such a table).
TEST(Multicol, APositionedBoxContainedByADividedRowOrRowGroup) {
  const auto table = [](const std::string & rows) {
    return "<div class=m style='columns:5;width:500px;height:100px'><table style='border-spacing:0;width:100px'>" + rows + "</table></div>";
  };
  const auto box = [](const std::string & style) { return "<div id=f style='position:absolute;width:20px;" + style + "'></div>"; };
  const auto row = [](const std::string & inner, const std::string & style = "position:relative") {
    return "<tr style='" + style + "'><td style='padding:0;vertical-align:top'>" + inner + "</td></tr>";
  };
  const auto group = [](const std::string & rows) { return "<tbody style='position:relative'>" + rows + "</tbody>"; };
  const struct {
    std::string body;
    const char * f;
  } rows[] = {
      {table(row(box("top:0;bottom:0") + high(250))), "0,0 20x100 100,0 20x100 200,0 20x50"},
      {table(row(box("top:120px;height:50px") + high(250))), "100,20 20x50"},
      {table(row(box("bottom:0;height:50px") + high(250))), "200,0 20x50"},
      {table(row(high(50), "") + row(box("top:80px;height:50px") + high(150)) + row(high(30), "")), "100,30 20x50"},
      {table(group(row(box("top:120px;height:50px") + high(80), "") + row(high(80), "") + row(high(80), ""))), "100,20 20x50"},
      {table(group(row(high(80), "") + row(box("top:0;bottom:0") + high(80), "") + row(high(80), ""))), "0,0 20x100 100,0 20x100 200,0 20x40"},
      // A row that contains by a transform, a stacking context or stickiness, and one of a header or footer, is no different.
      {table(row(box("top:120px;height:50px") + high(250), "transform:translate(3px,4px)")), "100,20 20x50"},
      {table(row("<div id=f style='position:fixed;width:20px;bottom:0;height:50px'></div>" + high(250), "transform:scale(1)")), "200,0 20x50"},
      {table(row(box("bottom:0;height:50px") + high(250), "position:relative;z-index:1")), "200,0 20x50"},
      {table(row(box("top:120px;height:50px") + high(250), "position:sticky;top:0")), "100,20 20x50"},
      {table("<thead>" + row(box("top:120px;height:50px") + high(20)) + "</thead>" + row(high(80), "") + row(high(80), "") + row(high(80), "")), "100,20 20x50"},
      {table("<tfoot>" + row(box("top:120px;height:50px") + high(20)) + "</tfoot>" + row(high(80), "") + row(high(80), "") + row(high(80), "")), "300,60 20x40 400,0 20x10"},
      {table("<thead>" + row(box("top:120px;height:50px") + high(150)) + "</thead>" + row(high(80), "") + row(high(80), "")), "100,20 20x50"},
  };
  for (const auto & k : rows) {
    EXPECT_EQ(places(k.body, "f"), k.f) << k.body;
  }
}

// A positioned box in an atomic inline of a ruby annotation is where the annotation's line is, also where the lines break. One in a hidden
// annotation is on no line, and the first fragment has it, as where nothing breaks.
TEST(Multicol, APositionedBoxInAnAtomicInlineOfAnAnnotation) {
  const std::string atom = "<b style='display:inline-block'>XY<i id=f style='position:absolute;width:4px;height:4px'></i></b>";
  for (const bool hidden : {false, true}) {
    for (const int before : {0, 2}) {
      std::string lines;
      for (int i = 0; i < before; i++) {
        lines += "X<br>";
      }
      lines += std::string("<ruby>X<rt style='") + (hidden ? "visibility:collapse" : "") + "'>" + atom + "</rt></ruby><br>X<br>X";
      const auto in = [&](const char * style) { return places(cols(std::string(style) + ";width:200px;column-gap:0;line-height:20px;orphans:1;widows:1", lines), "f"); };
      const std::string whole = in("columns:1;width:200px");
      const std::string broken = in("columns:2;column-fill:auto;height:40px");
      if (hidden || !before) {
        EXPECT_EQ(broken, whole) << hidden << " " << before;
      }
      else {
        double x = 0, y = 0;
        char c;
        std::istringstream(whole) >> x >> c >> y;
        std::istringstream got(broken);
        double bx = 0, by = 0;
        got >> bx >> c >> by;
        EXPECT_EQ(bx, x + 100) << broken << " " << whole; // the second column, as high in it as under one line less
      }
      EXPECT_NE(broken, "") << hidden << " " << before;
    }
  }
}

TEST(Multicol, WhatIsNotBuiltIsRefusedByName) {
  struct Case {
    const char * style, * inner, * want;
  };
  const Case rows[] = {
      {"columns:2", "<div style='column-span:2'>X</div>", "a column-span of some of the columns (7.Z11)"},
  };
  for (const Case & k : rows) {
    const Page p(cols(k.style, k.inner), kBase);
    const Context cx(p, false);
    const Laid l(cx, viewport());
    EXPECT_EQ(l.result, GLAY_OK) << k.style;
    ASSERT_FALSE(cx.refused.features.empty()) << k.style << " " << k.inner;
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
