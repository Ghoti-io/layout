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

// Framesets (design.md §19): the lists of columns and rows, the borders between them, which children are frames, and where a
// frameset is in the flow. Where the pinned browsers have another answer than the text, the corpus's frameset-* cases say so.

#include "../test_helpers.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace {

// A document whose body is a frameset with `attributes`, or any other markup after the head.
std::string document(const std::string & body, const std::string & sheet = "", bool quirks = false) {
  return (quirks ? "" : "<!DOCTYPE html>") + std::string("<html><head><style>") + sheet + "</style></head>" + body + "</html>";
}

struct Framed {
  Page p;
  Context cx;
  GLAY_LayoutResult * result = nullptr;
  std::map<const void *, Rect> rects;
  std::map<const void *, const GLAY_Fragment *> fragments;
  GLAY_Error e{};
  explicit Framed(const std::string & html, bool strict = true, TopLayer * top = nullptr)
      : p("", "", false, false, nullptr, nullptr, top, nullptr, html.c_str()), cx(p, strict) {
  }
  ~Framed() {
    glay_layout_result_unref(result);
  }
  GLAY_Result lay(double w = 1000, double h = 600, uint64_t version = 1) {
    GLAY_Environment env = viewport(w, h, version);
    glay_layout_result_unref(result);
    result = nullptr;
    rects.clear();
    fragments.clear();
    GLAY_Result r = glay_context_layout(cx.c, &env, &result, &e);
    if (r == GLAY_OK) {
      collect(glay_layout_result_fragment(result), 0, 0);
    }
    return r;
  }
  void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy) {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
    GLAY_LogicalSize own = glay_fragment_size(f);
    const bool horizontal = glay_flow_inline_is_horizontal(flow);
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      GLAY_LogicalRect lr{glay_fragment_child_offset(f, i), glay_fragment_size_in(k, flow)};
      GLAY_PhysicalRect pr{};
      bool c = false;
      EXPECT_EQ(glay_logical_to_physical(flow, horizontal ? own.inline_size : own.block_size,
                    horizontal ? own.block_size : own.inline_size, &lr, &pr, &c), GLAY_OK);
      Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) && !glay_box_anonymous(b)) {
        rects[glay_box_node(b)] = r;
        fragments[glay_box_node(b)] = k;
      }
      collect(k, r.x, r.y);
    }
  }
  bool has(const char * selector) const {
    return rects.count(p.el(selector)) != 0;
  }
  Rect at(const char * selector) const {
    auto it = rects.find(p.el(selector));
    return it == rects.end() ? Rect{-1, -1, -1, -1} : it->second;
  }
  const GLAY_FragmentFrameset * grid(const char * selector = "frameset") const {
    auto it = fragments.find(p.el(selector));
    return it == fragments.end() ? nullptr : glay_fragment_frameset(it->second);
  }
};

std::vector<int> sizes(const GLAY_FramesetSpan * s, size_t n) {
  std::vector<int> out;
  for (size_t i = 0; i < n; i++) {
    out.push_back(glay_unit_to_raw(s[i].size));
  }
  return out;
}

// The widths, in layout units, of the columns of `list` in 1000px without borders.
std::vector<int> columns(const std::string & list) {
  Framed f(document("<frameset frameborder=0 cols='" + list + "'><frame></frameset>"));
  EXPECT_EQ(f.lay(), GLAY_OK) << list << ": " << (f.e.message ? f.e.message : "") << " " << (f.e.field ? f.e.field : "");
  const GLAY_FragmentFrameset * g = f.grid();
  return g ? sizes(g->columns, g->column_count) : std::vector<int>();
}

std::vector<int> in_px(std::initializer_list<double> list) {
  std::vector<int> out;
  for (double v : list) {
    out.push_back(px(v));
  }
  return out;
}

int border(const std::string & html, const char * selector) {
  Framed f(document(html));
  EXPECT_EQ(f.lay(), GLAY_OK) << html << ": " << (f.e.message ? f.e.message : "");
  const GLAY_FragmentFrameset * g = f.grid(selector);
  return g ? glay_unit_to_raw(g->border_width) : -1;
}

} // namespace

// "The rules for parsing a list of dimensions".
TEST(Frameset, AListIsReadAsTheTextSays) {
  const struct {
    const char * list;
    std::vector<int> want;
  } cases[] = {
      {"", in_px({1000})},
      {",", in_px({1000})},
      {",,", in_px({1000})},
      {"100,,", in_px({1000})},
      {",100", in_px({900, 100})},
      {" 100 ,\n * ", in_px({100, 900})},
      {"abc,+100,-5*,0x20,*", in_px({0, 0, 0, 0, 1000})},
      {"1 00,*", in_px({1, 999})},
      {"10.5%,*", in_px({105, 895})},
      {"10. 5%,*", in_px({105, 895})},
      {"0.9%,*", in_px({9, 991})},
      {"10.9,*", in_px({10, 990})},
      {"5.5*,5*", in_px({500, 500})},
      {".5%,*", in_px({0, 1000})},
      {"10 %,*", in_px({100, 900})},
      {"10 .5%,*", in_px({10, 990})},
      {"50%*,*", in_px({500, 500})},
      {"*50,**,*%", {21333, 21333, 21334}},
      {"%,*", in_px({0, 1000})},
      {"\xc2\xa0""100,*", in_px({0, 1000})}, // no ASCII white space
      {"99999999999999999999,*", in_px({1000, 0})},
      {"99999999999999999999%,*", in_px({1000, 0})},
      {"99999999999999999999*,99999999999999999999*", in_px({500, 500})},
  };
  for (const auto & c : cases) {
    EXPECT_EQ(columns(c.list), c.want) << "cols='" << c.list << "'";
  }
}

// "Convert a list of dimensions to a list of pixel values", with sums equal to and over the space; and under it, where the tracks
// are widened to fill it as in both pinned browsers, against the text.
TEST(Frameset, ASpaceIsShared) {
  const struct {
    const char * list;
    std::vector<int> want;
  } cases[] = {
      {"400,600", in_px({400, 600})},
      {"25%,25%,50%", in_px({250, 250, 500})},
      {"400,60%", in_px({400, 600})},
      {"800,800", in_px({500, 500})},
      {"700,600,500", {24888, 21334, 17778}}, // each ends at the unit under its exact end
      {"100%,100%", in_px({500, 500})},
      {"500,60%,60%,*", in_px({500, 250, 250, 0})}, // absolute first, then percentages, then what is left
      {"1200,10%", in_px({1000, 0})},
      {"100,50%,*", in_px({100, 500, 400})},
      {"*,2*,0*", in_px({250, 500, 250})}, // a relative zero is one
      {"0*", in_px({1000})},
      {"0,*", in_px({0, 1000})},
      // Under it, with nothing relative: the percentages take the rest, or without them the absolute lengths.
      {"100,300", in_px({250, 750})},
      {"100", in_px({1000})},
      {"20%,30%", in_px({400, 600})},
      {"33%,33%,33%", {21333, 21333, 21334}},
      {"100,10%", in_px({100, 900})},
      {"100,10%,20%", in_px({100, 300, 600})},
      {"0%,0,10%", in_px({0, 0, 1000})},
      {"0,0", in_px({500, 500})},
      {"0%,0%", in_px({500, 500})},
      {"100,0,0%", in_px({100, 0, 0})}, // the browsers widen different ones, so the text's
  };
  for (const auto & c : cases) {
    EXPECT_EQ(columns(c.list), c.want) << "cols='" << c.list << "'";
  }
}

// Frames fill the cells row by row; too few leave cells empty, and those past the last cell have no box.
TEST(Frameset, FramesTakeTheCellsInOrder) {
  Framed f(document("<frameset id=s border=10 cols='100,*' rows='30%,*'><frame id=a><frame id=b><frame id=c><frame id=d><frame id=e></frameset>"));
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_EQ(f.at("#s"), R(0, 0, 1000, 600));
  EXPECT_EQ(f.at("#a"), R(0, 0, 100, 177));
  EXPECT_EQ(f.at("#b"), R(110, 0, 890, 177));
  EXPECT_EQ(f.at("#c"), R(0, 187, 100, 413));
  EXPECT_EQ(f.at("#d"), R(110, 187, 890, 413));
  EXPECT_FALSE(f.has("#e"));
  const GLAY_FragmentFrameset * g = f.grid();
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->column_count, 2u);
  EXPECT_EQ(g->row_count, 2u);
  EXPECT_EQ(glay_unit_to_raw(g->columns[1].start), px(110));
  EXPECT_EQ(glay_unit_to_raw(g->rows[1].start), px(187));
  EXPECT_EQ(glay_unit_to_raw(g->border_width), px(10));
  EXPECT_EQ(glay_fragment_frameset(f.fragments[f.p.el("#a")]), nullptr);

  Framed few(document("<frameset frameborder=0 cols='*,*,*'><frame id=a></frameset>"));
  ASSERT_EQ(few.lay(), GLAY_OK);
  EXPECT_EQ(few.grid()->column_count, 3u);
  EXPECT_EQ(few.at("#a").w, 21333);
  Framed none(document("<frameset></frameset>"));
  ASSERT_EQ(none.lay(), GLAY_OK);
  EXPECT_EQ(none.at("frameset"), R(0, 0, 1000, 600));
}

// A frameset in a cell divides the cell.
TEST(Frameset, FramesetsNest) {
  Framed f(document("<frameset frameborder=0 cols='20%,*'><frame id=a><frameset id=i rows='100,*'><frame id=b><frameset id=j cols='*,*'>"
                    "<frame id=c><frame id=d></frameset></frameset></frameset>"));
  ASSERT_EQ(f.lay(), GLAY_OK);
  EXPECT_EQ(f.at("#a"), R(0, 0, 200, 600));
  EXPECT_EQ(f.at("#i"), R(200, 0, 800, 600));
  EXPECT_EQ(f.at("#b"), R(200, 0, 800, 100));
  EXPECT_EQ(f.at("#j"), R(200, 100, 800, 500));
  EXPECT_EQ(f.at("#d"), R(600, 100, 400, 500));
}

// "Children that are frame or frameset elements": others have no box and take no cell, and `display` says nothing.
TEST(Frameset, OnlyFramesAreChildren) {
  Framed f(document("<frameset id=s frameborder=0 cols='*,*,*,*' style='display:none'><frame id=a style='display:none'><frame id=b></frameset>",
      "#b{display:contents;position:absolute;width:5px;margin:9px;padding:3px} #d{display:flex}"));
  // The parser puts no other element in a frameset; a script can.
  GMARK_Tree_Node * s = f.p.el("#s"), * d = nullptr, * inside = nullptr, * c = nullptr;
  ASSERT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "div", &d), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frame", &inside), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frame", &c), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_element_set_attribute(d, nullptr, nullptr, "id", "d", 1), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_element_set_attribute(c, nullptr, nullptr, "id", "c", 1), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(d, inside), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_insert_before(s, d, f.p.el("#b")), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(s, c), GMARK_TREE_OK);
  f.p.sync();
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_EQ(f.at("#s"), R(0, 0, 1000, 600));
  EXPECT_EQ(f.at("#a"), R(0, 0, 250, 600));
  EXPECT_EQ(f.at("#b"), R(250, 0, 250, 600));
  EXPECT_EQ(f.at("#c"), R(500, 0, 250, 600));
  EXPECT_FALSE(f.has("#d"));
  EXPECT_EQ(f.rects.count(inside), 0u);
}

// The width of the borders: 6px where there is one, a frameset's own `border`, or the used width of the frameset around it.
TEST(Frameset, TheBorderIsInheritedFromTheFramesetAround) {
  const auto one = [](const std::string & a) { return border("<frameset id=s cols='*,*' " + a + "><frame><frame></frameset>", "#s"); };
  EXPECT_EQ(one(""), px(6));
  EXPECT_EQ(one("border=10"), px(10));
  EXPECT_EQ(one("border=7.9"), px(7));
  EXPECT_EQ(one("border=10px"), px(10));
  EXPECT_EQ(one("border=0"), 0);
  EXPECT_EQ(one("border=abc"), 0);
  EXPECT_EQ(one("border"), 0);
  EXPECT_EQ(one("border=-3"), px(1));
  EXPECT_EQ(one("frameborder=0 border=10"), 0);
  EXPECT_EQ(one("frameborder=no"), 0);
  EXPECT_EQ(one("frameborder=yes"), px(6));
  // A frameset's frameborder is one of four words, and any other says nothing.
  for (const char * v : {"1", "yes", "YES", "''", "x", "2", "n", "y", "1x", "off", "' 0'", "00"}) {
    EXPECT_EQ(one("border=10 frameborder=" + std::string(v)), px(10)) << v;
  }
  for (const char * v : {"0", "no", "No"}) {
    EXPECT_EQ(one("border=10 frameborder=" + std::string(v)), 0) << v;
  }
  const auto deep = [](const std::string & a, const std::string & b, const std::string & c) {
    return border("<frameset " + a + "><frameset " + b + "><frameset id=s " + c + "></frameset></frameset></frameset>", "#s");
  };
  EXPECT_EQ(deep("border=10", "", ""), px(10));
  EXPECT_EQ(deep("border=10", "frameborder=0", "frameborder=1"), 0) << "the used width of the one around, which has none";
  EXPECT_EQ(deep("frameborder=0", "frameborder=1 border=4", ""), px(4));
  EXPECT_EQ(deep("frameborder=0", "", ""), 0);
  EXPECT_EQ(deep("border=-3", "", ""), px(1));
  EXPECT_EQ(deep("frameborder=0", "", "frameborder=y border=10"), 0) << "as one with no frameborder";
  // Borders wider than the box leave the tracks nothing.
  Framed f(document("<frameset border=700 cols='100,*,*'><frame><frame id=b><frame></frameset>"));
  ASSERT_EQ(f.lay(), GLAY_OK);
  EXPECT_EQ(f.at("#b"), R(700, 0, 0, 600));
}

// `zoom` multiplies absolute entries and the border, and a frameset within takes the width before it.
TEST(Frameset, Zoom) {
  Framed f(document("<frameset id=s style='zoom:2' border=5 cols='100,10%,*'><frame id=a><frame id=b><frameset id=i style='zoom:.5'>"
                    "</frameset></frameset>"));
  ASSERT_EQ(f.lay(), GLAY_OK);
  EXPECT_EQ(f.at("#s"), R(0, 0, 1000, 600));
  EXPECT_EQ(f.at("#a"), R(0, 0, 200, 600));
  EXPECT_EQ(f.at("#b"), R(210, 0, 98, 600));
  EXPECT_EQ(glay_unit_to_raw(f.grid("#i")->border_width), px(5));
}

// The body element in either mode, and anywhere else: a block of the viewport's size of which only margins apply.
TEST(Frameset, IsTheViewportsSizeWhereverItIs) {
  for (bool quirks : {false, true}) {
    Framed f(document("<frameset id=s><frame id=a></frameset>",
                 "#s{width:50px;height:60px;padding:7px;border:3px solid;position:absolute;left:9px;float:right;overflow:hidden;"
                 "writing-mode:vertical-rl;min-width:2000px;contain:size}", quirks));
    ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
    EXPECT_EQ(f.at("#s"), R(0, 0, 1000, 600)) << quirks;
    EXPECT_EQ(f.at("#a"), R(0, 0, 1000, 600)) << quirks;
    ASSERT_EQ(f.lay(500, 300, 2), GLAY_OK);
    EXPECT_EQ(f.at("#a"), R(0, 0, 500, 300)) << quirks;
  }
  const auto script = [](Framed & f, const char * parent, const char * style) {
    GMARK_Tree_Node * s = nullptr;
    ASSERT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frameset", &s), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_element_set_attribute(s, nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(f.p.el(parent), s), GMARK_TREE_OK);
    f.p.sync();
    ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  };
  const std::string base = "html,body{margin:0} ";
  {
    // The margins collapse with those around, and through the parent.
    Framed f(document("<body><p id=p></p><div id=d></div><div id=n></div></body>", base + "p{height:10px;margin:0 0 30px} #n{height:5px}"));
    script(f, "#d", "margin:20px 40px 50px");
    EXPECT_EQ(f.at("frameset"), R(40, 40, 1000, 600));
    EXPECT_EQ(f.at("#d"), R(0, 40, 1000, 600));
    EXPECT_EQ(f.at("#n"), R(0, 690, 1000, 5));
  }
  for (const char * around : {"<math><mrow id=d><mi>x</mi></mrow></math>", "<div id=d style='display:-webkit-box'>x</div>", "<b id=d>x</b>"}) {
    // As the child of a formula, of a legacy box or of an inline box.
    Framed f(document(std::string("<body>") + around + "</body>", base));
    script(f, "#d", "");
    EXPECT_EQ(f.at("frameset").w, px(1000)) << around;
    EXPECT_EQ(f.at("frameset").h, px(600)) << around;
  }
  {
    // Auto margins center it where there is room, and are nothing where there is none.
    Framed f(document("<body><div id=d></div></body>", base + "#d{width:1400px}"));
    script(f, "#d", "margin:0 auto");
    EXPECT_EQ(f.at("frameset"), R(200, 0, 1000, 600));
    Framed g(document("<body><div id=d></div></body>", base + "#d{width:400px}"));
    script(g, "#d", "margin:0 auto");
    EXPECT_EQ(g.at("frameset"), R(0, 0, 1000, 600));
    EXPECT_EQ(g.at("#d"), R(0, 0, 400, 600));
  }
  {
    // A flex item that takes no room in the line's axis; its margins are its own.
    Framed f(document("<body><div id=d><div id=a></div></div></body>", base + "#d{display:flex} #a{width:300px}"));
    script(f, "#d", "margin:10px 0 20px");
    EXPECT_EQ(f.at("frameset"), R(300, 10, 1000, 600));
    EXPECT_EQ(f.at("#d").h, px(630));
  }
  {
    // A relatively positioned inline box moves the block in it.
    Framed f(document("<body><span id=i>X</span></body>", base + "body{font:10px/10px Ahem} #i{position:relative;left:7px;top:3px}"));
    script(f, "#i", "");
    EXPECT_EQ(f.at("frameset"), R(7, 13, 1000, 600));
  }
}

namespace {

// A frameset of two frames with `style`, put last in `parent`: only script can put one anywhere but in the body's place.
GMARK_Tree_Node * scripted(Framed & f, GMARK_Tree_Node * parent, const char * style) {
  GMARK_Tree_Node * s = nullptr;
  EXPECT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frameset", &s), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_element_set_attribute(s, nullptr, nullptr, "cols", "30%,*", 5), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_element_set_attribute(s, nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
  for (const char * id : {"a", "b"}) {
    GMARK_Tree_Node * k = nullptr;
    EXPECT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frame", &k), GMARK_TREE_OK);
    EXPECT_EQ(gmark_tree_element_set_attribute(k, nullptr, nullptr, "id", id, 1), GMARK_TREE_OK);
    EXPECT_EQ(gmark_tree_append_child(s, k), GMARK_TREE_OK);
  }
  EXPECT_EQ(gmark_tree_append_child(parent, s), GMARK_TREE_OK);
  return s;
}

} // namespace

// A frameset as the root element: the viewport's size, with its margins and transform (Chromium; Firefox does not draw one).
TEST(Frameset, AsTheRootElementIsTheViewportsSize) {
  Framed f(document("<body></body>"));
  GMARK_Tree_Node * html = f.p.el("html"), * top = gmark_tree_node_parent(html);
  ASSERT_EQ(gmark_tree_remove(html), GMARK_TREE_OK);
  GMARK_Tree_Node * s = scripted(f, top, "margin:20px 30px;width:10px;position:absolute;top:50px;transform:translate(1px,2px)");
  f.p.sync();
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_TRUE(f.cx.refused.features.empty());
  EXPECT_EQ(f.rects[s], R(30, 20, 1000, 600));
  EXPECT_EQ(f.at("#a").x, px(30));
  EXPECT_EQ(f.at("#b").w + f.at("#a").w, px(994));
}

// In a sticky inline box the frameset moves with it, as any block that breaks an inline box does.
TEST(Frameset, AStickyInlineBoxMovesOne) {
  Framed f(document("<body><div id=w><span id=i></span></div></body>", "body{margin:0}#w{height:3000px}#i{position:sticky;top:5px}"));
  scripted(f, f.p.el("#i"), "");
  f.p.sync();
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_TRUE(f.cx.refused.features.empty());
  GLAY_ScrollState at{};
  at.size = sizeof at;
  at.block_offset = U(100);
  size_t count = 0;
  const GLAY_Fragment * root = glay_layout_result_fragment(f.result);
  ASSERT_EQ(glay_fragment_sticky_shifts(root, &at, nullptr, 0, &count, &f.e), GLAY_OK);
  std::vector<GLAY_StickyShift> shifts(count);
  ASSERT_EQ(glay_fragment_sticky_shifts(root, &at, shifts.data(), count, &count, &f.e), GLAY_OK);
  bool moved = false;
  for (const GLAY_StickyShift & k : shifts) {
    const bool holder = glay_fragment_child_count(k.fragment) == 1 && glay_fragment_frameset(glay_fragment_child(k.fragment, 0));
    moved = moved || (holder && glay_unit_cmp(k.y, U(105)) == 0); // what is at 0 stays 5 under the top
  }
  EXPECT_TRUE(moved) << count;
}

// In the top layer it is positioned, whatever its `position` says, keeps the viewport's size, and takes its insets and margins.
TEST(Frameset, InTheTopLayerIsPlacedByItsInsets) {
  TopLayer top;
  Framed f(document("<body><div style='height:3000px'></div></body>", "body{margin:0}"), true, &top);
  GMARK_Tree_Node * s = scripted(f, f.p.el("body"), "position:fixed;width:20px;left:40px;top:30px;margin:11px");
  top.nodes.push_back(s);
  top.modal.push_back(false);
  f.p.sync();
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_TRUE(f.cx.refused.features.empty());
  EXPECT_EQ(f.rects[s], R(51, 41, 1000, 600));
}

// A frameset and a frame go along their offset paths, as other boxes (both pinned browsers).
TEST(Frameset, GoesAlongItsOffsetPath) {
  Framed f(document("<frameset id=s cols='30%,*' border=0><frame id=a><frame id=b></frameset>",
      "body,html{margin:0}#s{offset-path:path(\"M 100 100 L 200 100\");offset-distance:50px}"
      "#a{offset-path:path(\"M 0 0 L 9 0\")}"));
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_TRUE(f.cx.refused.features.empty());
  // Each is turned about its anchor, its center: the frameset's to (150, 100), the frame's to (0, 0) of the frameset.
  for (const auto & [id, x, y] : {std::tuple<const char *, double, double>{"#s", -350, -200}, {"#a", -150, -300}}) {
    const GLAY_FragmentTransform * m = glay_fragment_transform(f.fragments[f.p.el(id)]);
    ASSERT_NE(m, nullptr) << id;
    EXPECT_NEAR(m->m[12], x, 1e-6) << id;
    EXPECT_NEAR(m->m[13], y, 1e-6) << id;
  }
}

// No fragmentainer divides a frameset: it goes whole to the next column (Chromium).
TEST(Frameset, IsMonolithicInColumns) {
  Framed f(document("<frameset id=s><frame></frameset>", "html{columns:3;column-gap:0;width:600px;height:100px;column-fill:auto}"));
  ASSERT_EQ(f.lay(), GLAY_OK) << f.e.message;
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#s").h, px(600));
}

// CSS Ruby 1, 2.2 inlinifies what a ruby box holds, so a frameset in one, which only the DOM can put there, is on the line:
// as large as the viewport, its bottom margin edge on the baseline (it has none of its own), and its frames laid out in it.
// The annotation's text is not its base's: one that is would be hidden, and its base text that wraps after the frameset.
TEST(Frameset, AFramesetInARubyIsOnTheLine) {
  Framed f(document("<body><div id=d>X<ruby id=r>X<rt>p</rt></ruby></div></body>", "body{margin:0}#d{width:50px;font:10px/10px Ahem}"
                    "frameset{margin:0 0 3px 7px}"), false);
  GMARK_Tree_Node * s = nullptr, * frame = nullptr;
  ASSERT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frameset", &s), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_create_element(f.p.markup, GMARK_TREE_NS_HTML, nullptr, "frame", &frame), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(s, frame), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_insert_before(f.p.el("#r"), s, gmark_tree_node_first_child(f.p.el("#r"))), GMARK_TREE_OK);
  f.p.sync();
  ASSERT_EQ(f.lay(), GLAY_OK) << (f.e.message ? f.e.message : "");
  EXPECT_TRUE(f.cx.refused.features.empty());
  const Rect r = f.rects[s], in = f.rects[frame], ruby = f.rects[f.p.el("#r")];
  EXPECT_EQ(r.x, px(7));
  EXPECT_EQ(r.w, px(1000));
  EXPECT_EQ(r.h, px(600));
  EXPECT_EQ(in.w, px(1000));
  EXPECT_EQ(in.h, px(600));
  EXPECT_EQ(r.y + r.h + px(3), ruby.y + px(8)); // Ahem's ascent, 0.8em
}

// The borders are an item of the frameset over its background and under its frames, where there is a space for one. A frame
// has an item for the document it shows, which is the caller's to draw.
TEST(Frameset, TheBordersAreInThePaintList) {
  const auto items = [](const std::string & attributes, const std::string & style = "") {
    Framed f(document("<frameset id=s " + attributes + " style='background:red'><frame id=a style='background:red;border:1px solid;" + style + "'>"
                      "<frame></frameset>"));
    EXPECT_EQ(f.lay(), GLAY_OK);
    GLAY_PaintList * list = nullptr;
    EXPECT_EQ(glay_context_paint_list(f.cx.c, f.result, &list, nullptr), GLAY_OK);
    std::string out;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      const void * node = it->box ? glay_box_node(it->box) : nullptr;
      const char * name = node == f.p.el("#s") ? "s" : node == f.p.el("#a") ? "a" : nullptr;
      if (name && it->kind == GLAY_PAINT_DECORATIONS) {
        out += std::string(" background-") + name;
      }
      if (name && it->kind == GLAY_PAINT_CONTENT) {
        out += std::string(" document-") + name;
      }
      if (it->kind == GLAY_PAINT_FRAME_BORDERS) {
        EXPECT_EQ(glay_unit_to_raw(it->rect.width), px(1000));
        EXPECT_NE(glay_fragment_frameset(it->fragment), nullptr);
        out += std::string(" borders-") + (name ? name : "?");
      }
    }
    glay_paint_list_destroy(list);
    return out;
  };
  EXPECT_EQ(items("cols='*,*'"), " background-s borders-s background-a document-a");
  EXPECT_EQ(items("rows='*,*'"), " background-s borders-s background-a document-a");
  EXPECT_EQ(items(""), " background-s background-a document-a") << "one track each way";
  EXPECT_EQ(items("cols='*,*' frameborder=0"), " background-s background-a document-a");
  EXPECT_EQ(items("cols='*,*' border=0"), " background-s background-a document-a");
  EXPECT_EQ(items("cols='*,*'", "position:relative;z-index:-1"), " background-s borders-s background-a document-a") << "position says nothing";
}

// Lists and nesting stop at the limits, and what is within them takes memory and callbacks in proportion.
TEST(Frameset, HostileInputIsBounded) {
  const auto status = [](const std::string & html, const std::function<void(GLAY_Limits &)> & set, std::string * field) {
    Page p("", "", false, false, nullptr, nullptr, nullptr, nullptr, html.c_str());
    GLAY_Limits limits{};
    set(limits);
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    GLAY_Result r = glay_context_layout(c, &env, &res, &e);
    *field = e.field ? e.field : "";
    glay_layout_result_unref(res);
    glay_context_destroy(c);
    return r;
  };
  const auto repeat = [](const std::string & s, size_t n) {
    std::string out;
    for (size_t i = 0; i < n; i++) {
      out += s;
    }
    return out;
  };
  const auto same = [](GLAY_Limits &) {};
  std::string field;
  EXPECT_EQ(status(document("<frameset cols='" + repeat("1,", 65536) + "'><frame></frameset>"), same, &field), GLAY_OK) << field;
  EXPECT_EQ(status(document("<frameset cols='" + repeat("1,", 65537) + "'><frame></frameset>"), same, &field), GLAY_ERR_LIMIT);
  EXPECT_EQ(field, "max_grid_tracks");
  EXPECT_EQ(status(document("<frameset rows='" + repeat("1,", 65537) + "'><frame></frameset>"), same, &field), GLAY_ERR_LIMIT);
  EXPECT_EQ(field, "max_grid_tracks");
  const std::string nested = document(repeat("<frameset>", 100) + "<frame>" + repeat("</frameset>", 100));
  EXPECT_EQ(status(nested, same, &field), GLAY_OK) << field;
  EXPECT_EQ(status(nested, [](GLAY_Limits & l) { l.max_depth = 60; }, &field), GLAY_ERR_LIMIT);
  EXPECT_EQ(field, "max_depth");
  EXPECT_EQ(status(document("<frameset cols='" + repeat("1,", 100) + "'>" + repeat("<frame>", 100) + "</frameset>"),
                [](GLAY_Limits & l) { l.max_boxes = 50; }, &field), GLAY_ERR_LIMIT);
  EXPECT_EQ(field, "max_boxes");
}

namespace {

struct Counter {
  long count = 0, fail_at = -1, live = 0;
  size_t bytes = 0;
  bool take(size_t n) {
    bytes += n;
    return count++ != fail_at;
  }
  static void * m(void * c, size_t n) {
    Counter * b = static_cast<Counter *>(c);
    void * q = b->take(n) ? std::malloc(n ? n : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * z(void * c, size_t n, size_t size) {
    Counter * b = static_cast<Counter *>(c);
    void * q = b->take(n * size) ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * r(void * c, void * old, size_t n) {
    Counter * b = static_cast<Counter *>(c);
    void * q = b->take(n) ? std::realloc(old, n ? n : 1) : nullptr;
    b->live += !old && q;
    return q;
  }
  static void f(void * c, void * q) {
    static_cast<Counter *>(c)->live -= q != nullptr;
    std::free(q);
  }
};

GLAY_Result lay_with(Page & p, Counter & k, GLAY_Result * retry = nullptr) {
  GLAY_Allocator a{&k, Counter::m, Counter::z, Counter::r, Counter::f};
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  o.allocator = &a;
  GLAY_Context * c = nullptr;
  GLAY_Result r = glay_context_create(&o, &c, nullptr);
  if (r != GLAY_OK) {
    return r;
  }
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  r = glay_context_layout(c, &env, &res, nullptr);
  if (r != GLAY_OK && retry) {
    k.fail_at = -1;
    *retry = glay_context_layout(c, &env, &res, nullptr);
  }
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  return r;
}

} // namespace

TEST(Frameset, TheCostIsLinear) {
  const auto bytes = [](bool nest, size_t n) {
    std::string list, body, end;
    for (size_t i = 0; i < n; i++) {
      list += "1*,";
      body += nest ? "<frameset cols='1,2,3'><frame>" : "<frame>";
      end += nest ? "</frameset>" : "";
    }
    const std::string html = document(nest ? body + end : "<frameset cols='" + list + "'>" + body + "</frameset>");
    Page p("", "", false, false, nullptr, nullptr, nullptr, nullptr, html.c_str());
    Counter k;
    EXPECT_EQ(lay_with(p, k), GLAY_OK);
    EXPECT_EQ(k.live, 0);
    return static_cast<double>(k.bytes);
  };
  for (bool nest : {false, true}) {
    EXPECT_LT(bytes(nest, 400) / bytes(nest, 100), 4.5) << (nest ? "nested" : "side by side");
  }
}

TEST(Frameset, EveryAllocationMayFail) {
  Page p("", "", false, false, nullptr, nullptr, nullptr, nullptr,
      document("<frameset cols='1*,2*' rows='50%,*'><frame><frameset cols='*,*'><frame style='transform:rotate(3deg)'></frameset></frameset>").c_str());
  long ooms = 0;
  for (long at = 0;; at++) {
    Counter k;
    k.fail_at = at;
    GLAY_Result retry = GLAY_OK;
    GLAY_Result r = lay_with(p, k, &retry);
    EXPECT_EQ(k.live, 0) << "allocation " << at;
    EXPECT_EQ(retry, GLAY_OK) << "allocation " << at;
    if (r == GLAY_OK && k.count <= at) {
      break;
    }
    EXPECT_TRUE(r == GLAY_OK || r == GLAY_ERR_OOM) << "allocation " << at;
    ooms += r == GLAY_ERR_OOM;
    ASSERT_LT(at, 5000);
  }
  EXPECT_GT(ooms, 20);
}

// Any edit of a frameset, or of the viewport, leaves what a new context would make.
TEST(Frameset, RelayoutEqualsLayoutFromScratch) {
  const std::string html = document("<frameset id=a cols='*,*' rows='*,*'><frame id=b><frameset id=c rows='30%,*'><frame id=d>"
                                    "<frame id=e></frameset><frame id=f></frameset>",
      ".z{zoom:1.5} .m{margin:10px 20px} .t{transform:rotate(10deg)} .n{display:none} .h{visibility:hidden}");
  const char * const ids[] = {"#a", "#b", "#c", "#d", "#e", "#f"};
  const char * const lists[] = {"*,*", "100,*", "10%,20%,30%", "", "5,5,5,5", "junk,3*", "900,900"};
  const char * const classes[] = {"", "z", "m", "t", "n", "h", "z m"};
  const char * const borders[] = {"0", "3", "20", "x"};
  std::mt19937 rng(20261221);
  Framed live(html);
  const auto flat = [&](const Framed & f) {
    std::vector<double> out;
    for (const char * id : ids) {
      Rect r = f.at(id);
      out.insert(out.end(), {double(r.x), double(r.y), double(r.w), double(r.h)});
      auto it = f.fragments.find(f.p.el(id));
      const GLAY_FragmentTransform * t = it == f.fragments.end() ? nullptr : glay_fragment_transform(it->second);
      for (int i = 0; t && i < 16; i++) {
        out.push_back(t->m[i]);
      }
      if (const GLAY_FragmentFrameset * g = f.grid(id)) {
        out.push_back(glay_unit_to_raw(g->border_width));
        for (int v : sizes(g->columns, g->column_count)) {
          out.push_back(v);
        }
        for (int v : sizes(g->rows, g->row_count)) {
          out.push_back(v);
        }
      }
    }
    return out;
  };
  double w = 1000, h = 600;
  uint64_t version = 1;
  ASSERT_EQ(live.lay(w, h, version), GLAY_OK);
  std::vector<std::pair<std::string, std::pair<std::string, std::string>>> edits;
  size_t moved = 0;
  std::vector<double> last = flat(live);
  for (int step = 0; step < 400; step++) {
    const std::string id = ids[rng() % 6];
    std::string name, value;
    switch (rng() % 6) {
      case 0: w = 200 + int(rng() % 1000); h = 100 + int(rng() % 700); version++; break;
      case 1: name = "cols"; value = lists[rng() % 7]; break;
      case 2: name = "rows"; value = lists[rng() % 7]; break;
      case 3: name = "border"; value = borders[rng() % 4]; break;
      case 4: name = "frameborder"; value = rng() % 2 ? "1" : "0"; break;
      default: name = "class"; value = classes[rng() % 7]; break;
    }
    if (!name.empty()) {
      edits.push_back({id, {name, value}});
      ASSERT_EQ(gmark_tree_element_set_attribute(live.p.el(id.c_str()), nullptr, nullptr, name.c_str(), value.data(), value.size()), GMARK_TREE_OK);
      live.p.sync();
      const GLAY_Change change{live.p.el(id.c_str()), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(live.cx.c, &change, 1, nullptr), GLAY_OK);
    }
    ASSERT_EQ(live.lay(w, h, version), GLAY_OK) << (live.e.message ? live.e.message : "");
    Framed fresh(html);
    for (const auto & e : edits) {
      ASSERT_EQ(gmark_tree_element_set_attribute(fresh.p.el(e.first.c_str()), nullptr, nullptr, e.second.first.c_str(), e.second.second.data(),
                    e.second.second.size()), GMARK_TREE_OK);
    }
    fresh.p.sync();
    ASSERT_EQ(fresh.lay(w, h, 1), GLAY_OK);
    const std::vector<double> now = flat(live);
    ASSERT_EQ(now, flat(fresh)) << "step " << step;
    moved += now != last;
    last = now;
  }
  EXPECT_GT(moved, 100u) << "too few edits changed anything";
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
