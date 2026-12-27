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

// Intrinsic sizing (design.md §12, step 3.5): the measure operation, the intrinsic size keywords of CSS Sizing 3 and 4,
// cyclic percentages, orthogonal flows sized from their content, and the measure cache. Text is set in Ahem (every
// glyph a 1em square), so every expected length is worked by hand from the section it names.

#include "test_helpers.h"

#include <cstring>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>

namespace {

// Every box's physical border box in the initial containing block, by node.
void walk(const GLAY_Fragment * f, int32_t ox, int32_t oy, std::map<const void *, Rect> & out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  GLAY_LogicalSize own = glay_fragment_size(f);
  bool horizontal = glay_flow_inline_is_horizontal(flow);
  GLAY_Unit pw = horizontal ? own.inline_size : own.block_size;
  GLAY_Unit ph = horizontal ? own.block_size : own.inline_size;
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalRect lr{};
    lr.offset = glay_fragment_child_offset(f, i);
    lr.size = glay_fragment_size_in(k, flow);
    GLAY_PhysicalRect pr{};
    bool c = false;
    EXPECT_EQ(glay_logical_to_physical(flow, pw, ph, &lr, &pr, &c), GLAY_OK);
    Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out[glay_box_node(b)] = r;
    }
    walk(k, r.x, r.y, out);
  }
}

std::map<const void *, Rect> layout(Context & cx, const GLAY_Environment & env = viewport(), GLAY_Result want = GLAY_OK,
    GLAY_Error * err = nullptr) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  std::map<const void *, Rect> out;
  GLAY_Result r = glay_context_layout(cx.c, &env, &res, &e);
  EXPECT_EQ(r, want) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (err) {
    *err = e;
  }
  if (r == GLAY_OK) {
    walk(glay_layout_result_fragment(res), 0, 0, out);
    glay_layout_result_unref(res);
  }
  return out;
}

// Every case sets its text in 20px Ahem, one line 20px tall.
std::string sheet(const std::string & rules) {
  return "body{font:20px/1 Ahem} " + rules;
}

// The border-box width of each of `ids` in one page.
struct Widths {
  Page p;
  Context cx;
  std::map<const void *, Rect> boxes;
  Widths(const std::string & body, const std::string & rules, const GLAY_Environment & env = viewport())
      : p(body, sheet(rules)), cx(p), boxes(layout(cx, env)) {
  }
  Rect at(const char * sel) {
    return boxes[p.el(sel)];
  }
  double w(const char * sel) {
    return at(sel).w / 64.0;
  }
  double h(const char * sel) {
    return at(sel).h / 64.0;
  }
};

} // namespace

// ---- the measure of an inline formatting context (CSS Sizing 3, intrinsic sizes) ----

// min-content is the widest unbreakable stretch, max-content the text on one line; the box's own padding and border are
// added to both.
TEST(Measure, TextMinAndMaxContent) {
  Widths t("<div id=a>XX XXX X</div><div id=b>XX XXX X</div><div id=c>XX XXX X</div>",
      "#a{width:min-content} #b{width:max-content} #c{width:min-content;padding:0 5px;border:2px solid}");
  EXPECT_EQ(t.w("#a"), 60);
  EXPECT_EQ(t.h("#a"), 60);
  EXPECT_EQ(t.w("#b"), 160);
  EXPECT_EQ(t.h("#b"), 20);
  EXPECT_EQ(t.w("#c"), 60 + 10 + 4);
}

// A forced break ends a line in max-content; white space that is preserved counts, and the min-content stretch is the
// longest run without a break opportunity.
TEST(Measure, ForcedBreaks) {
  Widths t("<div id=a>XX XX\nXXXXXX\nX</div><div id=b>XX\nXXXX  X\n\nX</div><div id=c>XXX\nX XXXX</div>",
      "#a{width:max-content;white-space:pre-line} #b{width:max-content;white-space:pre} #c{width:min-content;white-space:pre-line}");
  EXPECT_EQ(t.w("#a"), 120);
  EXPECT_EQ(t.w("#b"), 140); // "XXXX  X": the spaces are preserved
  EXPECT_EQ(t.w("#c"), 80);
}

// An inline box's margin, border and padding count where they fall: at the ends of its first and last stretch in
// min-content, and on its line in max-content.
TEST(Measure, InlineBoxEdges) {
  Widths t("<div id=a>XX <span id=s>XXX</span> X</div><div id=b>XX <span id=t>XXX</span> X</div>"
           "<div id=c>XXXX <span id=u>XX XXX</span></div>",
      "span{padding:0 10px} #a{width:min-content} #b{width:max-content} #c{width:min-content}"
      "#u{margin-left:15px;border-right:5px solid;padding:0}");
  EXPECT_EQ(t.w("#a"), 80);  // 10 + XXX + 10
  EXPECT_EQ(t.w("#b"), 180); // XX, space, 10 + XXX + 10, space, X
  EXPECT_EQ(t.w("#c"), 80);  // XXXX; then 15 + XX = 55 and XXX + 5 = 65
}

// text-indent adds to the first line: to the first stretch in min-content and the first line in max-content; a negative
// one takes away, never below zero for a line.
TEST(Measure, TextIndent) {
  Widths t("<div id=a>XX XXX</div><div id=b>XXX XX</div><div id=c>XXX XX</div><div id=d>XX XX</div><div id=e>XX XX</div>"
           "<div id=f>X</div>",
      "#a,#b{width:min-content;text-indent:30px} #c{width:min-content;text-indent:-10px} #d{width:max-content;text-indent:30px}"
      "#e{width:max-content;text-indent:-15px} #f{width:max-content;text-indent:-50px}");
  EXPECT_EQ(t.w("#a"), 70); // 30 + XX beats XXX
  EXPECT_EQ(t.w("#b"), 90); // 30 + XXX
  EXPECT_EQ(t.w("#c"), 50); // XXX - 10 beats XX
  EXPECT_EQ(t.w("#d"), 130);
  EXPECT_EQ(t.w("#e"), 85);
  EXPECT_EQ(t.w("#f"), 0);
  // A negative one makes no room for the next stretch beside the first: each is measured alone.
  Widths n("<div id=a>X X</div><div id=b>X XXX</div><div id=c>XXXX X</div>", "div{width:min-content;text-indent:-60px}");
  EXPECT_EQ(n.w("#a"), 20);
  EXPECT_EQ(n.w("#b"), 60);
  EXPECT_EQ(n.w("#c"), 20);
}

// each-line indents every line after a forced break too; hanging indents every line but the first (CSS Text 4).
TEST(Measure, TextIndentEachLineAndHanging) {
  Widths t("<div id=a>XX\nXXX</div><div id=b>XX\nXXX</div><div id=c>XX\nXXX</div><div id=d>X XX\nXXX</div>"
           "<div id=e>XXX XX</div>",
      "div{white-space:pre-line} #a{width:max-content;text-indent:30px} #b{width:max-content;text-indent:30px each-line}"
      "#c{width:max-content;text-indent:30px hanging} #d{width:min-content;text-indent:30px each-line}"
      "#e{width:min-content;text-indent:20px hanging;white-space:normal}");
  EXPECT_EQ(t.w("#a"), 70);
  EXPECT_EQ(t.w("#b"), 90);
  EXPECT_EQ(t.w("#c"), 90);
  EXPECT_EQ(t.w("#d"), 90);
  EXPECT_EQ(t.w("#e"), 60); // XXX first, unindented; XX on the next line, 20 + 40
}

// A percentage text-indent is 0 in the intrinsic sizes (CSS Text 4) and resolves against the width in layout; a
// percentage edge of an inline box is cyclic and resolves against zero (CSS Sizing 3, 5.2.1).
TEST(Measure, PercentagesInsideAreZero) {
  Widths t("<div id=a><span id=s>XX</span> XXX</div><div id=b>XX <span id=t>XX</span></div>",
      "#a{width:min-content;text-indent:calc(10px + 50%)} #b{width:max-content} #t{padding-left:50%}");
  EXPECT_EQ(t.w("#a"), 60);                    // max(10 + XX, XXX)
  EXPECT_EQ(t.at("#s").x, px(10 + 30));        // laid out at 60 wide: 10 + 50% of 60
  EXPECT_EQ(t.w("#b"), 100);
}

// The line approach the measure takes for an indent and layout-inline's own sizes, which it takes for none, agree: an
// indent of 1/64 px may round each size up by one unit and no more, over text that breaks, collapses and carries edges.
TEST(Measure, IndentedAndUnindentedMeasuresAgree) {
  const char * texts[] = {"XX XXX X", "X X XX", "  XX   XXX  ", "X<span style='padding:0 3px'>X X</span>X",
      "XXXX<br>X X", "X X X X X X"};
  for (const char * text : texts) {
    for (const char * prop : {"min-content", "max-content"}) {
      std::string body = std::string("<div id=a>") + text + "</div><div id=b>" + text + "</div>";
      Widths t(body, std::string("div{width:") + prop + "} #b{text-indent:0.015625px}");
      int32_t a = t.at("#a").w, b = t.at("#b").w;
      EXPECT_GE(b, a) << text << " " << prop;
      EXPECT_LE(b - a, 1) << text << " " << prop;
    }
  }
}

// design.md §2, rule 2: a measured size rounds up to the unit, so the text fits in it (15px Ahem with 0.1px between: 45.3px of text).
TEST(Measure, AMeasuredSizeRoundsUp) {
  Widths t("<div id=a>XXX</div>", "#a{width:max-content;font-size:15px;letter-spacing:0.1px}");
  double exact = 3 * 15.1 * 64;
  EXPECT_EQ(t.at("#a").w, int32_t(std::ceil(exact)));
  EXPECT_GT(double(t.at("#a").w), exact);
}

// ---- a block container's sizes: its children's contributions (CSS Sizing 3, intrinsic contributions) ----

// Each child contributes its outer size: margins, border and padding added, a negative margin taken away, a definite
// width as itself.
TEST(Measure, ChildrenContributeTheirOuterSizes) {
  Widths t("<div id=a><div id=k1>XX XX</div><div id=k2>X</div><div id=k3>XXX X</div><div id=k4>XXXXXXX</div></div>"
           "<div id=b><div id=m1>XX XX</div><div id=m2>XXXXXX</div><div id=m3><div id=g>X X X X</div></div></div>",
      "#a{width:min-content} #k1{margin-left:30px} #k2{width:100px} #k3{padding:0 4px;border-left:3px solid}"
      "#k4{margin-right:-50px} #b{width:max-content} #m1{margin:0 5px} #m2{width:30px} #m3{width:fit-content;padding-left:6px}");
  EXPECT_EQ(t.w("#a"), 100);
  EXPECT_EQ(t.w("#b"), 146); // m3: 6 + 140
  EXPECT_EQ(t.w("#m3"), 146);
  EXPECT_EQ(t.w("#g"), 140);
}

// An anonymous block box around a container's text contributes as any child does.
TEST(Measure, AnonymousBlocksContribute) {
  Widths t("<div id=a>XX XXX<div id=k>X</div>XXXX</div><div id=b>XX XXX<div id=m>X</div></div>",
      "#a{width:min-content} #b{width:max-content} #k{width:50px}");
  EXPECT_EQ(t.w("#a"), 80);
  EXPECT_EQ(t.w("#b"), 120);
}

// An auto margin contributes nothing; in layout the auto margins then share what is left.
TEST(Measure, AutoMarginsContributeNothing) {
  Widths t("<div id=a><div id=k>XX XX</div><div id=m>X</div></div>",
      "#a{width:max-content} #k{margin:0 auto} #m{width:40px;margin-left:auto}");
  EXPECT_EQ(t.w("#a"), 100);
  EXPECT_EQ(t.at("#m").x, px(60));
}

// ---- min-intrinsic-sizing (CSS Sizing 4) ----

// A "compressed" min-content contribution "is calculated by pretending the box were empty": `zero-if-scroll` compresses
// a scroll container's (#k0 and #k1: their padding alone; #k2 is no scroll container and contributes its text), and
// `zero-if-extrinsic` one with an extrinsic preferred or maximum size (#k3's percentage, which contributes as auto here,
// #k4's max-width, #k9's stretch; #k5 has neither). The min and max sizes still apply (#k6), and an explicit min-content
// keeps its content (#k7, whose max-width would compress it). The max-content contribution is not compressed (#b), and
// `legacy` changes nothing (#c).
TEST(Measure, MinIntrinsicSizingCompressesTheMinContentContribution) {
  Widths t("<div id=a><div id=k1>XXXX</div><div id=k2>XXX</div></div><div id=i><div id=k0>XXXX</div></div>"
           "<div id=d><div id=k3>XXXX</div><div id=k4>XXXX</div><div id=k5>XX</div><div id=k9>XXXX</div></div>"
           "<div id=e><div id=k6>XXXX</div></div><div id=f><div id=k7>XXXX</div></div>"
           "<div id=b><div id=m1>XXXX</div></div><div id=c><div id=m2>XXXX</div></div>",
      "#a,#d,#e,#f,#c,#i{width:min-content} #b{width:max-content}"
      " #k0,#k1,#k2,#m1{min-intrinsic-sizing:zero-if-scroll} #k0,#k1,#m1{overflow:hidden;padding:0 3px}"
      " #k3,#k4,#k5,#k6,#k7,#k9{min-intrinsic-sizing:zero-if-extrinsic}"
      " #k3{width:50%} #k4{max-width:500px} #k9{width:stretch}"
      " #k6{max-width:500px;min-width:30px} #k7{width:min-content;max-width:500px} #m2{min-intrinsic-sizing:legacy}");
  EXPECT_EQ(t.w("#a"), 60);
  EXPECT_EQ(t.w("#i"), 6); // #k0 alone: its padding
  EXPECT_EQ(t.w("#d"), 40);
  EXPECT_EQ(t.w("#e"), 30);
  EXPECT_EQ(t.w("#f"), 80);
  EXPECT_EQ(t.w("#b"), 86);
  EXPECT_EQ(t.w("#c"), 80);
}

// Both keywords together compress either way; an atomic inline's contribution is compressed as a block's is.
TEST(Measure, MinIntrinsicSizingOnAnAtomicInlineAndBothKeywords) {
  Widths t("<div id=a>X<span id=s>XXXX</span></div><div id=b><div id=k>XXXX</div></div>",
      "#a,#b{width:min-content} #s{display:inline-block;overflow:hidden;min-intrinsic-sizing:zero-if-scroll}"
      " #k{max-width:500px;min-intrinsic-sizing:zero-if-scroll zero-if-extrinsic}");
  EXPECT_EQ(t.w("#a"), 20);
  EXPECT_EQ(t.w("#b"), 0);
}

// An orthogonal flow's contribution is its block size from its layout; compressed, it is that of the box laid out
// empty: its padding and border, within a min and max that are lengths. A block size of its own, a length or an
// intrinsic keyword, sizes it as its content does, and `legacy` compresses nothing. In vertical-rl the block axis is
// the width.
TEST(Measure, MinIntrinsicSizingOnAnOrthogonalFlow) {
  Widths t("<div id=a><div id=k>XX</div></div><div id=b><div id=n>XX</div></div><div id=c><div id=o>XX</div></div>"
           "<div id=d><div id=q>XX</div></div><div id=e><div id=r>XX</div></div>",
      "#a,#b,#c,#d,#e{width:min-content} #k,#n,#o,#q,#r{writing-mode:vertical-rl}"
      " #k{overflow:hidden;min-intrinsic-sizing:zero-if-scroll;padding:0 3px}"
      " #n{min-intrinsic-sizing:zero-if-extrinsic;max-width:500px;min-width:4px}"
      " #o{min-intrinsic-sizing:zero-if-extrinsic;width:30px}"
      " #q{overflow:hidden;min-intrinsic-sizing:zero-if-scroll;width:min-content}"
      " #r{overflow:hidden}");
  EXPECT_EQ(t.w("#a"), 6);
  EXPECT_EQ(t.w("#b"), 4);
  EXPECT_EQ(t.w("#c"), 30);
  EXPECT_EQ(t.w("#d"), 20);
  EXPECT_EQ(t.w("#e"), 20);
}

// ---- cyclic percentages (CSS Sizing 3, 5.2.1) ----

// Under a parent sized by its content, a percentage width contributes as auto and a percentage max-width as none; both
// resolve against the parent's resulting width in layout. A percentage min-width resolves against zero.
TEST(Cyclic, SizesContributeAsTheirInitialValues) {
  Widths t("<div id=a><div id=k>XXXX XX</div></div><div id=b><div id=m>XX XX</div></div><div id=c><div id=n>XXX X</div></div>"
           "<div id=d><div id=o>X</div></div>",
      "#a{width:min-content} #k{width:50%} #b{width:max-content} #m{width:calc(20px + 25%)}"
      "#c{width:min-content} #n{max-width:10%} #d{width:min-content} #o{min-width:calc(30px + 50%)}");
  EXPECT_EQ(t.w("#a"), 80);
  EXPECT_EQ(t.w("#k"), 40);
  EXPECT_EQ(t.w("#b"), 100);
  EXPECT_EQ(t.w("#m"), 45);
  EXPECT_EQ(t.w("#c"), 60);
  EXPECT_EQ(t.w("#n"), 6);
  EXPECT_EQ(t.w("#d"), 30); // the min-width against zero
  EXPECT_EQ(t.w("#o"), 30 + 15);
}

// A percentage padding or margin is resolved against zero for the contribution, and against the result in layout.
TEST(Cyclic, PaddingAndMarginsResolveAgainstZero) {
  Widths t("<div id=a><div id=k>XXXX XX</div></div><div id=b><div id=m>XX XX</div></div><div id=c><div id=n>X</div></div>",
      "#a{width:min-content} #k{padding-left:10%} #b{width:max-content} #m{margin-left:25%;padding-right:calc(10px + 10%)}"
      "#c{width:min-content} #n{padding-left:50%;width:20px}");
  EXPECT_EQ(t.w("#a"), 80);
  EXPECT_EQ(t.w("#b"), 110);
  EXPECT_EQ(t.at("#m").x, px(27.5));
  EXPECT_EQ(t.w("#m"), 82.5);
  EXPECT_EQ(t.w("#c"), 20);
  EXPECT_EQ(t.w("#n"), 30);
}

// CSS Sizing 4: a fit-content() argument that is a cyclic percentage makes a preferred size fit-content, a min size
// min-content and a max size max-content.
TEST(Cyclic, FitContentFunction) {
  Widths t("<div id=a><div id=k>XX XXX</div></div><div id=b><div id=m>XX XXX</div></div><div id=c><div id=n>XX XXX</div></div>",
      "#a,#b,#c{width:min-content} #k{width:fit-content(50%)} #m{width:10px;min-width:fit-content(50%)}"
      "#n{width:500px;max-width:fit-content(50%)}");
  EXPECT_EQ(t.w("#a"), 60);  // fit-content: its min-content
  EXPECT_EQ(t.w("#b"), 60);  // min-content raises 10px
  EXPECT_EQ(t.w("#c"), 120); // max-content caps 500px
}

// ---- the keywords in layout (CSS Sizing 3 and 4, the sizing values) ----

// fit-content is min(max-content, max(min-content, the space)): longer text takes the space, shorter its own length,
// a stretch longer than the space its min-content; the space is the margin box's.
TEST(Keywords, FitContent) {
  Widths t("<div id=w><div id=a>XX XXX X</div><div id=b>XX</div><div id=c>XXXXXXX</div><div id=d>XXX XXX</div></div>",
      "#w{width:100px} #a,#b,#c,#d{width:fit-content} #d{margin:0 10px}");
  EXPECT_EQ(t.w("#a"), 100);
  EXPECT_EQ(t.w("#b"), 40);
  EXPECT_EQ(t.w("#c"), 140);
  EXPECT_EQ(t.w("#d"), 80);
}

// fit-content(L): the fit-content formula with the space replaced by stretch(L), which fits the margin box to L; a
// percentage argument resolves against the containing block.
TEST(Keywords, FitContentFunction) {
  Widths t("<div id=w><div id=a>XX XXX XX</div><div id=b>XX</div><div id=c>XXXXXXX</div><div id=d>XX XXX XX</div>"
           "<div id=e>XXXX XXXX XXXX</div><div id=f>XX XXX XX</div></div>",
      "#w{width:300px} #a,#b,#c,#d,#f{width:fit-content(100px)} #d{margin:0 10px} #e{width:fit-content(50%)}"
      "#f{padding:0 5px;box-sizing:border-box}");
  EXPECT_EQ(t.w("#a"), 100);
  EXPECT_EQ(t.w("#b"), 40);
  EXPECT_EQ(t.w("#c"), 140);
  EXPECT_EQ(t.w("#d"), 80); // the margin box is 100
  EXPECT_EQ(t.w("#e"), 150);
  EXPECT_EQ(t.w("#f"), 100); // 5 + 60 + 5 = 70 is not over: max(min 70, 100) capped by max 190
}

// The keywords combine as lengths do: the max applied, then the min, which wins a conflict.
TEST(Keywords, MinAndMax) {
  Widths t("<div id=w><div id=a>XX XXX X</div><div id=b>XX XXX X</div><div id=c>XX XXX X</div><div id=d>XX XXX X</div>"
           "<div id=e>XX XXX X</div><div id=f>XX XXX X</div><div id=g>XX XXX</div><div id=h>XX XXX X</div>"
           "<div id=i><div id=j>X</div></div></div>",
      "#w{width:300px} #a{width:max-content;max-width:min-content} #b{width:min-content;min-width:max-content}"
      "#c{width:10px;min-width:min-content} #d{width:1000px;max-width:max-content}"
      "#e{width:max-content;max-width:50px;min-width:min-content} #f{max-width:fit-content}"
      "#g{width:100%;max-width:max-content;padding-right:10px} #h{width:50px;min-width:max-content}"
      "#i{width:min-content} #j{min-width:100px;max-width:50px}");
  EXPECT_EQ(t.w("#a"), 60);
  EXPECT_EQ(t.w("#b"), 160);
  EXPECT_EQ(t.w("#c"), 60);
  EXPECT_EQ(t.w("#d"), 160);
  EXPECT_EQ(t.w("#e"), 60);
  EXPECT_EQ(t.w("#f"), 160);
  EXPECT_EQ(t.w("#g"), 130);
  EXPECT_EQ(t.w("#h"), 160);
  // A min size above the max size wins (CSS 2 §10.4), in a contribution too: #j's min-content 20, capped at 50, raised
  // to 100.
  EXPECT_EQ(t.w("#i"), 100);
  EXPECT_EQ(t.w("#j"), 100);
}

// stretch fits the margin box to the containing block, auto margins as zero, and so does contain for a box with no
// preferred aspect ratio; in min-width and max-width it is that size too; stretch(L) fits it to L.
TEST(Keywords, Stretch) {
  Widths t("<div id=w><div id=a>X</div><div id=b>X</div><div id=c>X</div><div id=d>X</div><div id=e>XXXXXX XXXXXX</div>"
           "<div id=f>X</div><div id=g>X</div></div>",
      "#w{width:200px} #a{width:stretch;margin:0 10px;padding:0 5px} #b{width:stretch;margin:0 auto;max-width:100px}"
      "#c{width:500px;max-width:stretch;margin-right:20px} #d{width:10px;min-width:stretch;margin-left:30px}"
      "#e{width:max-content;max-width:stretch} #f{width:stretch(50%);margin-left:20px} #g{width:contain;margin:0 15px}");
  EXPECT_EQ(t.at("#a"), R(10, 0, 180, 20));
  EXPECT_EQ(t.at("#b"), R(50, 20, 100, 20));
  EXPECT_EQ(t.w("#c"), 180);
  EXPECT_EQ(t.w("#d"), 170);
  EXPECT_EQ(t.w("#e"), 200);
  EXPECT_EQ(t.w("#f"), 80);
  EXPECT_EQ(t.w("#g"), 170);
}

// In the block axis min-content, max-content and fit-content are the content's height; stretch fills a definite
// containing block and is auto in an indefinite one.
TEST(Keywords, BlockAxis) {
  Widths t("<div id=a>XX XX XX</div><div id=b>XX XX XX</div><div id=c>XX XX</div><div id=d>XX XX</div>"
           "<div id=w><div id=e></div><div id=f></div></div><div id=v><div id=g>X</div></div>",
      "#a,#b,#c,#d{width:60px} #a{height:min-content} #b{height:10px;min-height:max-content}"
      "#c{height:200px;max-height:min-content} #d{height:5px;min-height:fit-content(30px)}"
      "#w{height:200px} #e{height:stretch;padding:10px 0;border-bottom:5px solid;width:50px} #f{height:stretch(25%);margin-top:10px}"
      "#g{height:stretch}");
  EXPECT_EQ(t.h("#a"), 60);
  EXPECT_EQ(t.h("#b"), 60);
  EXPECT_EQ(t.h("#c"), 40);
  EXPECT_EQ(t.h("#d"), 40);
  EXPECT_EQ(t.h("#e"), 200);
  EXPECT_EQ(t.h("#f"), 40); // a 50px margin box less its 10px margin
  EXPECT_EQ(t.h("#g"), 20);
}

// "if the ancestor element percentages resolve against does not have a block-start border or padding and is not an
// independent formatting context, treat the element's block-start margin as zero for the purpose of calculating this size"
// (CSS Sizing 3, "Stretch-fit Sizing"), and the block-end one likewise. Each child has margins of 10 and 7 in the block
// axis of a containing block 100 long; Chromium gives every one of these.
TEST(Keywords, StretchCountsAMarginThatCouldCollapseAsZero) {
  const char * plain = "margin:10px 0 7px;height:stretch;width:20px;", * vertical = "margin:0 10px 0 7px;width:stretch;height:20px;";
  struct Case {
    const char * parent, * child, * more;
    double size;
    bool width;
  };
  const Case cases[] = {
      {"", plain, "", 100, false},
      {"border-top:5px solid", plain, "", 90, false},
      {"padding-top:5px", plain, "", 90, false},
      {"border-bottom:5px solid", plain, "", 93, false},
      {"padding-bottom:5px", plain, "", 93, false},
      {"padding:5px 0", plain, "", 83, false},
      {"display:flow-root", plain, "", 83, false},
      {"overflow:hidden", plain, "", 83, false},
      {"display:flex", plain, "", 83, false},
      {"", plain, "float:left", 83, false},
      {"", plain, "display:inline-block", 83, false},
      {"", plain, "height:0;min-height:stretch", 100, false},
      {"", plain, "height:500px;max-height:stretch", 100, false},
      {"", plain, "height:calc-size(stretch, size / 2)", 50, false},
      {"", plain, "margin:-10px 0", 100, false},
      {"padding:5px 0", plain, "margin:-10px 0", 120, false},
      // The width a ratio carries from the height.
      {"", plain, "width:auto;aspect-ratio:1", 100, true},
      {"padding-bottom:5px", plain, "width:auto;aspect-ratio:1", 93, true},
      // An orthogonal child, whose inline axis it is; its automatic and content-based sizes keep both margins.
      {"", plain, "writing-mode:vertical-lr", 100, false},
      {"padding-top:5px", plain, "writing-mode:vertical-lr", 90, false},
      {"padding-top:5px", plain, "writing-mode:sideways-lr", 90, false},
      {"padding-bottom:5px", plain, "writing-mode:sideways-lr", 93, false},
      {"", plain, "writing-mode:vertical-lr;height:500px;max-height:stretch", 100, false},
      {"", plain, "writing-mode:vertical-lr;height:fit-content", 83, false},
      // The sides are the containing block's, whichever way the child's block axis runs.
      {"writing-mode:vertical-lr", vertical, "", 100, true},
      {"writing-mode:vertical-lr;border-left:5px solid", vertical, "", 93, true},
      {"writing-mode:vertical-lr;border-left:5px solid", vertical, "writing-mode:vertical-rl", 93, true},
      {"writing-mode:vertical-rl;border-right:5px solid", vertical, "writing-mode:vertical-lr", 90, true},
      {"writing-mode:vertical-rl;border-left:5px solid", vertical, "writing-mode:vertical-rl", 93, true},
  };
  for (const Case & k : cases) {
    bool upright = std::string(k.parent).find("writing-mode") == std::string::npos;
    Widths t("<div id=r><div id=x><div id=y>X X X X X X X X X X</div></div></div>",
        "#r{display:flow-root;" + (upright ? "" : std::string(k.parent).substr(0, std::strlen("writing-mode:vertical-lr"))) + "} #x{" +
            (upright ? "height:100px;" : "width:100px;height:50px;") + k.parent + "} #y{" + k.child + k.more + "}");
    EXPECT_EQ(k.width ? t.w("#y") : t.h("#y"), k.size) << k.parent << " / " << k.child << k.more;
  }
  // A box between them that is no element, or has no box, is not the one percentages resolve against.
  Widths t("<div id=a><span>X<div id=a1></div>X</span></div><div id=b><div id=c><div id=b1></div></div></div>",
      "#a,#b{height:100px} #a1,#b1{margin:10px 0 7px;height:stretch} #a{padding-bottom:5px} #c{display:contents;padding:5px}");
  EXPECT_EQ(t.h("#a1"), 93);
  EXPECT_EQ(t.h("#b1"), 100);
}

// The other axis's minimum and maximum, through a preferred aspect ratio, are "applied to any indefinite minimum, maximum, or
// preferred size", capped and floored by a definite one alone (CSS Sizing 4, 5.4), and a content keyword is indefinite: as a
// maximum it does not cap the minimum carried over, and as a minimum the maximum carried over holds it.
TEST(Keywords, AContentKeywordDoesNotHoldWhatARatioCarries) {
  struct Case {
    const char * limits;
    double size;
  };
  const Case cases[] = {
      {"min-height:200px", 200},
      {"min-height:200px;max-width:30px", 30},
      {"min-height:200px;max-width:max-content", 200},
      {"min-height:200px;max-width:min-content", 200},
      {"min-height:200px;max-width:fit-content", 200},
      {"max-height:20px", 20},
      {"max-height:20px;min-width:0", 20},
      {"max-height:20px;min-width:80px", 80},
      {"max-height:20px;min-width:max-content", 20},
      {"max-height:20px;min-width:min-content", 20},
      {"max-height:20px;min-width:fit-content", 20},
  };
  for (const Case & k : cases) {
    for (const char * display : {"", "float:left;", "display:inline-block;", "position:absolute;"}) {
      Widths t("<div id=r><div id=x><div id=y><div id=z></div></div></div></div>",
          std::string("#r{width:300px} #x{float:left} #z{width:50px;height:1px} #y{aspect-ratio:1;") + display + k.limits + "}");
      EXPECT_EQ(t.w("#y"), k.size) << display << k.limits;
      if (std::string(display) != "position:absolute;") {
        EXPECT_EQ(t.w("#x"), k.size) << display << k.limits;
      }
    }
  }
}

// A stretch-fit block size is definite whatever constraint the inline axis is measured under, so a preferred aspect ratio
// carries it to what the box contributes to one that shrinks to fit: what it is then laid out at.
TEST(Keywords, AStretchHeightContributesThroughARatio) {
  struct Case {
    const char * parent, * child;
    double size;
  };
  const Case cases[] = {
      {"", "", 100},
      {"padding-top:5px", "", 90},
      {"display:flow-root", "", 83},
      {"", "display:inline-block;vertical-align:top", 83},
      {"display:flex", "", 83},
      {"", "height:auto;min-height:stretch", 100},
      {"height:auto", "", 20},
  };
  for (const Case & k : cases) {
    Widths t("<div id=f><div id=p><div id=i>X</div></div></div>",
        std::string("#f{float:left} #p{height:100px;") + k.parent + "} #i{margin:10px 0 7px;height:stretch;aspect-ratio:1;" + k.child + "}");
    EXPECT_EQ(t.w("#f"), k.size) << k.parent << " / " << k.child;
  }
}

// The root's inline size may be intrinsic too: the initial containing block measures it.
TEST(Keywords, TheRootElement) {
  Page p("<div>XX XXX</div>", "html{width:min-content;font:20px/1 Ahem;padding:0 3px}");
  Context cx(p);
  auto boxes = layout(cx);
  EXPECT_EQ(boxes[gmark_tree_document_element(p.markup)].w, px(66));
}

// ---- orthogonal flows (CSS Writing Modes 4, 7.3) ----

// An orthogonal box's automatic inline size is its content's, fitted into the available space (7.3.2); stretch fills that
// space, which is its containing block's block size where that is definite (even past the initial containing block's),
// and otherwise the smallest of the containing block's max-height floored by its min-height and the initial containing
// block's (7.3.1); a percentage of an indefinite block size is of that fallback.
TEST(Orthogonal, AutomaticInlineSizes) {
  Widths t("<div id=a><div id=g></div></div><div id=w><div id=b><div id=h></div></div><div id=e><div id=i></div></div></div>"
           "<div id=c></div><div id=f><div id=j></div></div><div id=x><div id=d></div></div><div id=y><div id=n></div></div>",
      "#a,#b,#c,#d,#e,#f,#n{writing-mode:vertical-rl} #g{width:30px;height:40px} #h,#i{width:10px;height:150px}"
      "#w{height:200px} #b{height:stretch;margin-top:5px} #e{width:10px} #i{height:300px} #c{height:stretch;width:5px}"
      "#f{height:50%} #j{width:5px;height:2000px} #x{max-height:120px;min-height:100px} #d{height:stretch;width:5px}"
      "#y{height:900px} #n{height:stretch;width:5px}",
      viewport(1280, 800));
  EXPECT_EQ(t.at("#a"), R(0, 0, 30, 40)); // its content: 40 tall, 30 wide
  EXPECT_EQ(t.h("#b"), 200);              // its containing block's 200, whose edge its margin could collapse through
  EXPECT_EQ(t.h("#e"), 300);              // content wider than the space keeps its min-content size
  EXPECT_EQ(t.h("#c"), 800);              // the body's height is indefinite: the viewport's 800
  EXPECT_EQ(t.h("#f"), 400);              // 50% of an indefinite height is of the fallback, the viewport's 800
  EXPECT_EQ(t.h("#d"), 120);              // the containing block's max-height floored by its min-height
  EXPECT_EQ(t.h("#n"), 900);              // a definite 900 is the available space, past the viewport's 800
}

// A box in an orthogonal flow is judged against the box it goes into, which a contents element is not.
TEST(Orthogonal, JudgedAgainstTheBoxItGoesInto) {
  Widths t("<div id=c><div id=k><div id=g></div></div></div>",
      "#c{display:contents;writing-mode:vertical-rl} #g{width:30px;height:40px}");
  EXPECT_EQ(t.at("#k"), R(0, 0, 30, 40));
}

// An orthogonal child contributes its block size, laid out, to its parent's inline sizes.
TEST(Orthogonal, ContributesItsBlockSize) {
  Widths t("<div id=a><div id=k><div id=g></div><div id=h></div></div><div id=m>XX</div></div>",
      "#a{width:min-content} #k{writing-mode:vertical-lr;margin-left:7px} #g{width:30px;height:10px} #h{width:25px;height:10px}");
  EXPECT_EQ(t.w("#k"), 55);
  EXPECT_EQ(t.w("#a"), 62);
}

// ---- the measure cache (design.md §4) ----

// A measure is kept on what it read: a box's own padding percentage reads its containing block's inline size, so a
// narrower viewport measures it again.
TEST(MeasureCache, KeyedOnThePercentageBasis) {
  Page p("<div id=p>XX XXX</div><div id=q>XX XXX</div>", sheet("#p{width:min-content;padding-left:10%} #q{width:max-content}"));
  Context cx(p);
  auto first = layout(cx, viewport(1000, 800, 1));
  EXPECT_EQ(first[p.el("#p")].w, px(160));
  auto second = layout(cx, viewport(500, 800, 2));
  EXPECT_EQ(second[p.el("#p")].w, px(110));
  Context scratch(p);
  EXPECT_EQ(layout(scratch, viewport(500, 800, 2))[p.el("#p")], second[p.el("#p")]);
  GLAY_ContextStats s = glay_context_stats(cx.c);
  EXPECT_GE(s.measures, 3u);
}

// A measure that read the environment is kept on it: #g is orthogonal to #o, so its automatic width fits the initial
// containing block's width, which wraps its text; #o's width is #g's, and #p's max-content width is #o's. A narrower
// viewport measures #p again.
TEST(MeasureCache, KeyedOnTheEnvironment) {
  Page p("<div id=p><div id=o><div id=g>XX XX XX XX</div></div></div>",
      sheet("#p{width:max-content} #o{writing-mode:vertical-rl} #g{writing-mode:horizontal-tb}"));
  Context cx(p);
  auto first = layout(cx, viewport(1280, 800, 1));
  EXPECT_EQ(first[p.el("#g")].w, px(220));
  EXPECT_EQ(first[p.el("#p")].w, px(220));
  auto second = layout(cx, viewport(100, 800, 2));
  EXPECT_EQ(second[p.el("#g")].w, px(100));
  EXPECT_EQ(second[p.el("#p")].w, px(100));
  Context scratch(p);
  EXPECT_EQ(layout(scratch, viewport(100, 800, 2))[p.el("#p")], second[p.el("#p")]);
}

// Every measure a mode computes is counted, and a measure asked for again where it admits the space is answered from
// the cache: #k is measured for #a's measure, with no percentage basis, and again for #a's layout, with one; it read none.
TEST(MeasureCache, CountsAndHits) {
  Page p("<div id=a><div id=k>XX X</div></div><div id=b></div>", sheet("#a{width:min-content} #k{width:max-content}"));
  Context cx(p);
  layout(cx, viewport(800, 600, 1));
  GLAY_ContextStats s1 = glay_context_stats(cx.c);
  EXPECT_EQ(s1.measures, 2u);
  EXPECT_EQ(s1.measure_hits, 1u);
  // A change beside #a drops only its ancestors' results: #a's measure and layout are answered from the cache.
  GMARK_Tree_Node * b = p.el("#b");
  ASSERT_EQ(gmark_tree_element_set_attribute(b, nullptr, nullptr, "style", "height:5px", 10), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{b, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  layout(cx, viewport(800, 600, 1));
  GLAY_ContextStats s2 = glay_context_stats(cx.c);
  EXPECT_EQ(s2.measures, s1.measures);
  EXPECT_EQ(s2.measure_hits, s1.measure_hits + 1);
  // A change inside #a drops its measures: its width follows #k's new padding.
  GMARK_Tree_Node * k = p.el("#k");
  ASSERT_EQ(gmark_tree_element_set_attribute(k, nullptr, nullptr, "style", "padding-left:4px", 16), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ck{k, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ck, 1, nullptr), GLAY_OK);
  auto boxes = layout(cx, viewport(800, 600, 1));
  EXPECT_EQ(boxes[p.el("#a")].w, px(84));
  EXPECT_GT(glay_context_stats(cx.c).measures, s2.measures);
}

// A layout with nothing changed asks for no measure at all: the whole tree's layout is answered from the cache.
TEST(MeasureCache, NothingChangedMeasuresNothing) {
  Page p("<div id=a><div id=k>XX XXX</div><div id=m>X</div></div>",
      sheet("#a{width:fit-content} #k{width:min-content} #m{width:min-content}"));
  Context cx(p);
  layout(cx, viewport());
  GLAY_ContextStats s = glay_context_stats(cx.c);
  EXPECT_EQ(s.measures, 3u);     // #a, and #k and #m for its contributions
  EXPECT_EQ(s.measure_hits, 2u); // #k and #m again, for #a's layout
  layout(cx, viewport());
  EXPECT_EQ(glay_context_stats(cx.c).measures, s.measures);
  EXPECT_EQ(glay_context_stats(cx.c).measure_hits, s.measure_hits);
}

// CSS Sizing 4, 5.3: a size that came through the ratio has an automatic minimum, its content's, which a calc-size() of `auto`
// calculates with, in both axes; for a scroll container it is zero.
TEST(Measure, ACalculatedAutomaticMinimumWithARatio) {
  const struct {
    const char * sheet;
    int width, height;
  } cases[] = {
      {"aspect-ratio:1/2;height:100px;min-width:calc-size(auto, size - 50px)", 100, 100},
      {"aspect-ratio:1/2;height:100px;min-width:calc-size(auto, 210px - size)", 60, 100},
      {"aspect-ratio:1/2;height:100px;min-width:calc-size(auto, size - 50px);max-width:120px", 70, 100},
      {"aspect-ratio:1/2;height:100px;min-width:calc-size(auto, size + 60px);overflow:hidden", 60, 100},
      {"aspect-ratio:2/1;width:100px;min-height:calc-size(auto, size - 50px)", 100, 100},
      {"aspect-ratio:2/1;width:100px;min-height:calc-size(auto, 210px - size)", 100, 60},
      {"aspect-ratio:2/1;width:100px;min-height:calc-size(auto, size + 60px);overflow:hidden", 100, 60},
  };
  for (const auto & k : cases) {
    Widths t("<div id=r><div id=y><div id=z></div></div></div>",
        std::string("#r{display:flow-root;width:500px} #z{width:150px;height:150px} #y{") + k.sheet + "}");
    EXPECT_EQ(t.w("#y"), k.width) << k.sheet;
    EXPECT_EQ(t.h("#y"), k.height) << k.sheet;
  }
}

// CSS 2, 10.7: in a min-height the percentage of an automatic height "is treated as '0'", and what is added to it stays (Chromium;
// Firefox takes the whole calculation for 0).
TEST(Measure, AMinimumOfALengthAndAPercentageOfNothing) {
  for (const char * child : {"", "display:flow-root", "float:left", "display:inline-block", "display:table", "display:flex",
           "display:grid"}) {
    for (const char * parent : {"", "display:flex", "display:flex;flex-direction:column"}) {
      Widths t("<div id=r><div id=x><div id=y></div></div></div>", std::string("#r{display:flow-root;width:200px} #x{") + parent +
              "} #y{align-self:start;min-height:calc(25px + 50%);" + child + "}");
      EXPECT_EQ(t.h("#y"), 25) << child << " in " << parent;
    }
  }
  Widths m("<div id=r><div id=x><div id=y></div></div></div>",
      "#r{display:flow-root;width:200px} #y{height:40px;max-height:calc(25px + 50%)}");
  EXPECT_EQ(m.h("#y"), 40) << "a maximum is none";
}

// The items of a container whose automatic height goes through a calc-size() are sized, stretched and aligned in the height
// that comes of it, as in one its max-height holds (web-platform-tests, calc-size-flex-008 the first).
TEST(Measure, ACalculatedAutomaticHeightHoldsWhatIsInIt) {
  const struct {
    const char * sheet, * item;
    int box, height;
    int last;   // the last item's place in the container
  } cases[] = {
      {"display:flex;flex-flow:column wrap;height:calc-size(auto, min(size, 100px))", "height:60px", 100, 50, 50},
      {"display:flex;flex-direction:column;height:calc-size(auto, size + 40px)", "height:60px;flex-grow:1", 160, 80, 80},
      {"display:flex;height:calc-size(auto, size + 40px)", "min-height:60px", 100, 100, 0},
      {"display:flex;height:calc-size(auto, size + 40px);align-items:end", "min-height:60px", 100, 60, 40},
      {"display:flex;flex-wrap:wrap;height:calc-size(auto, size + 40px);align-content:end", "height:60px;width:100%", 160, 60, 100},
      {"display:flex;height:auto;max-height:calc-size(max-content, size / 2);align-items:end", "height:60px", 30, 60, -30},
      {"display:grid;height:calc-size(auto, size + 40px);align-content:end", "height:60px", 160, 60, 100},
      {"display:grid;height:calc-size(auto, size * 2);grid-template-rows:50% 50%", "min-height:60px", 240, 120, 120},
  };
  for (const auto & k : cases) {
    Widths t(std::string("<div id=r><div id=x><div id=a style='") + k.item + "'></div><div id=b style='" + k.item + "'></div></div></div>",
        std::string("#r{display:flow-root;width:200px} #x{") + k.sheet + "}");
    EXPECT_EQ(t.h("#x"), k.box) << k.sheet;
    EXPECT_EQ(t.h("#b"), k.height) << k.sheet;
    EXPECT_EQ((t.at("#b").y - t.at("#x").y) / 64.0, k.last) << k.sheet;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
