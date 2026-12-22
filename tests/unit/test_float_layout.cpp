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


// Floats among block-level boxes and clearance, laid out (CSS 2 9.5, 8.3.1; design.md 12, "Floats"): what the corpus's
// float cases cannot show. How much is laid out, what a changed float reaches, and what other slices refuse by name.

#include "../test_helpers.h"

extern "C" {
#include "../../src/core/fragment_internal.h"
}

#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

const char * const kSheet = ".l{float:left;width:40px;height:30px}.r{float:right;width:40px;height:30px}.b{height:10px}.x::first-letter{initial-letter:2}";

// Every element's border box, of the last fragment it has.
std::map<const void *, Rect> LayOut(Context & cx, double width = 200) {
  std::map<const void *, Rect> out;
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(width, 600);
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
  if (!res) {
    return out;
  }
  // These pages are horizontal and left to right, so an offset in the parent's flow is one to the right and down.
  std::function<void(const GLAY_Fragment *, int32_t, int32_t)> walk = [&](const GLAY_Fragment * f, int32_t x, int32_t y) {
    const GLAY_Box * b = glay_fragment_box(f);
    GLAY_LogicalSize s = glay_fragment_size(f);
    if (b && !glay_box_anonymous(b)) {
      out[glay_box_node(b)] = Rect{x, y, glay_unit_to_raw(s.inline_size), glay_unit_to_raw(s.block_size)};
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      walk(glay_fragment_child(f, i), x + glay_unit_to_raw(at.inline_offset), y + glay_unit_to_raw(at.block_offset));
    }
  };
  walk(glay_layout_result_fragment(res), 0, 0);
  glay_layout_result_unref(res);
  return out;
}

uint64_t Layouts(const std::string & body) {
  Page p(body, kSheet);
  Context cx(p);
  LayOut(cx);
  return glay_context_stats(cx.c).layouts;
}

std::string Repeat(const std::string & s, int n) {
  std::string out;
  for (int i = 0; i < n; i++) {
    out += s;
  }
  return out;
}

// `n` boxes in each other: `before` in each, then the next.
std::string Nest(const std::string & open, const std::string & core, int n) {
  std::string out;
  for (int i = 0; i < n; i++) {
    std::string s = open;
    for (size_t at; (at = s.find('$')) != std::string::npos;) {
      s.replace(at, 1, std::to_string(i + 1));
    }
    out += s;
  }
  return out + core + Repeat("</div>", n);
}

struct Growth {
  const char * name;
  std::string open, core;
};

} // namespace

// A box whose margins may still grow places its floats at an estimate. Each level of these nests adds to the margins, so
// every level's estimate is wrong; it is corrected once a box, and not once for each level above it: the layouts of
// 10, 20, 30 and 60 levels are on a line.
TEST(FloatLayout, ANestWhoseMarginsGrowIsLinearInItsDepth) {
  const Growth nests[] = {
      {"a float in each", "<div style='margin-top:$px'><div class=l></div>", "<div class=b></div>"},
      {"negative margins", "<div style='margin-top:-$px'><div class=l></div>", "<div class=b></div>"},
      {"a float in the deepest", "<div style='margin-top:$px'>", "<div class=l></div><div class=b style='margin-top:99px'></div>"},
      {"an empty box in each", "<div style='margin-top:$px'><div class=r></div><div style='margin:$px 0'></div>", "<div class=b></div>"},
      {"clear in each", "<div style='margin-top:$px;clear:left'><div class=l></div>", "<div class=b style='clear:both'></div>"},
      {"clear of a float above", "<div style='margin-top:$px;clear:right'><div class=l></div>", "<div class=b style='clear:right;margin-top:99px'></div>"},
      {"nothing but floats", "<div style='margin:$px 0'><div class=l></div>", ""},
      {"content before each", "<div style='margin-top:$px'><div class=b></div><div class=l></div>", "<div class=b></div>"},
      {"a formatting context in each", "<div style='margin-top:$px'><div style='display:flow-root;margin-top:99px;clear:right'><div class=l></div></div>", ""},
  };
  for (const Growth & g : nests) {
    SCOPED_TRACE(g.name);
    const std::string before = "<div class=r></div>";
    uint64_t a = Layouts(before + Nest(g.open, g.core, 10)), b = Layouts(before + Nest(g.open, g.core, 20)),
             c = Layouts(before + Nest(g.open, g.core, 30)), d = Layouts(before + Nest(g.open, g.core, 60));
    EXPECT_EQ(b - a, c - b) << a << " " << b << " " << c << " " << d;
    EXPECT_EQ(d - c, 3 * (c - b)) << a << " " << b << " " << c << " " << d;
    EXPECT_LE(d, 60u * 9 + 20);
  }
}

// Siblings: each is laid out a bounded number of times, whatever is before it.
TEST(FloatLayout, SiblingsAreLinear) {
  const Growth rows[] = {
      {"floats", "<div class=l></div>", ""},
      {"floats and clear", "<div class=l></div><div class=b style='clear:left;margin-top:12px'></div>", ""},
      {"empty boxes with floats", "<div style='margin:5px 0'><div class=l></div></div>", "<div class=b style='margin-top:50px'></div>"},
      {"clear through empty boxes", "<div class=l></div><div style='clear:left;margin:5px 0 9px'></div>", ""},
      {"floats out of short boxes", "<div class=b style='margin-bottom:-8px'><div class=l></div></div>", ""},
  };
  for (const Growth & g : rows) {
    SCOPED_TRACE(g.name);
    uint64_t a = Layouts(Repeat(g.open, 100) + g.core), b = Layouts(Repeat(g.open, 200) + g.core),
             c = Layouts(Repeat(g.open, 400) + g.core);
    EXPECT_EQ(c - b, 2 * (b - a)) << a << " " << b << " " << c;
    EXPECT_LE(c, 400u * 6 + 20);
  }
}

namespace {

// What laying the page out again took after #x got the class.
struct Again {
  uint64_t layouts, hits;
  bool same; // the boxes are where a new context puts them
};

Again Restyle(const std::string & body, const std::string & sheet, const char * cls, std::map<const void *, Rect> * after = nullptr) {
  Page p(body, kSheet + sheet);
  Context cx(p);
  LayOut(cx);
  GLAY_ContextStats s1 = glay_context_stats(cx.c);
  GMARK_Tree_Node * x = p.el("#x");
  EXPECT_EQ(gmark_tree_element_set_attribute(x, nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{x, GLAY_CHANGE_STYLE};
  EXPECT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  std::map<const void *, Rect> got = LayOut(cx);
  GLAY_ContextStats s2 = glay_context_stats(cx.c);
  Context fresh(p);
  if (after) {
    *after = got;
  }
  return Again{s2.layouts - s1.layouts, s2.cache_hits - s1.cache_hits, got == LayOut(fresh)};
}

} // namespace

// design.md 4: a box without floats keeps its layout while the floats beside it change, unless one reaches it.
TEST(FloatLayout, OnlyWhatAFloatReachesIsLaidOutAgain) {
  const std::string rows = Repeat("<div class=b><div></div></div>", 50);
  // No float at all: a box that grows moves what follows it and lays none of it out.
  Again plain = Restyle("<div id=x class=b></div>" + rows, "#x.t{height:70px}", "t");
  EXPECT_EQ(plain.layouts, 4u); // #x, body, html, the viewport
  EXPECT_EQ(plain.hits, 50u);
  EXPECT_TRUE(plain.same);
  // The same with a float at the end, which none of the rows meets.
  Again end = Restyle("<div id=x class=b></div>" + rows + "<div class=l></div>", "#x.t{height:70px}", "t");
  EXPECT_LE(end.layouts, 5u);
  EXPECT_TRUE(end.same);
  // A float that grows over three rows.
  Again over = Restyle("<div id=x class=l></div>" + rows, "#x.t{float:left;width:40px;height:55px}", "t");
  EXPECT_LE(over.layouts, 4u + 6u);
  EXPECT_GE(over.hits, 44u);
  EXPECT_TRUE(over.same);
  // A box with `clear` reads them all.
  Again clears = Restyle("<div id=x class=l></div><div class=b></div><div class=b style='clear:left'></div>",
      "#x.t{float:left;width:40px;height:55px}", "t");
  EXPECT_TRUE(clears.same);
}

// A float in a nested box comes back out of it, from the cache as from a layout: the clear after it is moved by it.
TEST(FloatLayout, AFloatInACachedBoxIsSeenAfterIt) {
  std::map<const void *, Rect> after;
  Page q("", "");
  Again a = Restyle("<div class=b><div class=b><div class=l></div></div></div><div id=x class=b></div><div id=c style='clear:left'></div>",
      "#x.t{height:12px}", "t", &after);
  EXPECT_TRUE(a.same);
  bool found = false;
  for (const auto & e : after) {
    found = found || (e.second.y == px(30) && e.second.h == 0);
  }
  EXPECT_TRUE(found);
}

// A box laid out with no float beside it is laid out again once one grows to stand beside the text or the formatting context
// in it, wherever its margins have moved that to, and is kept where the float misses it.
TEST(FloatLayout, AFloatThatComesToStandBesideAKeptBoxIsSeenInIt) {
  const std::string bfc = "<div id=r style='display:flow-root;height:5px'></div>";
  struct Case {
    std::string body;
    bool beside; // the root is, once #x is 30px high
  };
  const Case cases[] = {
      {"<div class=b></div><div id=x></div><div>" + bfc + "</div>", true},
      {"<div class=b></div><div id=x></div><div><div><div>" + bfc + "</div></div></div>", true},
      {"<div class=b></div><div id=x></div><div><span id=t>X</span></div>", false}, // text goes round it
      {"<div class=b></div><div id=x></div><div><span id=t style='position:absolute'>X</span></div>", false}, // nor would it stand under it
      {"<div class=b></div><div id=x></div><div style='padding-top:1px'><span id=t style='position:absolute'>X</span></div>", false},
      {"<div class=b></div><div id=x></div><div><span id=t style='position:absolute'>X</span><div style='margin-top:3px'>Y</div></div>", false},
      {"<div class=b></div><div id=x></div><div style='padding-top:29px'>" + bfc + "</div>", true},
      {"<div class=b></div><div id=x></div><div style='padding-top:30px'>" + bfc + "</div>", false},
      // It would start at 0, and the margin inside takes it down to 48, beside the float at 50.
      {"<div style='height:50px'></div><div id=x></div><div style='margin-top:-50px'><div style='margin-top:48px'>" + bfc + "</div></div>", true},
      {"<div style='height:50px'></div><div id=x></div><div style='margin-top:-50px'><div style='margin-top:45px'>" + bfc + "</div></div>", false},
      // And one inside takes it up from 85, where the float has ended, to 75.
      {"<div style='height:50px'></div><div id=x></div><div style='margin-top:35px'><div style='margin-top:-10px'>" + bfc + "</div></div>", true},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.body);
    Page p(k.body, std::string(kSheet) + "#x{float:left;width:40px}#x.t{height:30px}");
    Context cx(p, false);
    LayOut(cx);
    EXPECT_TRUE(cx.refused.features.empty());
    GMARK_Tree_Node * x = p.el("#x");
    ASSERT_EQ(gmark_tree_element_set_attribute(x, nullptr, nullptr, "class", "t", 1), GMARK_TREE_OK);
    p.sync();
    GLAY_Change ch{x, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
    const uint64_t hits = glay_context_stats(cx.c).cache_hits;
    const std::map<const void *, Rect> now = LayOut(cx);
    EXPECT_GT(glay_context_stats(cx.c).cache_hits, hits); // (something was kept, so the box could have been)
    EXPECT_TRUE(cx.refused.features.empty());
    if (GMARK_Tree_Node * root = p.el("#r")) {
      ASSERT_TRUE(now.count(root));
      EXPECT_EQ(now.at(root).x, k.beside ? 40 * 64 : 0);
      EXPECT_EQ(now.at(root).w, k.beside ? 160 * 64 : 200 * 64);
    }
    if (GMARK_Tree_Node * text = p.el("#t")) {
      ASSERT_TRUE(now.count(text));
      EXPECT_EQ(now.at(text).x, 40 * 64);
    }
    Context fresh(p, false);
    const std::map<const void *, Rect> scratch = LayOut(fresh);
    ASSERT_EQ(now.size(), scratch.size());
    for (const auto & [node, box] : scratch) {
      ASSERT_TRUE(now.count(node));
      EXPECT_TRUE(now.at(node).x == box.x && now.at(node).y == box.y);
    }
  }
}

// A formatting context root goes beside the floats where there is room for it, else below them (CSS 2 9.5). The places are what
// Chromium and Firefox both give, but where a case says that they differ.
TEST(FloatLayout, ARootGoesBesideFloatsOrBelowThem) {
  struct Case {
    std::string floats, root;
    double x, y, w; // the root's
  };
  const std::string l = "<div class=l></div>", r = "<div class=r></div>";
  const std::string wide = "<div class=l style='width:200px'></div>", stair = l + "<div class=l style='clear:left;width:120px'></div>";
  const Case cases[] = {
      {l, "", 40, 0, 160},
      {r, "", 0, 0, 160},
      {l + r, "", 40, 0, 120},
      {l, "width:160px", 40, 0, 160},
      {l, "width:161px", 0, 30, 161},
      {l, "width:90%", 0, 30, 180}, // (a percentage is of the containing block)
      {l, "min-width:161px", 0, 30, 200},
      {l, "max-width:50px", 40, 0, 50},
      {l, "clear:left", 0, 30, 200},
      {r, "clear:left", 0, 0, 160},
      {wide, "", 200, 0, 0}, // no room is room enough for a box of no width
      {wide, "margin-right:-10px", 0, 30, 210}, // but not where its margins would take more than there is
      {wide, "width:1px", 0, 30, 1},
      // The margins lie under the floats.
      {l, "margin-left:20px", 40, 0, 160},
      {l, "margin-left:60px", 60, 0, 140},
      {l, "margin-left:-20px", 40, 0, 160},
      {l, "margin-right:20px", 40, 0, 140},
      {l, "margin-right:-20px", 40, 0, 160},
      {l, "margin:0 auto;width:60px", 90, 0, 60},
      {l, "margin-left:auto;width:60px", 140, 0, 60},
      // (Firefox does not align it.)
      {l, "justify-self:center;width:60px", 90, 0, 60},
      {l, "justify-self:center;width:60px;margin:0 20px", 70, 0, 60},
      // Its height reaches the wider float: it is narrower for all of it, or goes below.
      {stair, "height:30px", 40, 0, 160},
      {stair, "height:31px", 120, 0, 80},
      {stair, "height:31px;width:81px", 0, 60, 81},
      {stair, "height:30px;width:100px", 40, 0, 100},
      // Below the floats its margin does not count from them, and joins nothing.
      {l, "margin-top:10px", 40, 10, 160},
      {l, "margin-top:10px;width:180px", 0, 30, 180}, // (its margin does not move the block it starts either, nor the float)
      {l, "margin-top:35px", 40, 35, 160}, // (the float moves with it)
      {"<div class=b></div>" + l, "margin-top:10px;width:180px", 0, 40, 180},
      {"<div class=b></div>" + l, "margin-top:35px;width:180px", 0, 45, 180},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.floats + " " + k.root);
    for (const char * kind : {"flow-root", "flex", "grid"}) {
      SCOPED_TRACE(kind);
      Page p(k.floats + "<div id=r></div>", std::string(kSheet) + "#r{display:" + kind + ";height:5px;" + k.root + "}");
      Context cx(p, false);
      const std::map<const void *, Rect> at = LayOut(cx);
      EXPECT_TRUE(cx.refused.features.empty());
      ASSERT_TRUE(at.count(p.el("#r")));
      const Rect & g = at.at(p.el("#r"));
      EXPECT_EQ(g.x, k.x * 64);
      EXPECT_EQ(g.y, k.y * 64);
      EXPECT_EQ(g.w, k.w * 64);
    }
  }
}

// Finding the place takes no layout more where the first is right, and one for each time the root turns out to reach a float
// that leaves it less.
TEST(FloatLayout, ARootBesideFloatsIsLaidOutOncePerRoom) {
  const std::string root = "<div style='display:flow-root'><div style='height:%s'></div></div>";
  auto with = [&](const std::string & floats, const std::string & height) {
    std::string b = root;
    b.replace(b.find("%s"), 2, height);
    return Layouts("<div class=b></div>" + floats + b);
  };
  const uint64_t none = with("", "5px"), one = with("<div class=l></div>", "5px");
  EXPECT_EQ(one, none + 1); // (the float itself)
  std::string stair;
  for (int i = 0; i < 6; i++) {
    stair += "<div class=l style='clear:left;height:10px;width:" + std::to_string(40 + 10 * i) + "px'></div>";
  }
  EXPECT_EQ(with(stair, "5px"), none + 6);
  EXPECT_LE(with(stair, "55px"), none + 6 + 2 * 2); // (its child is laid out again with it)
}

struct Counted {
  uint64_t steps;
  GLAY_Result result;
  std::string field;
};

// `n` pairs of rows of floats, no row with room for a root 100px wide though each has part of what it needs, and `n` roots that
// a negative margin takes back to the top of them all: `narrower` than one another, or all of a width.
Counted SeekPast(int n, bool narrower, uint64_t limit = 0) {
  std::string body = "<div class=b></div>", style = kSheet;
  style += ".w{float:left;clear:both;width:190px;height:10px}.p{float:left;clear:both;width:60px;height:10px}"
           ".q{float:right;width:60px;height:10px}.s{display:flow-root;height:1px;margin-top:-" + std::to_string(20 * n + 1) + "px}";
  body += Repeat("<div class=w></div><div class=p></div><div class=q></div>", n);
  for (int i = 0; i < n; i++) {
    body += "<div class=s style='width:" + std::to_string(narrower ? 180.0 - 80.0 * i / n : 100.0) + "px" + (i ? "" : ";margin-top:0") + "'></div>";
  }
  Page p(body, style);
  GLAY_Limits limits{};
  limits.max_float_steps = limit;
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.font_metrics = p.metrics;
  o.tree = p.t();
  o.registry = registry();
  o.strict = true;
  o.limits = &limits;
  GLAY_Context * c = nullptr;
  EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(200, 600);
  const GLAY_Result r = glay_context_layout(c, &env, &res, &e);
  glay_layout_result_unref(res);
  const Counted out = {glay_context_stats(c).float_steps, r, e.field ? e.field : ""};
  glay_context_destroy(c);
  return out;
}

TEST(FloatLayout, TheSearchForAPlaceDoesNotStartOver) {
  const Counted a = SeekPast(80, false), b = SeekPast(320, false);
  ASSERT_EQ(a.result, GLAY_OK);
  ASSERT_EQ(b.result, GLAY_OK);
  RecordProperty("steps_80", static_cast<int>(a.steps));
  RecordProperty("steps_320", static_cast<int>(b.steps));
  EXPECT_GT(a.steps, 80u);
  EXPECT_LT(b.steps, 6 * a.steps); // four times the floats and the roots: sixteen times, did each root pass every float
  // What no memory of the last search helps with has a limit.
  const Counted c = SeekPast(80, true), d = SeekPast(80, true, c.steps / 2);
  EXPECT_EQ(c.result, GLAY_OK);
  EXPECT_EQ(d.result, GLAY_ERR_LIMIT);
  EXPECT_EQ(d.field, "max_float_steps");
}

// An initial letter is a float's neighbour, not a float (CSS Inline 3, 7.9): what is beside, above and below it, by the box the
// page calls `t`. The letter is 45px (Ahem's cap height is 0.8em, and 20px + 16px of the paragraph's lines are spanned), so with
// one line of 20px it reaches 25px into what follows.
TEST(FloatLayout, AnInitialLetterReachesTheBlocksAfterItsOwn) {
  const char * const sheet = "body{margin:0;font:20px/1 Ahem}.x::first-letter{initial-letter:2}i{display:inline-block;width:5px;height:5px}"
                             ".l{float:left;width:30px;height:10px}.r{float:right;width:30px;height:10px}";
  struct Case {
    const char * name, * body;
    double x, y, w, h;
  };
  const std::string p = "<div class=x>XX</div>";
  const Case cases[] = {
      {"its own block ends with its line", "<div class=x>XX</div><div id=t>X</div>", 0, 20, 200, 20},
      {"a formatting context holds it", "<div id=t style='display:flow-root'>$</div>", 0, 0, 200, 45},
      {"a block that shares the context does not", "<div id=t style='border-bottom:1px solid'>$</div>", 0, 0, 200, 21},
      {"a line of the next block is beside it", "$<div><i id=t></i>X</div>", 45, 31, 5, 5},
      {"and of the one after that, below it", "$<div>X</div><div style='margin-top:5px'><i id=t></i>X</div>", 0, 56, 5, 5},
      {"a second letter clears it", "$<div class=x>XX<i id=t></i></div>", 65, 56, 5, 5},
      {"a second letter at the start of a block in it", "$<div style='margin-top:3px'> <div class=x>XX<i id=t></i></div></div>", 65, 56, 5, 5},
      {"a first letter that is none does not", "$<div id=t>XX</div>", 0, 20, 200, 20},
      {"a formatting context clears it", "$<div id=t style='overflow:hidden'>X</div>", 0, 45, 200, 20},
      {"clear of its side", "$<div id=t style='clear:left'>X</div>", 0, 45, 200, 20},
      {"clear of the other", "$<div id=t style='clear:right'>X</div>", 0, 20, 200, 20},
      {"a float of its side clears it", "$<div class=l id=t></div>", 0, 45, 30, 10},
      {"clear on a float does not see it", "$<div class=r id=t style='clear:both'></div>", 170, 20, 30, 10},
      {"nor does a break that clears", "<div class=x>XX<br style='clear:both'><i id=t></i></div>", 45, 31, 5, 5},
      {"a float before it moves it in", "<div class=l></div><div class=x>X<i id=t></i></div>", 75, 11, 5, 5},
      {"a float in its line", "<div class=x>XX<b class=l></b><i id=t></i></div>", 95, 11, 5, 5},
      {"a float of its side in a later line", "<div class=x>XX XXXXXX <b class=l id=t></b>X</div>", 0, 45, 30, 10},
      {"a float of its side in the line the letter ends beside", "<div class=x>XX<br>X<br>XX <b class=l id=t></b>X</div>", 0, 45, 30, 10},
      {"a float of the other side there", "<div class=x>XX XXXXXX <b class=r id=t></b>X</div>", 170, 20, 30, 10},
      {"a float that leaves it no room", "<div class=l style='width:190px'></div><div class=x>X<i id=t></i></div>", 45, 21, 5, 5},
      {"a float below its line that would be over it", "<div class=l style='width:0;height:30px'></div><div class=l style='clear:left;width:50px;height:30px'></div>"
          "<div class=x>X<i id=t></i></div>", 95, 11, 5, 5},
      {"an indent moves its room", "<div class=x style='text-indent:7px'>XX</div><div><i id=t></i></div>", 52, 31, 5, 5},
      {"and that of its own block", "<div class=x style='text-indent:7px'>XX<br><i id=t></i></div>", 52, 31, 5, 5},
      {"a hanging one does not", "<div class=x style='text-indent:7px hanging'>XX</div><div><i id=t></i></div>", 45, 31, 5, 5},
      {"alignment moves it", "<div class=x style='text-align:right'>XX</div><div><i id=t></i></div>", 180, 31, 5, 5},
      {"and the lines of its own block", "<div class=x style='text-align:right;text-align-last:right'>XX<br><i id=t></i></div>", 195, 31, 5, 5},
      {"a line clamp's height is not its", "<div id=t style='display:flow-root;line-clamp:2'>$<div>X</div><div>X</div></div>", 0, 0, 200, 40},
      {"but where nothing is clamped it is", "<div id=t style='display:flow-root;line-clamp:9'>$</div>", 0, 0, 200, 45},
      {"a letter after the clamp point is not there", "<div id=t style='display:flow-root;line-clamp:1'><div>X</div>$</div>", 0, 0, 200, 20},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.name);
    std::string body = k.body;
    if (size_t at = body.find('$'); at != std::string::npos) {
      body.replace(at, 1, p);
    }
    Page page(body, sheet);
    Context cx(page, false);
    std::map<const void *, Rect> out = LayOut(cx);
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(out[page.el("#t")], (Rect{px(k.x), px(k.y), px(k.w), px(k.h)}));
  }
}

// Each line of an initial letter that wraps is as wide as the content box, so all of it is below the floats before it.
TEST(FloatLayout, AnInitialLetterOfTwoLinesGoesBelowTheFloatsBeforeIt) {
  Page page("<div id=a><b class=l></b><span id=s>X X</span><i id=t></i></div>",
      "body{margin:0;font:20px/1 Ahem}#s{initial-letter:2}i{display:inline-block;width:5px;height:5px}#a{width:100px}.l{float:left;width:30px;height:12px}");
  Context cx(page, false);
  std::map<const void *, Rect> out = LayOut(cx);
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(out[page.el("#s")].y, px(57)); // its second line, 45px below the first, which is 12px down
  EXPECT_EQ(out[page.el("#t")], (Rect{px(45), px(68), px(5), px(5)}));
}

// What no slice has built yet is refused by the slice that owns it, and only where it is met.
TEST(FloatLayout, RefusalsNameTheirSlice) {
  struct Case {
    const char * body;
    std::vector<std::string> refused;
  };
  const Case cases[] = {
      {"<div class=l></div><div>X</div>", {}},
      {"<div>X<i class=l></i>X</div>", {}},
      {"<div style='line-clamp:2'>X<i class=l></i>X</div>", {}},
      {"<div class=x>X<i class=l></i>X</div>", {}},
      {"<div class=l></div><div class=x>XX</div>", {}},
      {"<div class=l></div><div style='height:40px'></div><div class=x>XX</div>", {}},
      {"<div class=l></div><div style='clear:left'>X</div>", {}},
      {"<div style='line-clamp:2'><div class=l></div></div>", {}},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.body);
    Page p(k.body, kSheet);
    Context cx(p, false);
    LayOut(cx);
    EXPECT_EQ(cx.refused.features, k.refused);
    EXPECT_TRUE(cx.refused.once());
  }
}

// Floats in the intrinsic sizes of a block container, which CSS leaves open: as both pinned browsers have them. In max-content
// floats lie side by side, a formatting context root beside them, and any other block ends them; `clear` lets the room of the
// floats it clears go; a forced line break ends those of its line. In min-content each float stands alone.
TEST(FloatLayout, FloatsCountInIntrinsicSizes) {
  const auto f = [](const char * side, int width, const char * more = "") {
    return "<div style='float:" + std::string(side) + ";height:10px;width:" + std::to_string(width) + "px;" + more + "'></div>";
  };
  const auto b = [](int width, const char * more = "") {
    return "<div style='height:10px;width:" + std::to_string(width) + "px;" + more + "'></div>";
  };
  const std::string l30 = f("left", 30), r40 = f("right", 40), l20 = f("left", 20);
  const struct {
    std::string body;
    int most, least; // max-content and min-content, px
  } cases[] = {
      {l30, 30, 30},
      {l30 + f("left", 40), 70, 40},
      {l30 + r40, 70, 40},
      {l30 + r40 + f("left", 50, "clear:left"), 90, 50},
      {l30 + r40 + f("left", 50, "clear:right"), 80, 50},
      {l30 + r40 + f("left", 50, "clear:both"), 70, 50},
      {l30 + b(50), 50, 50},
      {l30 + "<div></div>" + l20, 30, 30}, // a block of no size ends them too
      {l30 + b(0, "clear:right") + l20, 30, 30},
      {l30 + "<div>" + f("left", 40, "margin-left:5px") + "</div>", 45, 45},
      {l30 + f("left", 50, "margin-right:-40px"), 40, 30},
      {f("left", 30, "margin-right:-40px") + f("left", 50) + f("left", 60), 110, 60}, // (never less than nothing)
      // A percentage is cyclic, and a replaced element's max-width compresses it.
      {"<div style='float:left;width:50%'><div style='width:80px'></div></div>" + l30, 110, 80},
      // In text: with the line they are on.
      {l30 + "XX", 50, 30},
      {"XX" + l30 + "<br>XXX", 50, 30},
      {"XX<br>" + l30 + "XXX", 60, 30},
      {"X<br>" + l30 + r40, 70, 40}, // after the last break, on no line
      {l30 + "X<br style='clear:left'>" + f("left", 40) + "X", 50, 40},
      {"X" + l30 + f("left", 50, "clear:left") + "X", 70, 50},
      {"<div style='white-space:pre'>X\n" + l30 + "XXX</div>", 60, 30},
      {"<div style='text-indent:15px'>" + l30 + "XX</div>", 65, 35},
      {"<span style='padding:0 5px'>X" + l30 + "X</span>", 60, 30},
  };
  for (const auto & k : cases) {
    for (bool most : {true, false}) {
      SCOPED_TRACE((most ? "max-content " : "min-content ") + k.body);
      Page p("<div id=t style='font-size:10px;width:" + std::string(most ? "max" : "min") + "-content'>" + k.body + "</div>", kSheet);
      Context cx(p, false);
      const std::map<const void *, Rect> at = LayOut(cx);
      EXPECT_TRUE(cx.refused.features.empty());
      ASSERT_TRUE(at.count(p.el("#t")));
      EXPECT_EQ(at.at(p.el("#t")).w, (most ? k.most : k.least) * 64);
    }
  }
}

// The root element floats in the initial containing block: shrunk to its content, at its margins, in the root's direction.
TEST(FloatLayout, TheRootFloats) {
  struct Case {
    const char * sheet;
    Rect root;
  } cases[] = {
      {"html{float:right;margin:3px 7px 0 5px}", R(200 - 7 - 60, 3, 60, 10)},
      {"html{float:left;margin:3px 7px 0 5px}", R(5, 3, 60, 10)},
      {"html{float:left;margin:0 auto;clear:both}", R(0, 0, 60, 10)},
      {"html{float:inline-start;direction:rtl}", R(0, 0, 60, 10)}, // (offsets from the inline start here: the right)
      {"html{float:right;width:90px}", R(110, 0, 90, 10)},
      {"html{float:right;width:300px}", R(-100, 0, 300, 10)}, // (rule 1: its right edge is in the block)
      {"html{float:left;width:300px}", R(0, 0, 300, 10)},
      {"html{float:right;justify-self:center}", R(140, 0, 60, 10)},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.sheet);
    Page p("<div class=b style='width:60px'></div>", std::string(kSheet) + k.sheet);
    Context cx(p);
    EXPECT_EQ(LayOut(cx)[p.el("html")], k.root);
  }
}

// The most floats a formatting context may hold is a limit of the context's, not of the page's.
TEST(FloatLayout, TooManyFloatsFail) {
  Page p(Repeat("<div class=l></div>", 5), kSheet);
  for (uint32_t most : {4u, 5u}) {
    GLAY_Limits limits{};
    limits.max_floats = most;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport(200, 600);
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), most == 5 ? GLAY_OK : GLAY_ERR_LIMIT);
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
