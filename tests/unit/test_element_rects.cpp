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

// Where each element of a layout is (element_rects.h). What the pinned browsers answer is the corpus's (element-rects-*).

#include <ghoti.io/layout/element_rects.h>

#include "fragments.h"

#include <cstdlib>
#include <string>
#include <vector>

using namespace fragments;

namespace {

const std::string kBase = "body{margin:0;font:20px/20px Ahem} ";

std::string num(GLAY_Unit u) {
  return px(glay_unit_to_raw(u));
}

std::string of(const GLAY_ElementRects * rects, const Page & p, const char * selector) {
  size_t n = 7;
  const GLAY_ElementRect * r = glay_element_rects_of(rects, p.el(selector), &n);
  std::string out;
  EXPECT_EQ(r == nullptr, n == 0);
  for (size_t i = 0; i < n; i++) {
    out += (out.empty() ? "" : " ") + num(r[i].x) + "," + num(r[i].y) + "+" + num(r[i].width) + "x" + num(r[i].height) +
        (r[i].part == GLAY_FRAGMENT_REPEATED ? "r" : r[i].part == GLAY_FRAGMENT_CONTINUED ? "c" : "") + (r[i].undrawn ? "u" : "");
  }
  return out;
}

struct Rects {
  Page p;
  RecycledContext cx;
  GLAY_LayoutResult * r = nullptr;
  GLAY_ElementRects * x = nullptr;
  Rects(const std::string & body, const std::string & sheet = "") : p(body, kBase + sheet), cx(p) {
    const GLAY_Environment env = viewport(480, 288);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(cx.c, &env, &r, &e), GLAY_OK) << (e.field ? e.field : e.message ? e.message : "");
    if (r) {
      EXPECT_EQ(glay_context_element_rects(cx.c, r, nullptr, &x, &e), GLAY_OK) << (e.message ? e.message : "");
    }
  }
  Rects(const Rects &) = delete;
  Rects & operator=(const Rects &) = delete;
  ~Rects() {
    glay_element_rects_destroy(x);
    glay_layout_result_unref(r);
  }
  std::string at(const char * selector) const {
    return of(x, p, selector);
  }
};

TEST(ElementRects, AnInlineBoxHasOneForEachLine) {
  const Rects t("<div id=b><span id=s>XX XXXX</span></div>", "#b{width:100px}");
  EXPECT_EQ(t.at("#s"), "0,0+40x20 0,20+80x20");
  EXPECT_EQ(t.at("#b"), "0,0+100x40");
}

TEST(ElementRects, ABlockThatSplitsInlineBoxesIsARectangleOfEach) {
  const Rects t("<div id=b><span id=o><span id=p>XX<div id=d></div>X</span></span></div>", "#d{height:10px;width:50px}");
  EXPECT_EQ(t.at("#o"), "0,0+40x20 0,20+50x10 0,30+20x20");
  EXPECT_EQ(t.at("#p"), t.at("#o"));
  EXPECT_EQ(t.at("#d"), "0,20+50x10");
  EXPECT_EQ(t.at("#b"), "0,0+480x50");
}

TEST(ElementRects, AnElementWithNoBoxHasNone) {
  const Rects t("<span id=c>X</span><span id=n>X</span><div id=d><div id=e></div></div>", "#c{display:contents} #n{display:none} #d{display:none}");
  EXPECT_EQ(t.at("#c"), "");
  EXPECT_EQ(t.at("#n"), "");
  EXPECT_EQ(t.at("#e"), "");
  size_t n = 3;
  EXPECT_EQ(glay_element_rects_of(nullptr, t.p.el("#c"), &n), nullptr);
  EXPECT_EQ(n, 0u);
  EXPECT_EQ(glay_element_rects_of(t.x, t.p.el("#c"), nullptr), nullptr);
}

TEST(ElementRects, ABreakHasARectangleOfNoWidthWhereItsLineBreaks) {
  const struct {
    const char * body;
    const char * at;
  } cases[] = {
      {"XX<br id=a>YY", "40,0+0x20"},
      {"XX<br><br id=a>Y", "0,20+0x20"},
      {"<br id=a>Y", "0,0+0x20"},
      {"XX <br id=a>YY", "40,0+0x20"},                                                         // the space before it is gone
      {"<div style='white-space:pre'>XX   <br id=a></div>", "100,0+0x20"},                     // a kept one is not
      {"<div dir=rtl>XX<br id=a>YY</div>", "440,0+0x20"},
      {"<div style='text-align:center'><br id=a></div>", "240,0+0x20"},
      {"<div style='writing-mode:vertical-rl;width:100px'>XX<br id=a></div>", "80,40+20x0"},
      {"<div style='writing-mode:vertical-lr;width:100px'>XX<br id=a></div>", "0,40+20x0"},
      {"<div style='writing-mode:sideways-lr;width:100px;height:100px'>XX<br id=a></div>", "0,60+20x0"},
      {"XX<br id=a style='margin:5px;padding:4px;border:3px solid;position:relative;left:7px;transform:translate(3px,3px)'>", "40,0+0x20"},
      {"XX<br id=a style='font-size:40px;line-height:50px'>", "40,0+0x20"},                    // its own font has no part
      {"<div style='line-height:40px'>XX<br id=a></div>", "40,10+0x20"},                       // the content area, not the line
      {"XX<span style='position:relative;left:7px;top:3px'>X<br id=a></span>", "67,3+0x20"},  // moved with what it is in
      {"<span style='display:inline-block;transform:translate(7px,3px)'>XX<br id=a></span>", "47,3+0x20"},
      {"<div style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:1;overflow:hidden'>X<br>Y<br id=a>Z</div>", "20,20+0x20u"},
      {"XX<br id=a style='display:none'>", ""},
      {"XX<wbr id=a>YY", ""},
  };
  for (const auto & c : cases) {
    const Rects t(c.body);
    EXPECT_EQ(t.at("#a"), c.at) << c.body;
  }
}

TEST(ElementRects, RelativeOffsetsAndTransformsAreApplied) {
  const Rects t("<div id=r><div id=i></div></div><div id=t><div id=u></div></div>",
      "#r{position:relative;left:8px;top:6px;height:10px} #i{width:5px;height:5px} "
      "#t{width:30px;height:10px;transform:translate(10px,4px) scale(2);transform-origin:0 0} #u{margin-left:5px;width:5px;height:5px}");
  EXPECT_EQ(t.at("#r"), "8,6+480x10");
  EXPECT_EQ(t.at("#i"), "8,6+5x5");
  EXPECT_EQ(t.at("#t"), "10,14+60x20");
  EXPECT_EQ(t.at("#u"), "20,14+10x10");
}

TEST(ElementRects, StickyBoxesAreWhereTheInitialScrollPositionPutsThem) {
  const Rects t("<div id=s><div style='height:30px'></div><div id=k></div><div style='height:200px'></div></div>"
                "<div style='height:600px'></div><div id=f></div>",
      "#s{overflow:auto;height:100px} #k{position:sticky;top:50px;height:10px} #f{position:sticky;bottom:0;height:20px}");
  EXPECT_EQ(t.at("#k"), "0,50+480x10");
  EXPECT_EQ(t.at("#f"), "0,268+480x20");
}

TEST(ElementRects, ABoxAnchoredToAStickyOneMovesWithIt) {
  const Rects t("<div id=a></div><div id=p></div><div style='height:600px'></div>",
      "#a{position:sticky;top:50px;anchor-name:--a;width:20px;height:20px} "
      "#p{position:absolute;position-anchor:--a;top:anchor(bottom);left:0;width:10px;height:10px}");
  EXPECT_EQ(t.at("#a"), "0,50+20x20");
  EXPECT_EQ(t.at("#p"), "0,70+10x10");
}

TEST(ElementRects, ABoxPastALineClampIsUndrawn) {
  const Rects t("<div id=c><div>X</div><div id=d>X</div></div>", "#c{display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:1;overflow:hidden}");
  EXPECT_EQ(t.at("#d"), "0,20+480x20u");
}

TEST(ElementRects, EachPageHasItsPartAndItsRepeatedHeader) {
  const std::string row = "<tr><td></td></tr>";
  Page p("<div id=a></div><table><thead><tr><th><span id=h>XXX</span></th></tr></thead><tbody id=g>" + row + row + row + "</tbody></table>",
      kBase + "@page{size:300px 200px;margin:10px} #a{height:250px} thead{break-inside:avoid} table{border-spacing:0} td,th{padding:0;text-align:left} td{height:60px} tr{break-inside:avoid}");
  Context cx(p);
  const GLAY_Environment env = viewport(480, 288);
  std::vector<GLAY_Page> pages;
  std::string a, h;
  while (pages.size() < 8 && (pages.empty() || pages.back().next)) {
    GLAY_PageInput in{};
    GLAY_Page page{};
    GLAY_Error e{};
    in.size = sizeof in;
    page.size = sizeof page;
    in.number = static_cast<uint32_t>(pages.size() + 1);
    in.width = in.height = U(400);
    in.after = pages.empty() ? nullptr : pages.back().next;
    ASSERT_EQ(glay_context_layout_page(cx.c, &in, &env, &page, &e), GLAY_OK) << (e.message ? e.message : "");
    pages.push_back(page);
  }
  for (const GLAY_Page & page : pages) {
    GLAY_ElementRects * x = nullptr;
    ASSERT_EQ(glay_context_element_rects(cx.c, page.result, nullptr, &x, nullptr), GLAY_OK);
    a += of(x, p, "#a") + ";";
    h += of(x, p, "#h") + ";";
    glay_element_rects_destroy(x);
  }
  EXPECT_EQ(a, "10,10+280x180;10,10+280x70c;;");
  EXPECT_EQ(h, ";10,80+60x20;10,10+60x20r;");
  for (GLAY_Page & page : pages) {
    glay_page_release(&page);
  }
}

struct Failing {
  long count = 0, fail_at = -1, live = 0;
  bool take() {
    return count++ != fail_at;
  }
  static void * m(void * c, size_t n) {
    Failing * f = static_cast<Failing *>(c);
    void * q = f->take() ? std::malloc(n ? n : 1) : nullptr;
    f->live += q != nullptr;
    return q;
  }
  static void * z(void * c, size_t n, size_t size) {
    Failing * f = static_cast<Failing *>(c);
    void * q = f->take() ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
    f->live += q != nullptr;
    return q;
  }
  static void * r(void * c, void * old, size_t n) {
    Failing * f = static_cast<Failing *>(c);
    void * q = f->take() ? std::realloc(old, n ? n : 1) : nullptr;
    f->live += !old && q;
    return q;
  }
  static void f(void * c, void * q) {
    static_cast<Failing *>(c)->live -= q != nullptr;
    std::free(q);
  }
};

TEST(ElementRects, EveryAllocationMayFail) {
  const Rects t("<div id=a></div><div id=p></div><div style='transform:scale(2)'><span id=s>X<div></div></span></div><div style='height:600px'></div>",
      "#a{position:sticky;top:50px;anchor-name:--a;height:20px} #p{position:absolute;position-anchor:--a;top:anchor(bottom);height:10px}");
  Failing budget;
  const GLAY_Allocator allocator = {&budget, Failing::m, Failing::z, Failing::r, Failing::f};
  GLAY_Result got = GLAY_ERR_OOM;
  long k = 0;
  for (; got != GLAY_OK && k < 100; k++) {
    budget.count = 0;
    budget.fail_at = k;
    GLAY_ElementRects * x = nullptr;
    GLAY_Error e{};
    got = glay_context_element_rects(t.cx.c, t.r, &allocator, &x, &e);
    if (got != GLAY_OK) {
      EXPECT_EQ(got, GLAY_ERR_OOM) << k;
      EXPECT_EQ(x, nullptr) << k;
    }
    else {
      EXPECT_EQ(of(x, t.p, "#s"), of(t.x, t.p, "#s"));
      glay_element_rects_destroy(x);
    }
    EXPECT_EQ(budget.live, 0) << k;
  }
  EXPECT_EQ(got, GLAY_OK);
  EXPECT_GT(k, 8);
}

TEST(ElementRects, NothingToReadIsInvalid) {
  const Rects t("<div></div>");
  GLAY_ElementRects * x = t.x;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_element_rects(nullptr, t.r, nullptr, &x, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "context");
  EXPECT_EQ(x, nullptr);
  EXPECT_EQ(glay_context_element_rects(t.cx.c, nullptr, nullptr, &x, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "result");
  EXPECT_EQ(glay_context_element_rects(t.cx.c, t.r, nullptr, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "out");
  glay_element_rects_destroy(nullptr);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
