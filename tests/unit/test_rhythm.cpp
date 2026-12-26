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

// Vertical rhythm (CSS Rhythmic Sizing 1; design.md §12, "Vertical rhythm"). No browser of today has any of it, so every
// expected length is worked by hand from the text. Text is set in Ahem (every glyph a 1em square, 0.8em over the baseline).

#include "test_helpers.h"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include "../../src/core/fragment_internal.h"
#include "../../src/flow/flow_internal.h"
}

#include "fragments.h"

namespace {

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  const GLAY_Fragment * icb() const {
    return glay_layout_result_fragment(result);
  }
  // The fragment of `node`'s box (its first, or its `pseudo`'s), and where its border box lies in the ICB
  // (horizontal-tb ltr only).
  const GLAY_Fragment * find(const void * node, int32_t * x = nullptr, int32_t * y = nullptr,
      GLAY_Pseudo pseudo = GLAY_PSEUDO_NONE) const {
    return walk(icb(), node, pseudo, 0, 0, x, y);
  }
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node, GLAY_Pseudo pseudo, int32_t ox, int32_t oy,
      int32_t * x, int32_t * y) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      int32_t kx = ox + glay_unit_to_raw(o.inline_offset), ky = oy + glay_unit_to_raw(o.block_offset);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == pseudo) {
        if (x) {
          *x = kx;
        }
        if (y) {
          *y = ky;
        }
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node, pseudo, kx, ky, x, y)) {
        return r;
      }
    }
    return nullptr;
  }
  double y(const void * node) const {
    int32_t x = 0, y = 0;
    return find(node, &x, &y) ? y / 64.0 : -1;
  }
};

void lay(Context & cx, Laid & out, const GLAY_ViewSource * view = nullptr, uint64_t version = 1) {
  GLAY_Error err{};
  GLAY_Environment e = viewport();
  e.version = version;
  e.scrollbar_thickness = U(15);
  e.scrollbar_thin_thickness = U(10);
  e.view = view;
  GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

double W(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).inline_size) : -1;
}
double H(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).block_size) : -1;
}


// Where a box is and what is around it: its border box's top and height, and its used margins and padding there.
struct At {
  double y, height, margin_top, margin_bottom, padding_top, padding_bottom;
  bool operator==(const At & o) const {
    return y == o.y && height == o.height && margin_top == o.margin_top && margin_bottom == o.margin_bottom &&
           padding_top == o.padding_top && padding_bottom == o.padding_bottom;
  }
};
std::ostream & operator<<(std::ostream & o, const At & a) {
  return o << "{y " << a.y << ", height " << a.height << ", margins " << a.margin_top << " " << a.margin_bottom << ", padding "
           << a.padding_top << " " << a.padding_bottom << "}";
}

// The parent's record of `node`'s box, which has its used margins.
const GLAY_UsedEdges * used_of(const GLAY_Fragment * f, const void * node) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node && !glay_box_anonymous(b)) {
      return glay__fragment_child_used(f, i);
    }
    if (const GLAY_UsedEdges * u = used_of(k, node)) {
      return u;
    }
  }
  return nullptr;
}

At at(const Laid & l, const void * node) {
  int32_t x = 0, y = 0;
  const GLAY_Fragment * f = l.find(node, &x, &y);
  if (!f) {
    return {-1, -1, -1, -1, -1, -1};
  }
  const GLAY_UsedEdges * m = used_of(l.icb(), node);
  GLAY_Unit p[4] = {};
  glay__fragment_padding(f, p);
  return {y / 64.0, H(f), m ? glay_unit_to_px(m->margin[0]) : 0, m ? glay_unit_to_px(m->margin[2]) : 0, glay_unit_to_px(p[0]),
      glay_unit_to_px(p[2])};
}

const std::string kBase = "body{font:20px/1 Ahem} body>*{display:block} .k{height:10px} ";

// The box #a of `body` under `sheet`.
At one(const std::string & sheet, const std::string & body = "<div id=a></div><div id=b class=k></div>", const char * which = "#a") {
  Page p(body, kBase + sheet);
  Context cx(p);
  Laid l;
  lay(cx, l);
  return l.result ? at(l, p.el(which)) : At{-2, -2, -2, -2, -2, -2};
}

} // namespace

// ---- block-step-round ----

TEST(Rhythm, RoundsASizeUpDownOrToTheNearest) {
  struct Case {
    int64_t size, step, up, down, nearest;
  };
  for (const Case & c : std::vector<Case>{{51, 50, 49, -1, -1}, {50, 50, 0, 0, 0}, {75, 50, 25, -25, 25}, {74, 50, 26, -24, -24},
           {100, 50, 0, 0, 0}, {10, 50, 40, -10, -10}, {25, 50, 25, -25, 25},
           {0, 50, 50, 0, 0},        // no size takes a step where it is rounded up
           {-10, 50, 60, -40, 10},   // and so does less than none
           {-50, 50, 100, 0, 0}, {7, 0, 0, 0, 0}}) {
    EXPECT_EQ(glay__rhythm_round(c.size, c.step, GLAY_STEP_UP), c.up) << c.size;
    EXPECT_EQ(glay__rhythm_round(c.size, c.step, GLAY_STEP_DOWN), c.down) << c.size;
    EXPECT_EQ(glay__rhythm_round(c.size, c.step, GLAY_STEP_NEAREST), c.nearest) << c.size;
  }
}

// ---- block-step-insert: margin-box ----

TEST(Rhythm, MarginsTakeTheSpaceOnBothSidesOfTheBox) {
  // 60 is rounded to 100: 20 more on each side.
  EXPECT_EQ(one("#a{height:60px;block-step-size:100px}"), (At{20, 60, 20, 20, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step-size:100px}", "<div id=a></div><div id=b class=k></div>", "#b"), (At{100, 10, 0, 0, 0, 0}));
  // Its padding, border and margins are in the outer size: 40 + 2 * (3 + 2 + 5) is 60.
  EXPECT_EQ(one("#a{height:40px;padding:3px;border:2px solid;margin:5px;block-step-size:100px}"), (At{25, 50, 25, 25, 3, 3}));
  // A box of no size takes one step, and one that is a multiple nothing.
  EXPECT_EQ(one("#a{block-step-size:100px}"), (At{50, 0, 50, 50, 0, 0}));
  EXPECT_EQ(one("#a{height:200px;block-step-size:100px}"), (At{0, 200, 0, 0, 0, 0}));
  // `none`, and a step of zero, round nothing.
  EXPECT_EQ(one("#a{height:60px;block-step-size:none}"), (At{0, 60, 0, 0, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step-size:0}"), (At{0, 60, 0, 0, 0, 0}));
  // A step in `em`, zoomed: 2em is 40px, 80 at twice the size; the box is 120 high, and is given 40.
  EXPECT_EQ(one("#a{height:60px;block-step-size:2em;zoom:2}"), (At{20, 120, 20, 20, 0, 0}));
}

TEST(Rhythm, AlignAndRoundSayWhereTheSpaceGoes) {
  EXPECT_EQ(one("#a{height:60px;block-step:100px start}"), (At{0, 60, 0, 40, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step:100px end}"), (At{40, 60, 40, 0, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step:100px center}"), (At{20, 60, 20, 20, 0, 0}));
  // `auto`: what `align-self` is where that is `start`, `end` or `center`.
  EXPECT_EQ(one("#a{height:60px;block-step:100px;align-self:start}"), (At{0, 60, 0, 40, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step:100px;align-self:end}"), (At{40, 60, 40, 0, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step:100px;align-self:stretch}"), (At{20, 60, 20, 20, 0, 0}));
  EXPECT_EQ(one("#a{height:60px;block-step:100px start;align-self:end}"), (At{0, 60, 0, 40, 0, 0}));
  // 130 down to 100, and to the nearest; 150 is as near to 200.
  EXPECT_EQ(one("#a{height:130px;block-step:100px down}"), (At{-15, 130, -15, -15, 0, 0}));
  EXPECT_EQ(one("#a{height:130px;block-step:100px nearest end}"), (At{-30, 130, -30, 0, 0, 0}));
  EXPECT_EQ(one("#a{height:150px;block-step:100px nearest}"), (At{25, 150, 25, 25, 0, 0}));
}

TEST(Rhythm, OnlyItsOwnMarginsCountWhereMarginsCollapse) {
  // 60 with its own 10 above is 70, rounded to 100 by 15 a side; its 25 then collapses with the 30 before it.
  const char * body = "<div id=z></div><div id=a><div id=in></div></div><div id=b class=k></div>";
  const std::string sheet = "#z{height:10px;margin-bottom:30px} #a{margin-top:10px;block-step-size:100px} #in{height:60px;margin:0}";
  EXPECT_EQ(one(sheet, body), (At{40, 60, 25, 15, 0, 0}));
  EXPECT_EQ(one(sheet, body, "#b"), (At{115, 10, 0, 0, 0, 0}));
  // It is a formatting context of its own: its child's margins stay in it. 10 + 60 + 10 is 80, and takes 10 a side.
  const std::string kept = "#a{block-step-size:100px} #in{height:60px;margin:10px 0}";
  EXPECT_EQ(one(kept, "<div id=a><div id=in></div></div>"), (At{10, 80, 10, 10, 0, 0}));
  // The first child's margin, with what it is given, collapses through its parent.
  EXPECT_EQ(one("#a{height:60px;block-step-size:100px}", "<div id=p><div id=a></div></div>", "#p"), (At{20, 60, 0, 0, 0, 0}));
}

TEST(Rhythm, ReplacedBoxesAndTablesAreStepped) {
  EXPECT_EQ(one("#a{width:60px;height:60px;block-step-size:100px}", "<canvas id=a></canvas>"), (At{20, 60, 20, 20, 0, 0}));
  // Padding around it, and a content box for the picture to fill.
  EXPECT_EQ(one("#a{width:60px;height:60px;block-step:100px padding-box}", "<canvas id=a></canvas>"), (At{0, 100, 0, 0, 20, 20}));
  EXPECT_EQ(one("#a{width:60px;height:60px;block-step:100px content-box}", "<canvas id=a></canvas>"), (At{0, 100, 0, 0, 0, 0}));
  // Of an atomic inline nothing is rounded: the line is 60 high and the strut's descent, 4.
  EXPECT_EQ(one("#a{display:inline-block;height:60px;block-step-size:100px}", "<div id=p><span id=a></span></div>", "#p"),
      (At{0, 64, 0, 0, 0, 0}));
  // Nor of a flex item, a float or an absolutely positioned box: none is block-level in a block formatting context.
  EXPECT_EQ(one("#p{display:flex} #a{height:60px;block-step-size:100px}", "<div id=p><div id=a></div></div>", "#p"), (At{0, 60, 0, 0, 0, 0}));
  EXPECT_EQ(one("#a{float:left;height:60px;width:10px;block-step-size:100px}"), (At{0, 60, 0, 0, 0, 0}));
  EXPECT_EQ(one("#a{position:absolute;height:60px;block-step-size:100px}"), (At{0, 60, 0, 0, 0, 0}));
  for (const char * kind : {"padding-box", "content-box"}) {
    const std::string inside = std::string("#a{height:60px;block-step:100px ") + kind + "} ";
    EXPECT_EQ(one("#p{display:flex} " + inside, "<div id=p><div id=a></div></div>").height, 60) << kind;
    EXPECT_EQ(one("#a{float:left;width:10px} " + inside).height, 60) << kind;
    EXPECT_EQ(one("#a{position:absolute} " + inside).height, 60) << kind;
    EXPECT_EQ(one("#a{display:inline-block} " + inside, "<div id=p><span id=a></span></div>").height, 60) << kind;
  }
  // An anonymous block box has its parent's style and no step of its own: the parent alone is 100 with its margins.
  EXPECT_EQ(one("#a{block-step-size:100px}", "<div id=a>XX<div id=q></div></div>"), (At{40, 20, 40, 40, 0, 0}));
}

// ---- padding-box and content-box ----

TEST(Rhythm, ATableTakesTheSpaceInsideItsBorder) {
  const std::string base = "#a{display:table;border-spacing:0} td{padding:0;vertical-align:top} #in{height:40px} caption{height:20px} ";
  const std::string body = "<table id=a><tr><td id=t><div id=in></div></table><div id=b class=k></div>";
  const std::string caption = "<table id=a><caption id=c></caption><tr><td id=t><div id=in></div></table><div id=b class=k></div>";
  const auto of = [&](const std::string & sheet, const char * which, const std::string & html) { return one(base + sheet, html, which); };
  // 40 of rows: 60 more, half on either side, and what follows is below it.
  EXPECT_EQ(of("#a{block-step:100px padding-box}", "#a", body), (At{0, 100, 0, 0, 0, 0})) << "the wrapper: the padding is the box's in it";
  EXPECT_EQ(of("#a{block-step:100px padding-box}", "#t", body), (At{30, 40, 0, 0, 0, 0}));
  EXPECT_EQ(of("#a{block-step:100px padding-box}", "#b", body).y, 100);
  EXPECT_EQ(of("#a{block-step:100px padding-box start}", "#t", body).y, 0);
  EXPECT_EQ(of("#a{padding:10px 0 0;block-step:100px padding-box end}", "#t", body), (At{60, 40, 0, 0, 0, 0}));
  // In the content box it is the rows'.
  EXPECT_EQ(of("#a{block-step:100px content-box}", "#a", body), (At{0, 100, 0, 0, 0, 0}));
  EXPECT_EQ(of("#a{block-step:100px content-box}", "#t", body), (At{0, 100, 0, 0, 0, 0}));
  // The outer size is the wrapper's, with its caption of 20 and margins of 5 and 5: 70, so that 30 more make 70 of rows.
  EXPECT_EQ(of("#a{margin:5px 0;block-step:100px content-box}", "#t", caption), (At{25, 70, 0, 0, 0, 0}));
  EXPECT_EQ(of("#a{margin:5px 0;block-step:100px content-box}", "#b", caption).y, 100);
  EXPECT_EQ(of("#a{margin:5px 0;block-step:100px padding-box}", "#t", caption), (At{40, 40, 0, 0, 0, 0}));
  // On top of its `height`, which holds the padding it has without: 60, with rows of 40 between 10 and 10.
  EXPECT_EQ(of("#a{box-sizing:border-box;height:60px;padding:10px 0;block-step:100px padding-box}", "#t", body), (At{30, 40, 0, 0, 0, 0}));
  EXPECT_EQ(of("#in{height:20px} #a{box-sizing:border-box;height:80px;padding:10px 0;block-step:150px padding-box}", "#t", body), (At{45, 60, 0, 0, 0, 0}))
      << "of 80 the rows have 60, and the 70 more are round them";
  // No padding where borders collapse.
  EXPECT_EQ(of("#a{border-collapse:collapse;block-step:100px padding-box}", "#t", body), (At{0, 100, 0, 0, 0, 0}));
  // Down, from 140 to 100; but the rows keep the 40 they need, though that is no multiple of 30.
  EXPECT_EQ(of("#a{height:140px;block-step:100px content-box down}", "#t", body).height, 100);
  EXPECT_EQ(of("#a{block-step:30px content-box down}", "#a", body).height, 40);
  EXPECT_EQ(of("#a{padding:15px 0;block-step:50px padding-box down}", "#t", body), (At{5, 40, 0, 0, 0, 0}));
  EXPECT_EQ(of("#a{padding:15px 0;block-step:50px padding-box down}", "#b", body).y, 50);
  // One that lies across has its columns along the step: where the cell is along them, and how long it is.
  const auto cell = [&](const std::string & rule) {
    Page p(body, kBase + base + "#a{writing-mode:vertical-rl;" + rule + "}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    int32_t x = 0, y = 0;
    const GLAY_Fragment * f = l.result ? l.find(p.el("#t"), &x, &y) : nullptr;
    return f ? std::make_pair(x / 64.0, glay_unit_to_px(glay_fragment_size(f).inline_size)) : std::make_pair(-1.0, -1.0);
  };
  using Along = std::pair<double, double>;
  EXPECT_EQ(cell(""), (Along{0, 40}));
  EXPECT_EQ(cell("block-step:100px content-box"), (Along{0, 100}));
  EXPECT_EQ(cell("block-step:100px padding-box"), (Along{30, 40}));
  EXPECT_EQ(cell("block-step:100px padding-box end"), (Along{60, 40}));
  // The start is the containing block's, which is the end of these columns.
  EXPECT_EQ(cell("direction:rtl;block-step:100px padding-box end"), (Along{0, 40}));
  EXPECT_EQ(of("#a{writing-mode:vertical-rl;block-step:100px content-box}", "#b", body).y, 100);
}

TEST(Rhythm, PaddingTakesTheSpaceInsideTheBorder) {
  // 40 of content, 10 of padding: 50 more.
  const char * body = "<div id=a><div id=in></div></div>";
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0 0;block-step:100px padding-box}", body), (At{0, 100, 0, 0, 35, 25}));
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0 0;block-step:100px padding-box}", body, "#in"), (At{35, 40, 0, 0, 0, 0}));
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0 0;block-step:100px padding-box end}", body), (At{0, 100, 0, 0, 60, 0}));
  // The outer size is rounded, so the margins count: 40 and 20 of margins take 40.
  EXPECT_EQ(one("#in{height:40px} #a{margin:10px 0;block-step:100px padding-box start}", body), (At{10, 80, 10, 10, 0, 40}));
  // Taken from the padding first, and what that has not from the content: 40 + 30 + 10 + 40 is 120, down to 100.
  EXPECT_EQ(one("#in{height:40px} #a{padding:30px 0 10px;border:20px solid;block-step:100px padding-box down}", body),
      (At{0, 100, 0, 0, 20, 0}));
  EXPECT_EQ(one("#in{height:40px} #a{padding:30px 0 5px;border:20px solid;block-step:100px padding-box down}", body),
      (At{0, 100, 0, 0, 20, 0})); // 115: 7.5 of the 5 there are, and 2.5 more of the other side
  EXPECT_EQ(one("#in{height:40px} #a{padding:5px 0 30px;border:20px solid;block-step:100px padding-box down}", body),
      (At{0, 100, 0, 0, 0, 20}));
  // `auto` follows `align-content` where that says something.
  EXPECT_EQ(one("#in{height:40px} #a{block-step:100px padding-box;align-content:end}", body), (At{0, 100, 0, 0, 60, 0}));
  EXPECT_EQ(one("#in{height:40px} #a{height:90px;padding:4px 0;block-step:50px padding-box down}", body), (At{0, 50, 0, 0, 0, 0}));
}

TEST(Rhythm, TheContentBoxTakesTheSpace) {
  const char * body = "<div id=a><div id=in></div></div>";
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0;block-step:100px content-box}", body), (At{0, 100, 0, 0, 10, 10}));
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0;block-step:100px content-box}", body, "#in").y, 30);
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0;block-step:100px content-box start}", body, "#in").y, 10);
  EXPECT_EQ(one("#in{height:40px} #a{padding:10px 0;block-step:100px content-box end}", body, "#in").y, 50);
  // `align-content` aligns the content in the box as it is then.
  EXPECT_EQ(one("#in{height:40px} #a{block-step:100px content-box start;align-content:end}", body, "#in").y, 60);
  // Content with less room than it had overflows at the end.
  EXPECT_EQ(one("#in{height:140px} #a{block-step:100px content-box down}", body), (At{0, 100, 0, 0, 0, 0}));
  EXPECT_EQ(one("#in{height:140px} #a{block-step:100px content-box down}", body, "#in").y, 0);
}

TEST(Rhythm, AFlexOrGridContainersItemsAreLaidOutInTheSizeItIsGiven) {
  const char * body = "<div id=a><div id=in></div></div>";
  for (const char * display : {"flex", "grid"}) {
    const std::string d = std::string("#a{padding:10px 0;block-step:100px content-box;display:") + display + "}";
    EXPECT_EQ(one("#in{min-height:40px}" + d, body), (At{0, 100, 0, 0, 10, 10})) << display;
    EXPECT_EQ(one("#in{min-height:40px}" + d, body, "#in").height, 80) << "stretched " << display;
    EXPECT_EQ(one("#in{height:40px} #a{align-items:end;align-content:end}" + d, body, "#in").y, 50) << display;
    EXPECT_EQ(one("#in{height:40px} #a{height:50px;align-items:end;align-content:end}" + d, body, "#in").y, 50) << display;
    EXPECT_EQ(one("#in{height:40px} #a{height:50px;overflow-x:scroll}" + d, body).height, 100) << display;
  }
  EXPECT_EQ(one("#a{display:flex;block-step:100px padding-box} #in{height:40px}", body), (At{0, 100, 0, 0, 30, 30}));
  EXPECT_EQ(one("#a{display:flex;block-step:100px padding-box} #in{height:40px}", body, "#in").y, 30);
}

TEST(Rhythm, AnOrthogonalBoxIsSteppedInItsContainersAxis) {
  // Vertical text in a horizontal page: 60 high, 20 wide.
  const char * body = "<div id=a>XXX</div>";
  const auto it = [&](const std::string & step) { return one("#a{writing-mode:vertical-rl;padding:5px 0 0;height:55px;block-step:" + step + "}", body); };
  EXPECT_EQ(it("100px").y, 20);
  EXPECT_EQ(it("100px").margin_bottom, 20);
  Page p(body, kBase + "#a{writing-mode:vertical-rl;padding:5px 0 0;height:55px;block-step:100px padding-box start}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * f = l.find(p.el("#a"));
  ASSERT_NE(f, nullptr);
  EXPECT_EQ(W(f), 100) << "its inline size is the page's block axis";
  GLAY_Unit pad[4];
  glay__fragment_padding(f, pad);
  EXPECT_EQ(glay_unit_to_px(pad[0]), 5);
  EXPECT_EQ(glay_unit_to_px(pad[2]), 40);
}

// ---- floats ----

TEST(Rhythm, ABoxBesideAFloatIsPlacedWithItsNewMargin) {
  // The float is 50 high. The box would be 60 high at the top, beside it; with 20 above it still is. Its outer size is 100.
  const char * body = "<div id=f></div><div id=a><div id=in></div></div><div id=b class=k></div>";
  const std::string sheet = "#f{float:left;width:100px;height:50px} #in{height:60px} ";
  EXPECT_EQ(one(sheet + "#a{block-step-size:100px}", body), (At{20, 60, 20, 20, 0, 0}));
  EXPECT_EQ(one(sheet + "#a{block-step-size:100px}", body, "#b").y, 100);
  // Text that floats leave half the width is twice as high: 2 lines of 20 become 4. What goes before the box was found
  // without them (100 - 40, half: 30), and what goes after it is the rest (100 - 80 - 30).
  const std::string text = "body{width:200px} #f{float:left;width:100px;height:300px} ";
  const char * words = "<div id=f></div><div id=a>XXXX XXXX XXXX XXXX</div><div id=b class=k></div>";
  EXPECT_EQ(one(text + "#a{block-step-size:100px}", words), (At{30, 80, 30, -10, 0, 0}));
  EXPECT_EQ(one(text + "#a{block-step-size:100px}", words, "#b").y, 100);
  // Clearance is what puts the box under the float, whatever its margin.
  EXPECT_EQ(one(sheet + "#a{clear:left;block-step-size:100px}", body).y, 50);
  // The start a leading box settles for its parent has the new margin in it, and the float in the text after it too.
  EXPECT_EQ(one("#g{float:left;width:10px;height:10px} #a{height:60px;block-step-size:100px}",
                "<div id=p><div id=a></div><div id=q><div id=g></div>X</div></div>", "#g").y, 100);
}

// How much is laid out: nested boxes with a step are each laid out once, and a box beside floats at most once more than the
// widths it is tried at.
TEST(Rhythm, NestedStepsAreLaidOutOnce) {
  const auto layouts = [](int depth, const std::string & step) {
    std::string body, end;
    for (int i = 0; i < depth; i++) {
      body += "<div class=s>";
      end += "</div>";
    }
    Page p(body + "X" + end, kBase + ".s{" + step + "}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    return glay_context_stats(cx.c).layouts;
  };
  for (const char * step : {"block-step-size:30px", "block-step:30px padding-box", "block-step:30px content-box"}) {
    const uint64_t none = layouts(40, ""), some = layouts(40, step);
    EXPECT_LE(some, none + 2) << step;
  }
  // A percentage height in a container whose size the step makes definite is asked for in both of its layouts.
  const auto chain = [](int depth, const std::string & step) {
    std::string body, end;
    for (int i = 0; i < depth; i++) {
      body += "<div class=g><div class=i>";
      end += "</div></div>";
    }
    Page p(body + "X" + end, kBase + ".g{display:grid} .g .g{height:100%} .g{" + step + "}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    return glay_context_stats(cx.c).layouts;
  };
  EXPECT_LE(chain(16, "block-step:30px content-box"), 4 * chain(16, "")) << chain(8, "block-step:30px content-box");
  const uint64_t ten = layouts(10, "display:grid;block-step:30px content-box"), twenty = layouts(20, "display:grid;block-step:30px content-box");
  EXPECT_LE(twenty, 4 * ten) << "ten " << ten;
}

TEST(Rhythm, TheRootsMarginsTakeItsSpace) {
  EXPECT_EQ(one("html{height:60px;block-step-size:100px}", "", "html"), (At{20, 60, 20, 20, 0, 0}));
  EXPECT_EQ(one("html{height:60px;block-step:100px padding-box}", "", "html"), (At{0, 100, 0, 0, 20, 20}));
}

// ---- line-height-step ----

TEST(Rhythm, LineBoxesAreMultiplesOfTheLinesStep) {
  // Lines of 20 on a step of 30: 5 more on each side.
  EXPECT_EQ(one("#a{line-height-step:30px}", "<div id=a>X<br>X</div>").height, 60);
  EXPECT_EQ(one("#a{line-height-step:10px}", "<div id=a>X<br>X</div>").height, 40) << "a multiple already";
  EXPECT_EQ(one("#a{line-height-step:0}", "<div id=a>X</div>").height, 20);
  EXPECT_EQ(one("#a{line-height-step:1.5em}", "<div id=a>X</div>").height, 30);
  EXPECT_EQ(one("#a{line-height-step:15px;zoom:2}", "<div id=a>X</div>").height, 60) << "a line of 40 on a step of 30";
  // It inherits, into anonymous boxes too, and a taller line takes two steps.
  EXPECT_EQ(one("body{line-height-step:30px} b{font-size:40px}", "<div id=a>X<p></p><b>X</b></div>").height, 30 + 20 + 60);
  // An atomic inline at the bottom of the line is at the bottom of the taller one.
  EXPECT_EQ(one("#p{line-height-step:50px} #a{display:inline-block;vertical-align:bottom;height:10px;width:10px}",
                "<div id=p>X<span id=a></span></div>").y, 40);
  // Nothing of it is in the box's own height: a step on both is twice rounded.
  EXPECT_EQ(one("#a{line-height-step:30px;block-step-size:50px}", "<div id=a>X</div>"), (At{10, 30, 10, 10, 0, 0}));
  // An initial letter's own content is no line of the block's: its size and its place are what they are without.
  const char * letter = "<div id=p><span id=a>X</span>XX XX XX XX XX XX</div>";
  const std::string drop = "#p{width:200px;line-height:30px} #a{initial-letter:2;border:1px solid} ";
  EXPECT_EQ(one(drop + "#p{line-height-step:30px}", letter), one(drop, letter));
  EXPECT_EQ(one(drop + "#p{line-height-step:15px}", letter).y, one(drop, letter).y);
  // It is on the first line's baseline, which a step puts half of what it adds further down, and what is aligned to the top of the letter's
  // own line (#a) goes with it by that and no more: (200 - 30) / 2.
  const std::string top = "#p{width:200px;font:20px/30px Ahem} #l{initial-letter:2} #a{vertical-align:top;font-size:8px} ";
  const char * inner = "<div id=p><span id=l>X<b id=a>X</b></span>XX XX XX XX XX</div>";
  At plain = one(top, inner);
  plain.y += 85;
  EXPECT_EQ(one(top + "#p{line-height-step:200px}", inner), plain);
  // Past what a line can be a step is shortened and the layout says so, as with a line height.
  for (const char * property : {"line-height", "line-height-step"}) {
    Page p("<div id=a>X</div>", kBase + "#a{" + property + ":1e9px}");
    Context cx(p);
    GLAY_Error err{};
    GLAY_Environment e = viewport();
    GLAY_LayoutResult * out = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &e, &out, &err), GLAY_OK) << property << (err.message ? err.message : "");
    EXPECT_TRUE(glay_layout_result_clamped(out)) << property;
    glay_layout_result_unref(out);
  }
  EXPECT_EQ(one("#a{line-height-step:1e5px}", "<div id=a>X</div>").height, 1e5);
}

// The rendered legend, 20 tall, whose fieldset's border has its margin box in it.
TEST(Rhythm, ARenderedLegendIsStepped) {
  const std::string sheet = "fieldset{margin:0;border:5px solid;padding:0}legend{padding:0}#a{block-step-size:50px}", body = "<fieldset id=f><legend id=a>X</legend></fieldset>";
  EXPECT_EQ(one(sheet, body), (At{15, 20, 15, 15, 0, 0}));
  EXPECT_EQ(one(sheet, body, "#f").height, 55);
  EXPECT_EQ(one(sheet + "#a{block-step-insert:padding-box}", body), (At{0, 50, 0, 0, 15, 15}));
}

// "When a box fragments, step sizing is applied per fragment."
TEST(Rhythm, EachFragmentIsStepped) {
  const auto broken = [](const std::string & sheet, const std::string & body, const std::string & like, int32_t high = 100) {
    fragments::Flow f(body, sheet);
    const fragments::Broken b = fragments::lay(f, fragments::high_of(high * 64));
    EXPECT_EQ(b.result, GLAY_OK) << b.message;
    EXPECT_EQ(b.refused, std::vector<std::string>{});
    return fragments::shown(f, b, like);
  };
  const std::string k = "<div id=z style='height:10px'></div>";
  // Boxes that stay whole. The margins of two that follow each other collapse; the third begins a page, where its margin is truncated, and
  // the space is all after it.
  std::string like = "a 0:10+30 | b 0:50+30 | c 1:0+30 | d 1:50+30";
  EXPECT_EQ(broken("#t>div{height:30px;block-step-size:50px}", "<div id=a class=m></div><div id=b class=m></div><div id=c class=m></div><div id=d class=m></div>", like), like);
  // Lines of 20px. What goes on fills its page, and what is left of it, 20 tall, takes 40.
  const std::string five = "<div id=a>X<br>X<br>X<br>X<br>X</div><div id=b class=m style='height:20px'></div>";
  like = "a 0:10+90 1:0+20 | b 1:40+20";
  EXPECT_EQ(broken("#a{block-step-size:40px;orphans:1;widows:1}", k + five, like), like) << "margins";
  like = "a 0:10+90 1:0+40 | b 1:40+20";
  EXPECT_EQ(broken("#a{block-step-size:40px;block-step-insert:padding-box;orphans:1;widows:1}", k + five, like), like);
  EXPECT_EQ(broken("#a{block-step-size:40px;block-step-insert:content-box;orphans:1;widows:1}", k + five, like), like);
  // What goes on has no padding of the step yet: the last of it does.
  {
    // (at its lines, and by its own height, where the step alone has no room: nothing is left, which is no step high)
    const std::pair<std::string, std::vector<double>> both[] = {{five, {0, 20}}, {"<div id=a style='height:70px;block-step-size:120px'></div>", {0, 0}}};
    for (const auto & [body, padding_of] : both) {
      fragments::Flow f(k + body, "#a{block-step-size:40px;block-step-insert:padding-box;orphans:1;widows:1}");
      const fragments::Broken b = fragments::lay(f, fragments::high_of(100 * 64));
      std::vector<double> ends;
      std::function<void(const GLAY_Fragment *)> walk = [&](const GLAY_Fragment * at) {
        GLAY_Unit padding[4];
        if (glay_fragment_box(at) && !glay_box_anonymous(glay_fragment_box(at)) && glay_box_node(glay_fragment_box(at)) == f.p.el("#a") && glay_fragment_padding(at, padding)) {
          ends.push_back(glay_unit_to_px(padding[GMARK_CSS_SIDE_TOP]) + glay_unit_to_px(padding[GMARK_CSS_SIDE_BOTTOM]));
        }
        for (size_t i = 0; i < glay_fragment_child_count(at); i++) {
          walk(glay_fragment_child(at, i));
        }
      };
      for (const GLAY_LayoutResult * piece : b.pieces) {
        walk(glay_layout_result_fragment(piece));
      }
      EXPECT_EQ(ends, padding_of) << body;
    }
  }
  // The start of what goes on is behind it, whatever the alignment, and so is the margin there.
  const std::string parts = "<div id=a><div style='height:80px'></div><div id=s style='height:20px'></div></div>";
  like = "a 0:20+80 1:0+40 | s 1:0+20";
  for (const char * align : {"start", "center", "end"}) {
    EXPECT_EQ(broken("#a{margin-top:10px;block-step-size:40px;block-step-insert:padding-box;block-step-align:" + std::string(align) + "}", k + parts, like), like) << align;
  }
  // One in one page is as in none.
  like = "a 0:10+60 | s 0:20+40";
  EXPECT_EQ(broken("#a{block-step-size:60px;block-step-insert:padding-box}", k + "<div id=a><div id=s class=m style='height:40px'></div></div>", like), like);
  // A table is its last fragment's rows and what the step adds after them; one that goes on has nothing added.
  const std::string rows = "<table id=a><tr><td><div class=r></div><tr><td><div class=r></div><tr><td><div class=r></div><tr><td><div class=r></div><tr><td><div class=r></div></table>";
  const std::string table = "#a{border-spacing:0;block-step-size:50px;block-step-insert:";
  for (const char * insert : {"padding-box", "content-box", "content-box;border-collapse:collapse"}) {
    like = "a 0:10+90 0:10+90 1:0+50 1:0+50"; // the wrapper and the grid in it
    EXPECT_EQ(broken(table + insert + "} td{padding:0} .r{height:20px}", k + rows, like), like) << insert;
  }
  // Rounded down, the rows keep what they need.
  like = "a 0:10+90 0:10+90 1:0+10 1:0+10";
  EXPECT_EQ(broken(table + "padding-box down} td{padding:0} .r{height:20px}", k + rows, like), like);
  // More than a page has: the box is what it is.
  like = "a 0:0+40";
  EXPECT_EQ(broken("#a{block-step-size:300px;block-step-insert:padding-box}", "<div id=a><div class=m style='height:40px'></div></div>", like), like);
}

// ---- refusals ----

TEST(Rhythm, WhatIsRefusedIsNamed) {
  const auto refusal = [](const std::string & body, const std::string & sheet) {
    Page p(body, kBase + sheet);
    Context cx(p);
    GLAY_Error err{};
    GLAY_Environment e = viewport();
    GLAY_LayoutResult * out = nullptr;
    GLAY_Result r = glay_context_layout(cx.c, &e, &out, &err);
    glay_layout_result_unref(out);
    return r == GLAY_ERR_UNSUPPORTED ? std::string(err.field ? err.field : "") : std::string("laid out");
  };
  EXPECT_EQ(refusal("<table id=a><tr><td>X</table>", "#a{display:table;block-step:50px padding-box}"), "laid out");
  EXPECT_EQ(refusal("<math display=block id=a><mi>x</mi></math>", "#a{display:block math;block-step:50px padding-box}"), "block-step-insert in a formula");
  // Down from 40 to 30, across, where the column needs 40; and to 100, where it has 140.
  const std::string across = "#a{display:table;border-spacing:0;writing-mode:vertical-rl;block-step:";
  EXPECT_EQ(refusal("<table id=a><tr><td><div id=in></div></table>", across + "30px content-box down} td{padding:0} #in{height:40px}"),
      "block-step-insert: a table whose columns have no less room");
  EXPECT_EQ(refusal("<table id=a><tr><td><div id=in></div></table>", across + "100px content-box down;height:140px} td{padding:0} #in{height:40px}"), "laid out");
  EXPECT_EQ(refusal("<table id=a><tr><td>X</table>", "#a{display:table;block-step:50px}"), "laid out");
  EXPECT_EQ(refusal("<fieldset><legend id=a>X</legend></fieldset>", "#a{block-step:50px}"), "laid out");
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
