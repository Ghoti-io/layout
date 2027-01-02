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

// The first line and the first letter (design.md §12): ::first-line through the first formatted line (CSS Pseudo 4,
// 2.3 and 2.4), ::first-letter (3), initial-letter (CSS Inline 3, 7), text-box-trim (6), the decorating boxes recorded
// per text run (CSS Text Decoration 4, 2.1), and what is refused. Text is set in Ahem (ascent 0.8em, descent 0.2em, no
// line gap; every glyph a 1em square, its cap height 0.8em), so every length is worked by hand from the section named.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace {

// Every fragment's border box by node: an element's own (pseudo NONE), and separately its ::first-letter's; and the line
// fragments of each block container, by its node.
struct Laid {
  std::map<const void *, std::vector<Rect>> rects;
  std::map<const void *, std::vector<Rect>> letters;
  std::map<const void *, std::vector<const GLAY_Fragment *>> letter_fragments;
  std::map<const void *, std::vector<Rect>> lines;
  std::map<const void *, std::vector<const GLAY_Fragment *>> line_fragments;
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), letters(std::move(o.letters)), letter_fragments(std::move(o.letter_fragments)),
      lines(std::move(o.lines)), line_fragments(std::move(o.line_fragments)), result(o.result) {
    o.result = nullptr;
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  Rect at(const void * n) const {
    auto it = rects.find(n);
    if (it == rects.end() || it->second.empty()) {
      return Rect{0, 0, 0, 0};
    }
    // In 64 bits: a saturated box sits at the largest length, and its end is past what an int32_t holds.
    int64_t x0 = INT64_MAX, y0 = INT64_MAX, x1 = INT64_MIN, y1 = INT64_MIN;
    for (const Rect & r : it->second) {
      x0 = std::min<int64_t>(x0, r.x);
      y0 = std::min<int64_t>(y0, r.y);
      x1 = std::max<int64_t>(x1, (int64_t)r.x + r.w);
      y1 = std::max<int64_t>(y1, (int64_t)r.y + r.h);
    }
    return Rect{(int32_t)x0, (int32_t)y0, (int32_t)std::min<int64_t>(x1 - x0, INT32_MAX),
        (int32_t)std::min<int64_t>(y1 - y0, INT32_MAX)};
  }
};

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, const void * owner, Laid & out) {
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
    const void * next = owner;
    if (!b) {
      out.lines[owner].push_back(r);
      out.line_fragments[owner].push_back(k);
    } else if (glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.rects[glay_box_node(b)].push_back(r);
      next = glay_box_node(b);
    } else if (glay_box_pseudo(b) == GLAY_PSEUDO_FIRST_LETTER) {
      out.letters[glay_box_node(b)].push_back(r);
      out.letter_fragments[glay_box_node(b)].push_back(k);
    }
    collect(k, r.x, r.y, next, out);
  }
}

void lay(Laid & out, Context & cx, const GLAY_Environment & env = viewport()) {
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(cx.c, &env, &out.result, &e);
  ASSERT_EQ(r, GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (r == GLAY_OK) {
    collect(glay_layout_result_fragment(out.result), 0, 0, nullptr, out);
  }
}

const char * const kBase = "body{font:20px/1 Ahem}";

// The first-letter boxes the build made, with their text, in tree order.
std::vector<std::string> letter_texts(const Laid & l) {
  std::vector<std::string> out;
  if (!l.result) {
    return out;
  }
  std::vector<const GLAY_Box *> stack{glay_fragment_box(glay_layout_result_fragment(l.result))};
  while (!stack.empty()) {
    const GLAY_Box * b = stack.back();
    stack.pop_back();
    if (glay_box_pseudo(b) == GLAY_PSEUDO_FIRST_LETTER) {
      size_t n = 0;
      const char * s = glay_box_text(b, &n);
      out.push_back(std::string(s ? s : "", n));
    }
    std::vector<const GLAY_Box *> kids;
    for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
      kids.push_back(k);
    }
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) {
      stack.push_back(*it);
    }
  }
  return out;
}

struct Case {
  const char * body;
  const char * sheet;
  const char * feature; // the first refusal, or nullptr for none
};

void refusals(const std::vector<Case> & cases) {
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    if (k.feature) {
      // Among them: a box may also be refused for something else first (a ledger property).
      ASSERT_FALSE(cx.refused.features.empty()) << k.body << k.sheet;
      EXPECT_NE(std::find(cx.refused.features.begin(), cx.refused.features.end(), k.feature), cx.refused.features.end())
          << k.body << k.sheet << ": " << cx.refused.features[0];
      EXPECT_TRUE(cx.refused.once()) << k.body << k.sheet;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.body << k.sheet << ": " << cx.refused.features[0];
    }
  }
}

} // namespace

// ---- ::first-line (CSS Pseudo 4, 2) ----

// A larger font on the first line: the first line breaks sooner (two words of 80px fit in 200px), its line box is the
// 40px font's, and the text after it is in the ordinary 20px (the second line holds four words, the fourth on it #t).
TEST(FirstLine, ItsFontSizeBreaksTheFirstLineSooner) {
  Page p("<div id=a><span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX</div>",
      std::string(kBase) + "#a{width:200px} #a::first-line{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 80, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(120, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 200, 80));
  ASSERT_EQ(l.lines[p.el("#a")].size(), 3u);
  EXPECT_EQ(l.lines[p.el("#a")][0], R(0, 0, 200, 40));
}

// Letter and word spacing on the first line only.
TEST(FirstLine, SpacingOnTheFirstLineOnly) {
  {
    Page p("<div id=a>XX XX <span id=s>XX</span> XX XX <span id=t>XX</span> XX</div>",
        std::string(kBase) + "#a{width:200px} #a::first-line{letter-spacing:10px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    // Each letter 30px with its spacing: "XX XX " is 180px, so #s starts the second line, in the ordinary spacing.
    EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 40, 40, 20));
  }
  {
    Page p("<div id=a>XX XX XX XX <span id=s>XX</span> XX XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:300px} #a::first-line{word-spacing:20px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(240, 20, 40, 20));
  }
}

// A line that holds only formulas is no first formatted line (MathML Core, "CSS styling"), and neither is the one after it. Text beside the
// formula makes one, and so does a forced break, which makes a line box without the formula too.
// The break of a first line is chosen by laying lines, which place the floats they meet: the lines that are kept start from where those
// did, so that a float before an initial letter is still beside it, not under it.
TEST(FirstLine, AFloatBeforeAnInitialLetterStaysBesideItsFirstLine) {
  for (const char * first : {"", "#a::first-line{color:red}"}) {
    Page p("<div id=a><i id=f></i>X XX XX XX XX XX XX XX XX XX XX</div>",
        std::string(kBase) + "#a{width:200px} #f{float:left;width:60px;height:60px} #a::first-letter{initial-letter:3}" + first);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#f")), R(0, 0, 60, 60)) << first;
  }
}

TEST(FirstLine, FormulasDoNotMakeOne) {
  const std::string css = std::string(kBase) + "#a{width:200px;line-height:20px} #a::first-line{line-height:50px} math{font-family:Ahem}";
  const std::string math = "<math><mtext>X</mtext></math>";
  const struct {
    std::string body;
    int height;
  } rows[] = {{math, 20}, {std::string("<div style='width:20px'>") + math + " XX</div>", 40}, {math + "<br>XX", 70}, {" <span>" + math + "</span> " + math, 20}, {math + "XX<br>XX", 70}, {"XX" + math, 50}};
  for (const auto & row : rows) {
    SCOPED_TRACE(row.body);
    Page p("<div id=a>" + row.body + "</div>", css, false, true);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 200, row.height));
  }
}

// The first line's line-height is its strut's too (§10.8.1 in the ::first-line's style); the later lines keep the block's.
TEST(FirstLine, ItsLineHeightIsTheStruts) {
  Page p("<div id=a><span id=s>XX</span> XX XX <span id=t>XX</span></div><div id=b>X</div>",
      std::string(kBase) + "#a{width:100px} #a::first-line{line-height:50px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 15, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(60, 50, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")).y, px(70));
}

// The first formatted line is found through nested blocks (2.3): #a's ::first-line styles #b's first line and not #c.
TEST(FirstLine, ThroughNestedBlocks) {
  Page p("<div id=a><div id=b><span id=s>XX</span> XX XX XX <span id=t>XX</span></div><div id=c>XX</div></div>",
      std::string(kBase) + "#a{width:200px} #a::first-line{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 80, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(120, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 60, 200, 20));
}

// A first in-flow block child that establishes an independent formatting context takes part in its parent's block
// formatting context all the same, so its first line is the parent's first formatted line (CSS Pseudo 4, 2.3: only one
// that "does not itself participate in a block formatting context" cannot be): a flow root and a scroll container.
TEST(FirstLine, IntoAFlowRoot) {
  for (const char * own : {"display:flow-root", "overflow:hidden", "contain:layout"}) {
    Page p("<div id=a><div id=b><span id=s>XX</span> XX</div></div>",
        std::string(kBase) + "#a{width:400px} #a::first-line{font-size:40px} #b{" + own + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << own << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 80, 40)) << own;
    EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 400, 40)) << own;
  }
}

// When everything fits on the first line, all of it is in the first-line style; inline content before a block child is
// an anonymous block's, whose first line is the element's.
TEST(FirstLine, AllOnTheFirstLineAndAnAnonymousBlock) {
  {
    Page p("<div id=a><span id=s>XX</span> XX <span id=t>X</span></div>",
        std::string(kBase) + "#a{width:400px} #a::first-line{font-size:30px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 60, 30));
    EXPECT_EQ(l.at(p.el("#t")), R(180, 0, 30, 30));
    EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  }
  {
    Page p("<div id=a><span id=s>XX</span> XX XX<div id=b>XX</div><span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:200px} #a::first-line{font-size:30px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 60, 30));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 50, 200, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 70, 40, 20));
  }
}

// An inline box that starts on the first line and ends on the next is in both styles, one fragment each.
TEST(FirstLine, AnInlineBoxAcrossTheFirstLinesEnd) {
  Page p("<div id=a>XX <span id=s>XX XX XX</span> <span id=t>XX</span></div>",
      std::string(kBase) + "#a{width:200px} #a::first-line{letter-spacing:10px} #s{padding:0 5px;border-left:3px solid}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_EQ(l.rects[p.el("#s")].size(), 2u);
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 158, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(125, 20, 40, 20));
}

// A box out of the flow after the first line stands where it does without a ::first-line that changes no size; one below the
// last line, after a forced break, too.
TEST(FirstLine, BoxesOutOfTheFlowAfterIt) {
  const std::string sheet = std::string(kBase) + "#a{width:60px;position:relative} i{position:absolute;width:5px;height:5px}";
  const char * body = "<div id=a><i id=o></i>XX XX <i id=b></i>XX XX<br>XX<i id=c></i><br><i id=d></i></div>";
  Page plain(body, sheet), first(body, sheet + "#a::first-line{color:red}");
  Context cp(plain), cf(first);
  Laid lp, lf;
  ASSERT_NO_FATAL_FAILURE(lay(lp, cp));
  ASSERT_NO_FATAL_FAILURE(lay(lf, cf));
  EXPECT_EQ(lf.at(first.el("#o")), R(0, 0, 5, 5));
  EXPECT_EQ(lf.at(first.el("#c")), R(40, 80, 5, 5));
  EXPECT_EQ(lf.at(first.el("#d")), R(0, 100, 5, 5));
  for (const char * id : {"#o", "#b", "#c", "#d"}) {
    EXPECT_EQ(lf.at(first.el(id)), lp.at(plain.el(id))) << id;
  }
}

// The intrinsic sizes count the first line in its own style: its max-content is the first line's, all of it, and its
// min-content the widest unbreakable stretch, the first word at 40px.
TEST(FirstLine, IntrinsicSizesCountTheFirstLine) {
  Page p("<div id=a><div id=b>XX XX</div></div><div id=c><div id=d>XX XX</div></div>",
      std::string(kBase) + "#b{width:max-content} #b::first-line{font-size:40px} #d{width:min-content} #d::first-line{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")).w, px(200));
  EXPECT_EQ(l.at(p.el("#d")).w, px(80));
}

// CSS Pseudo 4, 2.4: a box on the first line inherits from the ::first-line (its parent there), every inherited property
// but writing-mode, direction and text-orientation; what it sets itself is its own. #s inherits the 30px; #t sets 10px,
// on the 30px line's baseline (24px down); #u inherits 30px and adds its letter-spacing to it. The second line is the
// element's own 20px.
TEST(FirstLine, ABoxOnTheLineInheritsFromIt) {
  Page p("<div id=a><span id=s>X</span><span id=t>X</span><span id=u>X</span> <span id=v>X</span></div>",
      std::string(kBase) + "#a{width:100px} #a::first-line{font-size:30px} #t{font-size:10px} #u{letter-spacing:4px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 30, 30));
  EXPECT_EQ(l.at(p.el("#t")), R(30, 16, 10, 10));
  EXPECT_EQ(l.at(p.el("#u")), R(40, 0, 34, 30));
  EXPECT_EQ(l.at(p.el("#v")), R(0, 30, 20, 20));
}

// A block whose first line is its ancestor's ::first-line's is styled by it there too (CSS Pseudo 4, 2.3: the line's
// contents, its root inline box included, are nested in the ::first-line, which is nested in that block): what the
// ::first-line sets wins, and what it does not is inherited from the block. #c takes the 40px and #b's line-height of 2
// (#s 20px down in an 80px line); #f's text and #t take the 40px over the 10px #f sets; #d, past the first line, is its
// own 20px.
TEST(FirstLine, ABlockOnTheLineInheritsFromIt) {
  Page p("<div id=a><div id=b><div id=c>X <span id=s>X</span></div></div></div><div id=e><div id=f>X <span id=t>X</span></div><div id=d>X</div></div>",
      std::string(kBase) + "#a::first-line,#e::first-line{font-size:40px} #b{line-height:2} #f{font-size:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#c")), R(0, 0, 1280, 80));
  EXPECT_EQ(l.at(p.el("#s")), R(80, 20, 40, 40));
  EXPECT_EQ(l.at(p.el("#f")), R(0, 80, 1280, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(80, 80, 40, 40));
  EXPECT_EQ(l.at(p.el("#d")), R(0, 120, 1280, 20));
}

// Text whose element generates no box is on the line in that element's style, made as an inline box's is: its own size
// over the ::first-line's 40px, and what it does not set from the ::first-line. A pseudo-element's text is the same.
TEST(FirstLine, TextOfAnElementWithNoBox) {
  const struct {
    const char * body;
    const char * sheet;
    double x;
  } cases[] = {
      {"<b id=c>X</b>", "#c{font-size:20px}", 20},
      {"<b id=c>X</b>", "#c{letter-spacing:5px}", 45},
      {"<b id=c><b id=d>X</b></b>", "#c{font-size:20px} #d{font-size:.5em}", 10},
      {"<b id=c>X</b>", "#c{color:red}", 40},
      {"<u id=u></u>", "#u::before{content:'X';display:contents;font-size:20px}", 20},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div id=a>") + k.body + "<span id=s>X</span></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} b{display:contents} " + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty());
    EXPECT_EQ(l.at(p.el("#s")).x, px(k.x)) << k.body << k.sheet;
  }
}

// Without style_with_parents the line's text is laid out in the ::first-line as its element has it: #c's own, and #b's,
// a block on #a's line that sets only what the ::first-line changes (its 10px gives way to the 40px).
TEST(FirstLine, WithoutParentedStylesTheLineIsInTheFirstLinesStyle) {
  Page p("<div id=a><div id=b>XX</div></div><div id=c>XX</div>",
      std::string(kBase) + "#a::first-line,#c::first-line{font-size:40px} #b{font-size:10px}");
  GLAY_StyledTree older = *p.t();
  older.style_with_parents = nullptr;
  p.tree = &older;
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 1280, 40));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 40, 1280, 40));
}

// Without the styled tree's style_with_parents a box or block on the line, or a ::first-letter in an inline box, cannot be
// given its style there: refused by name.
TEST(FirstLine, WithoutParentedStylesABoxOnTheLineIsRefused) {
  Page p("<div id=a><span id=s>X</span></div>", std::string(kBase) + "#a::first-line{font-size:30px}");
  GLAY_StyledTree older = *p.t();
  older.style_with_parents = nullptr;
  p.tree = &older;
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_FALSE(cx.refused.features.empty());
  EXPECT_EQ(cx.refused.features[0], "an inline box on the line of a ::first-line that changes its font, line height or spacing "
                                    "(the styled tree has no style_with_parents to make its style there) (-)");
  const struct {
    const char * body;
    const char * sheet;
    const char * feature;
  } more[] = {
      {"<div id=a><span id=s>X</span></div>", "#a::first-line{font-size:30px} #s{display:contents;letter-spacing:1px}",
          "an inline box on the line of a ::first-line that changes its font, line height or spacing "
          "(the styled tree has no style_with_parents to make its style there) (-)"},
      {"<div id=a><div id=b>X</div></div>", "#a::first-line{font-size:30px} #b{line-height:2}",
          "a block on a ::first-line's line whose font, line height or spacing, where the ::first-line does not change it, "
          "is not the ::first-line element's (the styled tree has no style_with_parents to make the line's style there) (-)"},
      {"<div id=a><span id=s>XX</span></div>", "#a::first-letter{color:red} #s{letter-spacing:2px}",
          "::first-letter inside a box whose font or line height is not its element's (the styled tree has no "
          "style_with_parents to inherit from that box) (-)"},
      {"<div id=a><span id=s>X</span></div>", "#a::first-line{font-size:30px} #s{display:inline-block}",
          "an atomic inline under a ::first-line that changes what its content inherits (the styled tree has no "
          "style_with_parents to make its content's style there) (-)"},
  };
  for (const auto & k : more) {
    Page q(k.body, std::string(kBase) + k.sheet);
    GLAY_StyledTree t = *q.t();
    t.style_with_parents = nullptr;
    q.tree = &t;
    Context cq(q, false);
    Laid m;
    ASSERT_NO_FATAL_FAILURE(lay(m, cq));
    ASSERT_FALSE(cq.refused.features.empty()) << k.body;
    EXPECT_EQ(cq.refused.features[0], k.feature);
  }
}

// CSS Pseudo 4, 2.3 nests the ::first-lines of #a and #b, both on #b's first line. Both pinned browsers have #b's alone, as
// if #a had none, whatever either sets; where #b has none, #a's is the line's.
TEST(FirstLine, TheInnermostOfTwoIsAlone) {
  struct N {
    const char * sheet;
    Rect s;
  } cases[] = {
      {"#a::first-line{font-size:30px} #b::first-line{letter-spacing:5px}", R(0, 0, 50, 20)},
      {"#a::first-line{font-size:30px} #b::first-line{font-size:2em}", R(0, 0, 80, 40)},
      {"#a::first-line{font-size:30px} #b::first-line{letter-spacing:inherit}", R(0, 0, 40, 20)},
      // #b's own size wins over #a's.
      {"#a::first-line{font-size:30px} #b::first-line{font-size:10px}", R(0, 0, 20, 10)},
      {"#b{letter-spacing:3px} #a::first-line{font-size:30px} #b::first-line{color:red}", R(0, 0, 46, 20)},
      {"#b{letter-spacing:3px} #a::first-line{font-size:30px}", R(0, 0, 66, 30)},
      // #a's ::first-line changes nothing of #a, but the line is #b's, whose size it does change.
      {"#a{font-size:30px} #a::first-line{font-size:30px} #b{font-size:20px}", R(0, 0, 60, 30)},
  };
  for (const N & k : cases) {
    Page p("<div id=a><div id=b><span id=s>XX</span> XX XX</div></div>", std::string(kBase) + "#a{width:400px} " + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")), k.s) << k.sheet;
  }
}

// CSS Pseudo 4, 2.3: a block whose first in-flow block child has no line has no first formatted line, so the block after
// that child is set in its own style.
TEST(FirstLine, NoneAfterAnEmptyBlock) {
  Page p("<div id=a><div id=b></div><div id=c><span id=s>XX</span></div></div>",
      std::string(kBase) + "#a::first-line{font-size:30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 40, 20));
}

// CSS Pseudo 4, 2.4: "the fragment of a child that occurs on the first line inherits any standard inherited properties
// ... from the ::first-line pseudo-element", and an atomic inline is one fragment: its content is set in the 40px font
// (#i is "XX" at 40px, #s its second X). What is not inherited it keeps from off the line, its lengths in `em` too, as both
// browsers have it. One on a later line keeps its own style
// (#k), and so does the box itself when the content after it is laid out again for the lines after the first (#t).
TEST(FirstLine, AnAtomicInlinesContentInheritsFromIt) {
  {
    Page p("<div id=a><span id=i>X<span id=s>X</span></span> XX <span id=t>XX</span> XX XX <span id=k>X</span></div>",
        std::string(kBase) + "#a{width:300px} #a::first-line{font-size:40px} #i, #k{display:inline-block}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 80, 40));
    EXPECT_EQ(l.at(p.el("#s")), R(40, 0, 40, 40));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 40, 40, 20));
    EXPECT_EQ(l.at(p.el("#k")), R(180, 40, 20, 20));
  }
  {
    // A details' default summary inside it inherits from it too, as markup makes it from the parents given: its line is
    // in the 40px font.
    Page p("<div id=a><details id=d open></details></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} #d{display:inline-block}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#d")).h, px(40));
  }
  {
    // "For all other properties, inheritance is from the non-pseudo parent": its `margin-left: inherit` is #a's 7px.
    Page p("<div id=a><span id=i>X</span></div>",
        std::string(kBase) + "#a{margin-left:7px} #a::first-line{font-size:40px} #i{display:inline-block;margin-left:inherit}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(14, 0, 40, 40));
  }
  {
    // Its own width and height are in the em it has off the line, #a's 20px, while its text is set at 10px; a
    // block in it the same (its padding, before an X of 10px), and one that sets its own font size too (30px).
    Page p("<div id=a><span id=i><b id=n><u id=s>X</u></b></span><span id=m></span><span id=o>X</span></div>",
        std::string(kBase) + "#a::first-line{font-size:10px} #i{display:inline-block;width:2em} #m{display:inline-block;width:3em;height:1em} "
                             "#n{display:block;padding-left:.5em} #o{display:inline-block;font-size:1.5em;width:2em}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")).w, px(40));
    EXPECT_EQ(l.at(p.el("#s")).x, px(10));
    EXPECT_EQ(l.at(p.el("#s")).w, px(10));
    EXPECT_EQ(l.at(p.el("#m")).w, px(60));
    EXPECT_EQ(l.at(p.el("#m")).h, px(20));
    EXPECT_EQ(l.at(p.el("#o")).w, px(60));
    EXPECT_EQ(l.at(p.el("#o")).h, px(15));
  }
  {
    // Every line of it: the line height of 30px reaches its second line, and its own ::first-line is made from it there
    // (10px of letter spacing at the 40px it inherits: 100px).
    Page p("<div id=a><span id=i>XX<br>XX</span></div>",
        std::string(kBase) + "#a::first-line{font-size:40px;line-height:30px} #i{display:inline-block} #i::first-line{letter-spacing:10px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")).w, px(100));
    EXPECT_EQ(l.at(p.el("#i")).h, px(60));
  }
  {
    // The anonymous inline-table round a cell in an inline box, which has no element: its content is at 40px on that line,
    // and at its own 20px on the next.
    for (const char * table : {"", "display:inline-table"}) {
      Page p(std::string("<div id=a><span><b style='") + table + "'><i id=i>X</i></b></span><br><span><i id=j>X</i></span></div>",
          std::string(kBase) + "#a::first-line{font-size:40px} i{display:table-cell}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
      EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 40, 40)) << table;
      EXPECT_EQ(l.at(p.el("#j")), R(0, 40, 20, 20)) << table;
    }
    // One in a float beside the line is not on it.
    Page p("<div id=a>X<div id=f><span><i id=i>X</i></span></div></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} i{display:table-cell} #f{float:right}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")).w, px(20));
    EXPECT_EQ(l.at(p.el("#i")).h, px(20));
  }
  {
    // One inside another: the inner is inside the outer's content, which inherits.
    Page p("<div id=a><span id=i><span id=j>X</span>X</span></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} #i, #j{display:inline-block}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 80, 40));
    EXPECT_EQ(l.at(p.el("#j")), R(0, 0, 40, 40));
  }
  {
    // Into a ::before, and through an element that generates no box, whose own letter spacing its text and #s take
    // (Y at 40px, then Z and X each 40px and 5px).
    Page p("<div id=a><span id=i><b id=c>Z<span id=s>X</span></b></span></div>",
        std::string(kBase) +
            "#a::first-line{font-size:40px} #i{display:inline-block} #c{display:contents;letter-spacing:5px} #i::before{content:'Y'}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 130, 40));
    EXPECT_EQ(l.at(p.el("#s")), R(85, 0, 45, 40));
  }
  {
    // Its own ::first-letter is made from it there, at 40px, its 1em of padding the 20px it is off the line.
    Page p("<div id=a><span id=i>XX</span></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} #i{display:inline-block} #i::first-letter{padding-left:1em}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 100, 40));
  }
  {
    // An inline box in it split around a block keeps its edges on its first and last parts: 5px before the first X,
    // after the last.
    Page p("<div id=a><span id=i><b>X<span style='display:block'>Y</span>X</b></span></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} #i{display:inline-block} b{padding:0 5px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")), R(0, 0, 45, 120));
  }
  {
    // One that skips its contents (CSS Contain 2) still does.
    Page p("<div id=a><span id=i>XX</span></div>",
        std::string(kBase) + "#a::first-line{font-size:40px} #i{display:inline-block;content-visibility:hidden}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#i")).w, 0);
  }
}

// What the line makes of an atomic inline's content is checked as its own is, once: a refusal of its own is not
// repeated for the line or for its twin's boxes and lines.
TEST(FirstLine, AnAtomicInlinesContentIsCheckedOnTheLine) {
  struct K {
    const char * body;
    const char * sheet;
    const char * feature;
  } cases[] = {
      {"<span id=s>X</span>", "#a::first-line{font-size:30px} #s{text-autospace:punctuation}",
          "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)"},
  };
  for (const K & k : cases) {
    Page p(std::string("<div id=a><span id=i>") + k.body + "</span></div>", std::string(kBase) + "#i{display:inline-block} " + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(cx.refused.features, std::vector<std::string>{k.feature}) << k.sheet;
  }
}

// An atomic inline whose own style wins over all the line changes has no twin: it is laid out once.
TEST(FirstLine, AnAtomicInlineTheLineDoesNotChangeHasNoTwin) {
  auto layouts = [](const char * own) {
    Page p("<div id=a><span id=i>X</span></div>", std::string(kBase) + "#a::first-line{font-size:40px} #i{display:inline-block;" + own + "}");
    Context cx(p);
    Laid l;
    EXPECT_NO_FATAL_FAILURE(lay(l, cx));
    return glay_context_stats(cx.c).layouts;
  };
  EXPECT_LT(layouts("font-size:20px"), layouts("color:red"));
}

// The twin is laid out again at every layout (its styles are made from parents, design.md §4) and gives the same answer;
// a change inside the atomic inline reaches its twin.
TEST(FirstLine, AnAtomicInlinesTwinIsRebuilt) {
  Page p("<div id=a><span id=i>X<span id=s>X</span></span> XX</div>",
      std::string(kBase) + "#a::first-line{font-size:40px} #i{display:inline-block} #s.u{font-size:10px}");
  Context cx(p);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(40, 0, 40, 40));
  }
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(40, 0, 40, 40));
    EXPECT_EQ(glay_context_stats(cx.c).box_builds, 2u);
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#s"), nullptr, nullptr, "class", "u", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{p.el("#s"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(40, 24, 10, 10)); // on its line's baseline, 32px down
  }
}

TEST(FirstLine, Refusals) {
  refusals({
      {"<div id=a>X</div>", "#a::first-line{color:red}", nullptr},
      {"<div id=a>X</div>", "#a::first-line{font-size:30px}", nullptr},
      // A ::first-line on the first line of another's: the inner is alone (FirstLine.TheInnermostOfTwoIsAlone).
      {"<div id=a><div id=b>X</div></div>", "#a::first-line{font-size:30px} #b::first-line{font-size:10px}", nullptr},
      // The first formatted line inside a flow root is the outer block's too (FirstLine.IntoAFlowRoot).
      {"<div id=a><div id=b>X</div></div>", "#a::first-line{font-size:30px} #b{display:flow-root}", nullptr},
      // Past an empty block there is no first formatted line (FirstLine.NoneAfterAnEmptyBlock).
      {"<div id=a><div id=b></div><div id=c>X</div></div>", "#a::first-line{font-size:30px}", nullptr},
      // A box on the line that sets what the ::first-line sets keeps its own (FirstLine.ABoxOnTheLineInheritsFromIt).
      {"<div id=a><span id=s>X</span></div>", "#a::first-line{font-size:30px} #s{font-size:10px}", nullptr},
      {"<div id=a><span id=s>X</span></div>", "#a::first-line{font-size:30px} #s{letter-spacing:1px}", nullptr},
      // A size the ::first-line does not set is the box's own on the line too.
      {"<div id=a><span id=s>X</span></div>", "#a::first-line{letter-spacing:3px} #s{font-size:10px}", nullptr},
      // An atomic inline on the line: its content inherits from it there (FirstLine.AnAtomicInlinesContentInheritsFromIt).
      {"<div id=a>X<span id=s>Y</span></div>", "#a::first-line{font-size:30px} #s{display:inline-block}", nullptr},
      {"<div id=a>X<img id=s></div>", "#a::first-line{font-size:30px} #s{width:1em}", nullptr},
      {"<div id=a><details id=s open></details></div>", "#a::first-line{font-size:30px} #s{display:inline-block}", nullptr},
      {"<div id=a><div id=b>X</div></div>", "#a::first-line{font-size:30px} #b{font-size:10px}", nullptr},
      // Its white space does not apply (FirstLine.WhiteSpaceAndBreakingAreTheElementsOnTheLine, test_text.cpp).
      {"<div id=a>X</div>", "#a::first-line{white-space:pre}", nullptr},
      // The text properties a span reads are the line's own (FirstLine.TextPropertiesAreTheLinesOwn, test_text.cpp).
      {"<div id=a>X</div>", "#a::first-line{text-transform:uppercase}", nullptr},
      {"<div id=a>X</div>", "#a::first-line{font-kerning:none}", nullptr},
      {"<div id=a><div id=b>X</div></div>",
          "#a{text-transform:uppercase} #a::first-line{text-transform:uppercase} #b{text-transform:none} #b::first-line{color:red}",
          nullptr},
      // Checked as the text they are set in: the root inline box's on the line, and a box's there.
      {"<div id=a>X</div>", "#a::first-line{text-autospace:punctuation}",
          "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)"},
      {"<div id=a><span id=s>X</span></div>", "#a::first-line{text-emphasis-style:dot} #s{font-size:10px;line-height:12px}",
          nullptr},
      {"<div id=a><div id=b>X</div></div>",
          "#a{white-space:pre} #a::first-line{white-space:pre} #b{white-space:normal} #b::first-line{color:red}",
          nullptr},
  });
}

// A box's style on the first line is checked as its own is, and what its own was refused for is not refused again.
TEST(FirstLine, ARefusalIsNotRepeatedForTheLine) {
  Page p("<div id=a><span id=s>X</span></div>",
      std::string(kBase) + "#a::first-line{font-size:30px} #s{text-autospace:punctuation}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(std::count(cx.refused.features.begin(), cx.refused.features.end(), std::string(
                "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)")),
      1);
}

// ---- ::first-letter (CSS Pseudo 4, 3) ----

// The first letter is an inline box of its style, the first child of the box its text is in, and takes room on its line.
TEST(FirstLetter, AnInlineBoxThatTakesRoomOnItsLine) {
  Page p("<div id=a>XX <span id=s>XX</span> XX XX <span id=t>XX</span></div>",
      std::string(kBase) + "#a{width:200px} #a::first-letter{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(letter_texts(l), std::vector<std::string>{"X"});
  // The letter is 40px with its 32px ascent: the first line is 40px tall with its baseline at 32px.
  ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 0, 40, 40));
  EXPECT_EQ(l.at(p.el("#s")), R(80, 16, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(60, 40, 40, 20));
}

// Which characters: punctuation before the letter and after it, but not an opening one or a dash after it; white space
// before it collapses away.
TEST(FirstLetter, TheLetterAndItsPunctuation) {
  struct L {
    const char * body;
    const char * text;
  } cases[] = {
      {"<div id=a>(\"X.\" XX</div>", "(\"X.\""},
      {"<div id=a>X( XX</div>", "X"},
      {"<div id=a>X- XX</div>", "X"},
      {"<div id=a>   \n  XX</div>", "X"},
      {"<div id=a><span>XX XX</span></div>", "X"},
      {"<div id=a><div>XX</div><div>YY</div></div>", "X"},
  };
  for (const L & k : cases) {
    Page p(k.body, std::string(kBase) + "#a::first-letter{color:red}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{k.text}) << k.body;
  }
}

// The pattern of CSS Pseudo 4, 3.1, over typographic character units: (P (Zs|P)*)? (L|N|S)
// ((Zs|P-(Ps|Pd))* (P-(Ps|Pd)))?, Zs without U+3000 and, after the letter, without the word separators.
TEST(FirstLetter, TheSpecsPunctuationAndSpaces) {
  struct L {
    const char * body;
    const char * text; // nullptr: none
  } cases[] = {
      // After the letter: closing and quotation marks and other punctuation, of any script.
      {"X\xC2\xBB YY", "X\xC2\xBB"},
      {"X\xC2\xAB YY", "X\xC2\xAB"},
      {"X\xE2\x80\xA6 YY", "X\xE2\x80\xA6"},
      {"X\xE3\x80\x82YY", "X\xE3\x80\x82"},
      {"X\xC2\xBB\xEF\xBC\x88YY", "X\xC2\xBB"}, // then an opening one
      // Not opening punctuation or a dash.
      {"X\xEF\xBC\x88YY", "X"},
      {"X\xE2\x80\x94YY", "X"},
      {"X\xE2\x80\xBFYY", "X\xE2\x80\xBF"}, // connector punctuation
      // A typographic space between, where punctuation follows it.
      {"X\xE2\x80\x83.YY", "X\xE2\x80\x83."},
      {"X\xE2\x80\x83YY", "X"},
      {"X.\xE2\x80\x83YY", "X."},
      // Not a word separator, U+3000, or white space that collapses to a space.
      {"X .YY", "X"},
      {"X\xC2\xA0.YY", "X"},
      {"X\xE3\x80\x80.YY", "X"},
      {"X\n.YY", "X"},
      // Before the letter: any punctuation, and any space between but U+3000.
      {"\xE2\x80\x94XY", "\xE2\x80\x94X"},
      {"\xE2\x80\x9C\xE2\x80\x83XY", "\xE2\x80\x9C\xE2\x80\x83X"},
      {"\xE2\x80\x9C\xC2\xA0XY", "\xE2\x80\x9C\xC2\xA0X"},
      {"\xE2\x80\x9C\n\tXY", "\xE2\x80\x9C\n\tX"},
      {"\xE2\x80\x9C\xE3\x80\x80XY", nullptr},
      // Spaces before any punctuation, as both pinned browsers have them, but for U+3000 and what collapses away.
      {"\xE3\x80\x80XY", "X"},
      {"\xE3\x80\x80\xC2\xA0XY", "\xC2\xA0X"},
      {"\xC2\xA0\xE3\x80\x80XY", "X"},
      {"\xC2\xA0XY", "\xC2\xA0X"},
      {" \n\xC2\xA0XY", "\xC2\xA0X"},
      {"\xC2\xA0 X.Y", "\xC2\xA0 X."},
      {"\xE2\x80\x83(\xC2\xA0X)Y", "\xE2\x80\x83(\xC2\xA0X)"},
      {"\xC2\xA0(<b>X</b>Y", "\xC2\xA0("},
      // Spaces alone in a text of their own are passed over too.
      {"\xE3\x80\x80<b>X</b>Y", "X"},
      // The letter is a letter, number or symbol, with what its unit holds.
      {"1.XY", "1."},
      {"$XY", "$"},
      {"e\xCC\x81.Y", "e\xCC\x81."},
      {"X.\xCC\x81Y", "X.\xCC\x81"},
      {"\xCC\x81XY", nullptr},
  };
  for (const L & k : cases) {
    const std::string body = std::string("<div id=a>") + k.body + "</div>";
    Page p(body.c_str(), std::string(kBase) + "#a{width:400px} #a::first-letter{color:red}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << cx.refused.features[0];
    EXPECT_EQ(letter_texts(l), k.text ? std::vector<std::string>{k.text} : std::vector<std::string>{}) << body;
  }
  // A preserved tab is no space of the pattern, after punctuation.
  Page p("<div id=a>(\tX</div>", std::string(kBase) + "#a{white-space:pre} #a::first-letter{color:red}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(letter_texts(l).empty());
  // Before any, it is taken in as a preserved space is, by both pinned browsers.
  for (const char * before : {"\t", " \t ", "\t\t", "\t("}) {
    Page q((std::string("<div id=a>") + before + "XY</div>").c_str(), std::string(kBase) + "#a{white-space:pre} #a::first-letter{color:red}");
    Context cq(q);
    Laid lq;
    ASSERT_NO_FATAL_FAILURE(lay(lq, cq));
    EXPECT_EQ(letter_texts(lq), std::vector<std::string>{std::string(before) + "X"});
  }
}

// The content language's typographic character unit (CSS Pseudo 4, 3.1): Dutch "ij".
TEST(FirstLetter, DutchIj) {
  struct L {
    const char * body;
    const char * text;
  } cases[] = {
      {"<div id=a lang=nl>IJs</div>", "IJ"},
      {"<div id=a lang=NL-be>ij. X</div>", "ij."},
      {"<div id=a lang=nl>(IJ)s</div>", "(IJ)"},
      {"<div id=a lang=nl>\xC3\xADj\xCC\x81s</div>", "\xC3\xADj\xCC\x81"},
      {"<div id=a lang=nl>Ijs</div>", "I"},
      {"<div id=a lang=nl>Is</div>", "I"},
      {"<div id=a lang=en>IJs</div>", "I"},
      {"<div id=a lang=nld>IJs</div>", "I"},
      {"<div id=a>IJs</div>", "I"},
  };
  for (const L & k : cases) {
    Page p(k.body, std::string(kBase) + "#a::first-letter{color:red}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{k.text}) << k.body;
  }
}

// The first-letter text ends with its text node, as in both pinned browsers: punctuation in the element's next one is not
// the letter's, nor is a letter the punctuation's.
TEST(FirstLetter, PunctuationInTheElementsNextTextNode) {
  struct L {
    const char * body;
    const char * text;
  } cases[] = {
      {"<div id=a>X<!-- -->.Y</div>", "X"},
      {"<div id=a>X<!-- -->.<!-- -->.Y</div>", "X"},
      {"<div id=a>X.<!-- -->\xC2\xBBY</div>", "X."},
      {"<div id=a>(<!-- -->X<!-- -->.Y</div>", "("},
      {"<div id=a>X<b style='display:none'>q</b>.Y</div>", "X"},
      {"<div id=a><span>X<!-- -->.Y</span></div>", "X"},
      {"<div id=a>X<!-- -->(Y</div>", "X"},
      {"<div id=a>XY<!-- -->.</div>", "X"},
      {"<div id=a>X <!-- -->.Y</div>", "X"},
      {"<div id=a><span>X</span>.Y</div>", "X"},
      {"<div id=a><span style='display:contents;color:blue'>X</span>.Y</div>", "X"},
      {"<div id=a>X<span style='display:contents;color:blue'>.Y</span></div>", "X"},
      {"<div id=a>X<b>q</b>.Y</div>", "X"},
      // A forced break or an atomic inline between them.
      {"<div id=a>X<br>.Y</div>", "X"},
      {"<div id=a>X<i style='display:inline-block'></i>.Y</div>", "X"},
  };
  for (const L & k : cases) {
    Page p(k.body, std::string(kBase) + "#a{width:400px} #a::first-letter{color:red}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{k.text}) << k.body;
  }
  // The next block's text is not the letter's.
  Page p("<div id=a>X<div id=d>.Y</div></div>", std::string(kBase) + "#a::first-letter{color:red}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(letter_texts(l), std::vector<std::string>{"X"});
}

// What comes before any letter: an inline-block is content, so there is no first letter, and its own content's first
// letter is not the block's (it does not take part in a block formatting context; a flow root does,
// FirstLetter.IntoAFlowRoot).
TEST(FirstLetter, ContentBeforeTheLetter) {
  const char * bodies[] = {
      "<div id=a><span id=i>XX</span> XX</div>",
  };
  for (const char * b : bodies) {
    Page p(b, std::string(kBase) + "#a::first-letter{font-size:40px} #i{display:inline-block}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(letter_texts(l).empty()) << b;
  }
  // A control character ends the search with none.
  Page p("<div id=a>\x01X</div>", std::string(kBase) + "#a::first-letter{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(letter_texts(l).empty());
}

// Padding on the letter takes room; a first letter on a ::first-line's line takes the line's spacing as the rest does.
TEST(FirstLetter, PaddingAndTheFirstLine) {
  {
    Page p("<div id=a>XX <span id=s>XX</span> XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:200px} #a::first-letter{padding:0 10px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(80, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(60, 20, 40, 20));
  }
  {
    Page p("<div id=a>XX <span id=s>XX</span> XX XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:300px} #a::first-line{letter-spacing:5px} #a::first-letter{font-size:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(95, 16, 50, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(60, 40, 40, 20));
  }
}

// CSS Pseudo 4, 3.5: a ::first-letter inside an inline box inherits from that box, not from its element: #s's
// letter-spacing is the letter's too, so each X takes 22px.
TEST(FirstLetter, InsideAnInlineBoxItInheritsFromIt) {
  Page p("<div id=a><span id=s>XX</span></div>", std::string(kBase) + "#a::first-letter{color:red} #s{letter-spacing:2px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(letter_texts(l), std::vector<std::string>{"X"});
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 44, 20));
}

// CSS Pseudo 4, 3.2 nests the ::first-letters of #a and #b around #b's first letter. Both pinned browsers have #b's alone.
TEST(FirstLetter, TheInnermostOfTwoIsAlone) {
  Page p("<div id=a><div id=b>XX <span id=s>XX</span></div></div>",
      std::string(kBase) + "#a{width:400px} #a::first-letter{font-size:40px} #b::first-letter{padding:0 5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(letter_texts(l), (std::vector<std::string>{"X"}));
  EXPECT_EQ(l.letters[p.el("#a")].size(), 0u);
  ASSERT_EQ(l.letters[p.el("#b")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#b")][0], R(0, 0, 30, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(70, 0, 40, 20));
}

// The first letter of a flow root's first line is its parent's too (CSS Pseudo 4, 3.2's note: only a block container that
// "does not participate in a block formatting context" cannot hold an ancestor's first-letter text).
TEST(FirstLetter, IntoAFlowRoot) {
  Page p("<div id=a><div id=b><span id=s>XX</span></div></div>",
      std::string(kBase) + "#a{width:400px} #a::first-letter{font-size:40px} #b{display:flow-root}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(letter_texts(l), (std::vector<std::string>{"X"}));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 16, 60, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 400, 40));
}

// CSS Pseudo 4, 2.3 and 3.1: past an empty block there is no first formatted line, so no first letter.
TEST(FirstLetter, NoneAfterAnEmptyBlock) {
  Page p("<div id=a><div id=b></div><div id=c>XX</div></div>", std::string(kBase) + "#a::first-letter{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_TRUE(letter_texts(l).empty());
}

// Preserved white space before the letter stays text before it on its line, and the letter is the first-letter text
// (CSS Pseudo 4, 3.2: white space is not "other in-flow content"; both pinned browsers). A preserved segment break
// there ends the first line before the letter: then there is none.
TEST(FirstLetter, AfterPreservedWhiteSpace) {
  const char * sheets[] = {"#a{white-space:pre}", "#a{white-space:pre-wrap}", "#a{white-space:break-spaces}"};
  for (const char * sheet : sheets) {
    Page p("<div id=a>  <span id=s>X</span>X</div>", std::string(kBase) + sheet + " #a::first-letter{font-size:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << sheet;
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{"X"}) << sheet;
    EXPECT_EQ(l.at(p.el("#s")).x, px(40)) << sheet;
    EXPECT_EQ(l.at(p.el("#a")).h, px(40)) << sheet;
  }
  // White space and the letter in one text: it is of the letter's, as in both pinned browsers.
  {
    Page p("<div id=a>  X<span id=s>X</span></div>", std::string(kBase) + "#a{white-space:pre} #a::first-letter{font-size:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{"  X"});
    EXPECT_EQ(l.at(p.el("#s")).x, px(120));
  }
  // Where spaces alone are kept, a line feed and a tab are spaces: they end no line, and are of the letter's.
  for (const char * before : {" \n ", "(\t", "(\n"}) {
    Page p((std::string("<div id=a>") + before + "XY</div>").c_str(), std::string(kBase) + "#a{white-space-collapse:preserve-spaces} #a::first-letter{color:red}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{std::string(before) + "X"});
  }
  const char * none[] = {"#a{white-space:pre}", "#a{white-space:pre-line}"};
  for (const char * sheet : none) {
    Page p("<div id=a> \n XX</div>", std::string(kBase) + sheet + " #a::first-letter{font-size:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << sheet;
    EXPECT_TRUE(letter_texts(l).empty()) << sheet;
    Page q("<div id=a>\xC2\xA0\nXX</div>", std::string(kBase) + sheet + " #a::first-letter{font-size:40px}");
    Context cq(q);
    Laid lq;
    ASSERT_NO_FATAL_FAILURE(lay(lq, cq));
    EXPECT_TRUE(letter_texts(lq).empty()) << sheet;
  }
}

// Punctuation after the letter in another element: the ::first-letter may be made "from one of the elements" (CSS
// Pseudo 4, 3.3), and is the letter's, with the punctuation in its own text after it in its own style.
TEST(FirstLetter, PunctuationInAnotherBoxStaysOut) {
  Page p("<div id=a>X<b id=b>.Y</b></div><div id=c>X.<b>,</b></div>", std::string(kBase) + "div::first-letter{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(letter_texts(l), (std::vector<std::string>{"X", "X."}));
}

// Punctuation before the letter in another element: the first-letter text is in more than one element, and CSS Pseudo 4,
// 3.3 lets the user agent "create the ::first-letter pseudo-element ... from one of the elements, or all elements, or
// simply not create" it. It is made from the first, the punctuation's, with the white space between and the letter
// left out, as both pinned browsers make it, from two text nodes of one element too. With no letter after the punctuation
// on the line there is no first-letter text (3.2).
TEST(FirstLetter, PunctuationBeforeALetterInAnotherBox) {
  struct T {
    const char * body;
    std::vector<std::string> letters;
    double c_x; // #c's x
  } cases[] = {
      {"<div id=a>(<b id=b>X</b><span id=c>Y</span></div>", {"("}, 60},
      {"<div id=a>(<b>(</b><i>X</i><span id=c>Y</span></div>", {"("}, 80},
      {"<div id=a><b>(</b>X<span id=c>Y</span></div>", {"("}, 60},
      {"<div id=a>( <b>X</b><span id=c>Y</span></div>", {"( "}, 100},
      {"<div id=a>(<span></span><b> X</b><span id=c>Y</span></div>", {"("}, 80},
      {"<div id=a>(<!-- -->X<span id=c>Y</span></div>", {"("}, 60},
      {"<div id=a>\xC2\xA0(<!-- -->X<span id=c>Y</span></div>", {"\xC2\xA0("}, 100},
      // No letter after it on the line: none.
      {"<div id=a>(<span style='display:inline-block'>X</span><span id=c>Y</span></div>", {}, 40},
      {"<div id=a>(<span id=c>Y</span><br>X</div>", {"("}, 40},
      {"<div id=a>(<br><span id=c>X</span></div>", {}, 0},
      {"<div id=a>(<span id=c>\x01</span>X</div>", {}, 20},
  };
  for (const T & k : cases) {
    Page p(k.body, std::string(kBase) + "#a{width:400px} #a::first-letter{font-size:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << cx.refused.features[0];
    EXPECT_EQ(letter_texts(l), k.letters) << k.body;
    EXPECT_EQ(l.at(p.el("#c")).x, px(k.c_x)) << k.body;
  }
}

// Punctuation that found no letter is ordinary text, and the next block's first letter is its own.
TEST(FirstLetter, PunctuationWithNoLetterIsForgotten) {
  Page p("<div id=a>(<span style='display:inline-block'>X</span></div><div id=d>X<span id=c>Y</span></div>",
      std::string(kBase) + "div{width:400px} div::first-letter{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(letter_texts(l), std::vector<std::string>{"X"});
  EXPECT_EQ(l.at(p.el("#c")).x, px(40));
}

// The first-letter text is selected from the element's content "including that generated content" (CSS Pseudo 4, 3.2):
// a ::before's text, quotes and counters as they are set; an ::after's when nothing before it has a letter; in a block,
// inline or `display: contents` pseudo-element; inside the pseudo-element, whose style it inherits.
TEST(FirstLetter, InGeneratedContent) {
  struct L {
    const char * body;
    const char * sheet;
    const char * text; // nullptr: none
  } cases[] = {
      {"<div id=a>XX</div>", "#a::before{content:'Y'}", "Y"},
      {"<div id=a>XX</div>", "#a::before{content:'  Y'}", "Y"},
      {"<div id=a>XX</div>", "#a{quotes:'\xC2\xAB' '\xC2\xBB'} #a::before{content:open-quote 'Y'}", "\xC2\xABY"},
      {"<div id=a>XX</div>", "#a{counter-reset:n 7} #a::before{content:counter(n) '. '}", "7."},
      {"<div id=a>XX</div>", "#a{counter-reset:n 7} #a::before{content:counter(n, upper-roman) ' '}", "V"},
      {"<div id=a></div>", "#a::after{content:'Z'}", "Z"},
      {"<div id=a>  </div>", "#a::after{content:'Z'}", "Z"},
      {"<div id=a>XX</div>", "#a::after{content:'Z'}", "X"},
      {"<div id=a>XX</div>", "#a::before{content:'Y';display:block}", "Y"},
      {"<div id=a>XX</div>", "#a::before{content:'Y';display:contents}", "Y"},
      {"<div id=a>XX</div>", "#a::before{content:''}", "X"},
      {"<div id=a>XX</div>", "#a::before{content:'('}", "("},
      {"<div id=a>XX</div>", "#a::before{content:'(Y'}", "(Y"},
      {"<div id=a>(X</div>", "#a::before{content:'(';display:contents}", "("},
      // A reversed counter's starting value is computed from the increments after it (CSS Lists 3, 4.4.2): 4, which the
      // first of three -1s takes to 3, as a reversed list numbers its items. The ::before reads it before them.
      {"<div id=a><b></b><b></b><b></b></div>", "#a{counter-reset:reversed(n)} #a::before{content:counter(n)} b{counter-increment:n -1}",
          "4"},
      // An inline-block is content before any letter, and its own content's first letter is not the block's.
      {"<div id=a>XX</div>", "#a::before{content:'Y';display:inline-block}", nullptr},
      // A block whose first line has no letter: neither has the block it is in.
      {"<div id=a>XX</div>", "#a::before{content:'.';display:block}", nullptr},
  };
  for (const L & k : cases) {
    Page p(k.body, std::string(kBase) + k.sheet + " #a::first-letter{color:red}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << k.sheet << ": " << cx.refused.features[0];
    EXPECT_EQ(letter_texts(l), k.text ? std::vector<std::string>{k.text} : std::vector<std::string>{}) << k.body << k.sheet;
  }
  {
    // The letter is in the ::before, and inherits from it: 2em of its 10px. What it does not take is text after it.
    Page p("<div id=a><span id=s>XX</span></div>",
        std::string(kBase) + "#a::before{content:'YY';font-size:10px} #a::first-letter{font-size:2em}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{"Y"});
    ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
    EXPECT_EQ(l.letters[p.el("#a")][0].w, px(20));
    EXPECT_EQ(l.at(p.el("#s")).x, px(30));
  }
  {
    // Text whose counter value the walk has not reached is set at its end, and the boxes are generated again with it;
    // a value it has reached is set at once.
    struct B {
      const char * reset;
      uint64_t builds;
    } builds[] = {{"#a{counter-reset:reversed(n)}", 2}, {"#a{counter-reset:reversed(n) 5}", 1}, {"#a{counter-reset:n 5}", 1}};
    for (const B & k : builds) {
      Page p("<div id=a><b></b></div>", std::string(kBase) + k.reset + " #a::before{content:counter(n)} b{counter-increment:n -1} "
                                                                       "#a::first-letter{color:red}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_EQ(letter_texts(l), std::vector<std::string>{k.builds == 2 ? "2" : "5"}) << k.reset;
      EXPECT_EQ(glay_context_stats(cx.c).box_builds, k.builds) << k.reset;
    }
  }
  {
    // Punctuation before the letter, in the element: the box is made from it (3.3), and the ::after's text stays out.
    Page p("<div id=a>(</div>", std::string(kBase) + "#a{width:max-content} #a::after{content:'Z'} #a::first-letter{font-size:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(letter_texts(l), std::vector<std::string>{"("});
    EXPECT_EQ(l.at(p.el("#a")).w, px(60));
  }
  {
    // The letter is checked as a box in the ::before under the line height quirks: in its white space (the ::before's,
    // a box of its own with edges or without), and in the ::before's vertical-align, which moves it with no edges, its
    // strut not counted (a box the line height calculation quirk sets aside).
    static const char * const quirks[] = {
        "#a::before{content:'Y';white-space:pre;padding-left:1px} #a::first-letter{color:red}",
        "#a::before{content:'Y';white-space:pre} #a::first-letter{color:red}",
        "#a::before{content:'Y';vertical-align:super} #a::first-letter{font-size:40px}",
    };
    for (const char * sheet : quirks) {
      Page p("<div id=a>XX</div>", std::string(kBase) + sheet);
      Context cx(p, false, GLAY_DOCUMENT_QUIRKS);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << sheet << ": " << cx.refused.features[0];
      EXPECT_EQ(letter_texts(l), std::vector<std::string>{"Y"}) << sheet;
    }
  }
}

TEST(FirstLetter, Refusals) {
  refusals({
      {"<div id=a>X</div>", "#a::first-letter{color:red}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{float:left}", nullptr},
      {"<div id=a>XX</div>", "#a::before{content:'Y'} #a::first-letter{font-size:30px}", nullptr}, // InGeneratedContent
      {"<div id=a>  XX</div>", "#a{white-space:pre} #a::first-letter{font-size:30px}", nullptr}, // AfterPreservedWhiteSpace
      {"<div id=a>(<b>X</b></div>", "#a::first-letter{font-size:30px}", nullptr}, // PunctuationBeforeALetterInAnotherBox
      {"<div id=a>X<b>.Y</b></div>", "#a::first-letter{font-size:30px}", nullptr}, // the letter alone (PunctuationInAnotherBoxStaysOut)
      // The inner of two is alone (FirstLetter.TheInnermostOfTwoIsAlone); past an empty block there is none (FirstLetter.NoneAfterAnEmptyBlock).
      {"<div id=a><div id=b>XX</div></div>", "#a::first-letter{font-size:30px} #b::first-letter{font-size:10px}", nullptr},
      {"<div id=a><div id=b></div>XX</div>", "#a::first-letter{font-size:30px}", nullptr},
      // An initial letter on the outer of two is none.
      {"<div id=a><div id=b>XX</div></div>", "#a::first-letter{initial-letter:2} #b::first-letter{color:red}", nullptr},
      // It inherits from the box it is in (FirstLetter.InsideAnInlineBoxItInheritsFromIt).
      {"<div id=a><span id=s>XX</span></div>", "#a::first-letter{color:red} #s{letter-spacing:2px}", nullptr},
  });
}

// ---- initial-letter (CSS Inline 3, 7) ----

// A two-line drop cap: sized so its cap height spans two lines (16px + 20px over 0.8 is 45px), its baseline on the
// second line's (36px); its margin box (45px wide, from 0 to 45px down) excludes every line it reaches but the first,
// which holds it.
TEST(InitialLetter, ADropCapExcludesTheLinesBesideIt) {
  Page p("<div id=a>XX <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX XX <span id=u>XX</span> XX XX</div>",
      std::string(kBase) + "#a{width:200px} #a::first-letter{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 0, 45, 45));
  EXPECT_EQ(l.at(p.el("#s")), R(85, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(45, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(120, 60, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")).h, px(100));
  // The letter's fragment carries its own laid-out line.
  const char * text = nullptr;
  size_t n = 0;
  ASSERT_EQ(l.letter_fragments[p.el("#a")].size(), 1u);
  const GLAYINLINE_Line * line = glay__inline_fragment_letter(l.letter_fragments[p.el("#a")][0], &text, &n);
  ASSERT_NE(line, nullptr);
  EXPECT_EQ(std::string(text, n), "X");
}

// The letter's alignment points are its face's and the body's (CSS Inline 3, 7.3: the cap height and the alphabetic
// baseline), whatever baseline either paragraph's lines are aligned on (4.1): under every dominant baseline of the
// block, and of the letter alone, the drop cap and the lines beside it are where InitialLetter.ADropCapExcludesTheLinesBesideIt
// has them, and so is an atomic letter (InitialLetter.AlignmentPoints).
TEST(InitialLetter, OnAnyDominantBaseline) {
  for (const char * sheet : {"#a,#b,#c{dominant-baseline:central}", "#a,#b,#c{dominant-baseline:hanging}",
           "#a,#b,#c{dominant-baseline:ideographic}", "#a,#b,#c{dominant-baseline:mathematical}",
           "#a,#b,#c{dominant-baseline:text-top}",
           "#l,#a::first-letter,#c::first-letter{dominant-baseline:central}"}) {
    Page p("<div id=a>XX <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX XX <span id=u>XX</span> XX XX</div>"
           "<div id=b><span id=l>X</span> XX</div><div id=c>XX</div>",
        std::string(kBase) + "#a{width:200px} #a::first-letter{initial-letter:2} #b,#c{width:200px;line-height:30px}"
                             " #l{display:inline-block;initial-letter:2} #c::first-letter{initial-letter:2;"
                             "initial-letter-align:border-box alphabetic} " + sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << sheet << ": " << cx.refused.features[0];
    ASSERT_EQ(l.letters[p.el("#a")].size(), 1u) << sheet;
    EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 0, 45, 45)) << sheet;
    EXPECT_EQ(l.at(p.el("#s")), R(85, 0, 40, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#t")), R(45, 40, 40, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#u")), R(120, 60, 40, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#a")).h, px(100)) << sheet;
    EXPECT_EQ(l.at(p.el("#l")).y - l.at(p.el("#b")).y, px(5)) << sheet;
    EXPECT_EQ(l.at(p.el("#l")).h, px(46)) << sheet;
    ASSERT_EQ(l.letters[p.el("#c")].size(), 1u) << sheet;
    EXPECT_EQ(l.letters[p.el("#c")][0].y - l.at(p.el("#c")).y, px(5)) << sheet;
    EXPECT_EQ(l.letters[p.el("#c")][0].h, px(46)) << sheet;
  }
}

// A ruby container that is the initial letter is laid out as the ruby it is in the letter's paragraph, as a ruby in a
// span that is the letter is: its atomic inlines, its base's and its annotation's, are laid out there once, and the
// lines beside the letter are the same.
TEST(InitialLetter, ARubyContainerThatIsTheLetter) {
  const std::string sheet = std::string(kBase) +
      "#a{width:200px} #r{initial-letter:2} #i,#j{display:inline-block;width:10px;height:10px}";
  const std::string ruby = "X<i id=i></i><rt>X<i id=j></i></rt>";
  const std::string rest = " <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX</div>";
  Page own("<div id=a><ruby id=r>" + ruby + "</ruby>" + rest, sheet);
  Page wrapped("<div id=a><span id=r><ruby>" + ruby + "</ruby></span>" + rest, sheet);
  Context cx(own), cy(wrapped);
  Laid a, b;
  ASSERT_NO_FATAL_FAILURE(lay(a, cx));
  ASSERT_NO_FATAL_FAILURE(lay(b, cy));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  for (const char * id : {"#r", "#i", "#j", "#s", "#t"}) {
    EXPECT_EQ(a.at(own.el(id)), b.at(wrapped.el(id))) << id;
  }
  EXPECT_EQ(a.at(own.el("#a")).h, b.at(wrapped.el("#a")).h);
  EXPECT_NE(a.at(own.el("#s")).x, 0);
}

// CSS Inline 3, Applicability: `initial-letter` applies to an inline box that is the first child of its parent, each
// inline box it is in a first child with `initial-letter: normal`; one whose content is its text is laid out as a
// ::first-letter's is (InitialLetter.ADropCapExcludesTheLinesBesideIt), its text its own paragraph. Elsewhere its used
// value is `normal`: a second child, or one in an initial letter.
TEST(InitialLetter, AFirstMostInlineBox) {
  {
    Page p("<div id=a><i><span id=l>XX</span></i> <span id=s>XX</span> XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:200px} #l{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 90, 45));
    EXPECT_EQ(l.at(p.el("#s")), R(90, 0, 40, 20));
    // The letter reaches 5px into the third line, which keeps clear of it too.
    EXPECT_EQ(l.at(p.el("#t")), R(150, 20, 40, 20));
  }
  const char * normal[] = {
      "<div id=a>X<span id=l>XX</span> <span id=s>XX</span></div>",
      "<div id=a><b></b><span id=l>XX</span> <span id=s>XX</span></div>",
  };
  const char * sheets[] = {"#l{initial-letter:2}", "#l{initial-letter:2}"};
  for (size_t i = 0; i < 2; i++) {
    Page p(normal[i], std::string(kBase) + "#a{width:200px} " + sheets[i]);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << normal[i] << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).h, px(20)) << normal[i];
  }
  {
    // An outside marker is outside the line: the first box in the list item's content is first-most.
    Page p("<ul style='margin:0;padding:0'><li id=a><span id=l>XX</span> XX</li></ul>", std::string(kBase) + "#l{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#l")).h, px(45));
  }
}

// CSS Inline 3, Sizing the Initial Letter Box: "if the initial letter's preferred width/preferred height is definite,
// use that value (clamped as required by the min size and max size properties, and handling 'box-sizing' as required)
// for that dimension of the box". The 45px letter in a box 60px wide and 30px tall: its exclusion is that box, so the
// first line goes on at 60px, the second beside it, and the third, below its 30px, at the line's start. Its glyphs stay
// where the alignment puts them, at its content box's start. (A first-most inline box: markup does not apply `width`
// and `height` to a ::first-letter.)
TEST(InitialLetter, ADefiniteSizeIsItsBoxs) {
  {
    Page p("<div id=a><span id=l>X</span>X <span id=s>XX</span> XX XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:200px} #l{initial-letter:2;width:60px;height:30px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 60, 30));
    EXPECT_EQ(l.at(p.el("#s")), R(100, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 40, 40, 20));
  }
  {
    // A percentage is of the block's inline size; box-sizing counts the padding in; a min size holds an automatic
    // size too (it applies to every box that accepts width, CSS Sizing 3, 5.2); a max size holds a preferred one.
    Page p("<div><span id=a>X</span>X</div><div><span id=b>X</span>X</div><div><span id=c>X</span>X</div>"
           "<div><span id=d>X</span>X</div>",
        std::string(kBase) + "div{width:200px} span{initial-letter:2} #a{width:50%}"
                             " #b{width:60px;padding:0 5px;box-sizing:border-box} #c{min-width:50px} #d{width:80px;max-width:70px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#a")).w, px(100));
    EXPECT_EQ(l.at(p.el("#b")).w, px(60));
    EXPECT_EQ(l.at(p.el("#c")).w, px(50));
    EXPECT_EQ(l.at(p.el("#d")).w, px(70));
  }
  {
    // Under border-box alignment its line-under border edge is its under alignment point, the second baseline (36px),
    // and stays there: a 30px box is 6px down. Its font size is the alignment's (36px: no layout is required in it).
    Page p("<div id=a><span id=l>X</span>X</div>",
        std::string(kBase) + "#a{width:200px} #l{initial-letter:2;initial-letter-align:border-box;height:30px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 6, 36, 30));
  }
  {
    // initial-letter-wrap's percentage is of the letter's width, its definite one: 50% of 60px is 30px.
    Page p("<div id=a><span id=l>X</span>X <span id=s>XX</span> XX XX XX</div>"
           "<div id=b><span id=m>X</span>X <span id=t>XX</span> XX XX XX</div>",
        std::string(kBase) + "div{width:200px} #l,#m{initial-letter:2;width:60px} #l{initial-letter-wrap:50%}"
                             " #m{initial-letter-wrap:30px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")).x, l.at(p.el("#t")).x);
    EXPECT_NE(l.at(p.el("#s")).x, px(100));
  }
  {
    // A percentage height is of the block's definite height: 50% of 60px.
    Page p("<div id=a><span id=l>X</span>X</div>", std::string(kBase) + "#a{width:200px;height:60px} #l{initial-letter:2;height:50%}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).h, px(30));
  }
  {
    // Its definite width is its contribution: 60px and 20px in a max-content container. In a min-content one the text
    // that has no room beside the letter goes below it, as beside a float, so it is the letter's 60px alone (CSS Sizing
    // 3, the min-content size: a float's in a containing block of no width).
    Page p("<div id=a><span id=l>X</span>X</div><div id=b><span id=m>X</span>X XX</div>",
        std::string(kBase) + "#a{width:max-content} #b{width:min-content} #l,#m{initial-letter:2;width:60px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#a")).w, px(80));
    EXPECT_EQ(l.at(p.el("#b")).w, px(60));
  }
}

// Under a ::first-line the letter's alignment points are the root inline box's on the first line, which is the
// ::first-line's (CSS Inline 3, 7.3; CSS Pseudo 4, 2.4), and the lines it spans are paced by the containing block's own
// line-height (Font Sizing of Initial Letters). At 40px (line-height 1: a 40px first line) the first baseline is 32px and
// the cap height 32px, so the over point is at 0; the under point one 20px line lower is at 52px: a 52px cap height is a
// 65px letter. At a 30px line height and 20px text the first baseline is 21px and the over point 5px; the under point
// is at 41px, a 36px cap height, a 45px letter.
TEST(InitialLetter, UnderAFirstLine) {
  {
    Page p("<div id=a>XX <span id=s>XX</span> XX XX XX XX <span id=t>XX</span> XX</div>",
        std::string(kBase) + "#a{width:300px} #a::first-line{font-size:40px} #a::first-letter{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
    EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 0, 65, 65));
    EXPECT_EQ(l.at(p.el("#s")), R(145, 0, 80, 40));
    EXPECT_EQ(l.at(p.el("#t")), R(65, 60, 40, 20));
  }
  {
    Page p("<div id=a>XX <span id=s>XX</span> XX XX</div>",
        std::string(kBase) + "#a{width:300px} #a::first-line{line-height:30px} #a::first-letter{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
    EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 5, 45, 45));
  }
}

// Its margins are on the sides its own direction names (CSS 2 §8.6), which it inherits from the box it is in (CSS
// Pseudo 4 #first-letter-styling does not list `direction` among what applies to it, and markup does not apply it):
// right to left, its start margin (7px) is on the right and its end margin (3px) on the left, where the line starts.
TEST(InitialLetter, ItsMarginsAreOnTheSidesItsDirectionNames) {
  Page p("<div id=a><span style=direction:rtl>XX</span> <span id=s>XX</span> XX XX</div>",
      std::string(kBase) + "#a{width:200px} #a::first-letter{initial-letter:2;margin-left:3px;margin-right:7px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#a")][0], R(3, 0, 45, 45));
}

// Under unicode-bidi: plaintext the first line's base direction is its bidi paragraph's (CSS Text 3, 7.3), and an
// initial letter is at that line's start (CSS Inline 3, 7): in a left-to-right block whose text is Hebrew, at the right,
// and the lines beside it are set from the right short of it; Latin text keeps it at the left.
TEST(InitialLetter, UnderPlaintextItIsAtTheFirstLinesStart) {
  Page p("<div id=a>אב <span id=s>גד</span> הו <span id=u>וז</span> חט יכ למ</div><div id=b>XX <span id=t>XX</span> XX XX</div>",
      std::string(kBase) + "div{width:200px;unicode-bidi:plaintext} div::first-letter{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#a")][0], R(166.25, 0, 33.75, 36)); // (its outline, which does not go below the baseline)
  // The letter's box is as wide as its outline, א's side bearings being 5.625px at its size (45px of advance), and at the line's
  // start; ב (20px) is at its end, then a space and גד.
  EXPECT_EQ(l.at(p.el("#s")), R(86.25, 0, 40, 20));
  // The second line, beside the letter too, is set from the right short of it: 40px back from 166.25.
  EXPECT_EQ(l.at(p.el("#u")), R(126.25, 20, 40, 20));
  ASSERT_EQ(l.letters[p.el("#b")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#b")][0], R(0, 60, 45, 45));
  EXPECT_EQ(l.at(p.el("#t")), R(85, 60, 40, 20));
}

// Under a kept ::first-line the ordinary paragraph goes on below the first line: its lines ask for room where they
// are, so the third line is clear of a two-line cap.
TEST(InitialLetter, TheOrdinaryParagraphGoesOnBelowTheFirstLine) {
  Page p("<div id=a>XX <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX XX <span id=u>XX</span> XX XX</div>",
      std::string(kBase) + "#a{width:200px} #a::first-line{word-spacing:5px} #a::first-letter{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 0, 45, 45));
  EXPECT_EQ(l.at(p.el("#s")), R(90, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(45, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(120, 60, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")).h, px(100));
}

// initial-letter-wrap's percentages are "relative to logical width of (last fragment of) initial letter" (CSS Inline 3,
// 7.5): 20% of the 45px letter (border box 45 + 2 + 3 = 50px) is 10px, as the length 10px is.
TEST(InitialLetter, WrapPercentagesAreOfTheLettersWidth) {
  Page p("<div id=a>XX <span id=s>XX</span> XX XX</div><div id=b>XX <span id=t>XX</span> XX XX</div>"
         "<div id=c>XX <span id=u>XX</span> XX XX</div>",
      std::string(kBase) + "div{width:300px} div::first-letter{initial-letter:2;padding-left:2px;border-right:solid 3px}"
                           " #a::first-letter{initial-letter-wrap:20%} #b::first-letter{initial-letter-wrap:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#s")).x, l.at(p.el("#t")).x);
  EXPECT_EQ(l.at(p.el("#s")).w, l.at(p.el("#t")).w);
  EXPECT_NE(l.at(p.el("#s")).x, l.at(p.el("#u")).x);
}

// A length "behaves the same as first except that the adjustment to the first line is given explicitly" (CSS Inline
// 3, initial-letter-wrap), and `first` "behaves as none if the first typographic character unit after the initial
// letter belongs to Unicode General Category Zs": after a space, a length moves nothing (#s as #t); with none, it moves
// the first line's start (#u, 10px on).
TEST(InitialLetter, ALengthAfterASpaceBehavesAsNone) {
  Page p("<div id=a>X <span id=s>XX</span></div><div id=b>X <span id=t>XX</span></div><div id=c>XX <span id=u>XX</span></div>",
      std::string(kBase) + "div{width:300px} div::first-letter{initial-letter:2} #a::first-letter,#c::first-letter{initial-letter-wrap:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#s")).x, l.at(p.el("#t")).x);
  EXPECT_EQ(l.at(p.el("#u")).x, px(95));
}

// "Collapsible white space between a sunken initial and subsequent content on its originating line is collapsed away" (CSS Inline 3,
// 7.8.1), whatever box it is in; not that after a raised one, a no-break space or one that is preserved. A letter of two lines is 45px
// wide, a space 20px.
TEST(InitialLetter, WhiteSpaceAfterASunkenLetter) {
  const struct {
    const char * body, * style;
    double x;
  } cases[] = {{"X <i id=s></i>", "", 45}, {"X <b> <i id=s></i></b>", "", 45}, {"X  X<i id=s></i>", "", 65}, {"X&nbsp;<i id=s></i>", "", 65},
      {"X <i id=s></i>", "#a::first-letter{initial-letter:2 1}", 65}, {"X <i id=s></i>", "#a{white-space:pre-wrap}", 65},
      {"<b><u id=u>X</u> </b><i id=s></i>", "#u{display:inline-block;initial-letter:2} #a::first-letter{initial-letter:normal}", 20},
      {"<u id=u>X</u> <i id=s></i>", "#u{display:inline-block;initial-letter:2 1} #a::first-letter{initial-letter:normal}", 40}};
  for (const auto & k : cases) {
    Page p((std::string("<div id=a>") + k.body + "</div>").c_str(),
        std::string(kBase) + "div{width:300px} div::first-letter{initial-letter:2} #s{display:inline-block;width:5px;height:5px}" + k.style);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")).x, px(k.x)) << k.body << " " << k.style;
  }
}

// White space in the letter's text, before the letter, is content and not a side bearing of the outlines its box is sized to: a
// space of any width, at the letter's size, and a preserved tab, to the block container's stops. After the letter any of General
// Category Zs leaves an `initial-letter-wrap` length without effect.
TEST(InitialLetter, WhiteSpaceInTheLettersTextIsContent) {
  const struct {
    const char * body, * style;
    double x;
  } cases[] = {{"X", "", 45}, {" X", "", 90}, {"&nbsp;X", "", 90}, {"&emsp;X", "", 90}, {"&#9;X", "", 125}, {" &#9;X", "", 125},
      {"&#9;&#9;X", "", 205}, {"&#9;X", "#a{tab-size:30px}", 75}, {"&#9;X", "#a{letter-spacing:5px}", 145},
      {"&#9;X", "#a::first-letter{font-size:50px;letter-spacing:3px}", 125},
      {"X&emsp;", "#a::first-letter{initial-letter-wrap:10px}", 65}, {"X", "#a::first-letter{initial-letter-wrap:10px}", 55}};
  for (const auto & k : cases) {
    Page p((std::string("<div id=a>") + k.body + "<i id=s></i></div>").c_str(),
        std::string(kBase) + "div{width:300px;white-space:pre;tab-size:4} div::first-letter{initial-letter:2} "
                             "#s{display:inline-block;width:5px;height:5px}" + k.style);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")).x, px(k.x)) << k.body << " " << k.style;
  }
}

// `tab-size` on a ::first-letter has no effect, inline, floated or an initial letter (both pinned browsers): its tab is the
// block container's, and an inline box's around it is that box's.
TEST(FirstLetter, TabSizeIsTheParents) {
  const struct {
    const char * body, * style;
    double x;
  } cases[] = {{"&#9;X", "", 100}, {"&#9;X", "#a::first-letter{tab-size:1}", 100}, {"&#9;X", "#a::first-letter{tab-size:30px}", 100},
      {"&#9;X", "#a::first-letter{tab-size:1;float:left}", 100}, {"&#9;X", "#a::first-letter{tab-size:1;initial-letter:2}", 125},
      {"<b>&#9;X</b>", "b{tab-size:2} #a::first-letter{tab-size:1}", 60}, {"&#9;X", "#a::first-line{color:red} #a::first-letter{tab-size:1}", 100}};
  for (const auto & k : cases) {
    Page p((std::string("<div id=a>") + k.body + "<i id=s></i></div>").c_str(),
        std::string(kBase) + "div{width:300px;white-space:pre;tab-size:4} div::first-letter{color:red} "
                             "#s{display:inline-block;width:5px;height:5px}" + k.style);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")).x, px(k.x)) << k.body << " " << k.style;
  }
}

// White space before the letter that collapses is no text before it: the letter is still the first-most thing on the
// line, and an initial letter.
TEST(InitialLetter, AfterWhiteSpaceThatCollapses) {
  Page p("<div id=a>\n   XX <span id=s>XX</span> XX XX XX XX XX</div>",
      std::string(kBase) + "#a{width:200px} #a::first-letter{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_EQ(l.letters[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.letters[p.el("#a")][0], R(0, 0, 45, 45));
  EXPECT_EQ(l.at(p.el("#s")), R(85, 0, 40, 20));
}

// A raised cap (sink below size) moves every line down, and the block holds the letter.
TEST(InitialLetter, ARaisedCapMovesTheLinesDown) {
  Page p("<div id=a>XX <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX XX</div><div id=b>X</div>",
      std::string(kBase) + "#a{width:200px} #a::first-letter{initial-letter:2 1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(85, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 60, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")).y, px(100));
}

// An initial letter whose content holds inline boxes: they are in its own paragraph at its used size (CSS Inline 3,
// 7.2), each a fragment in the letter's with its own edges. #l's XX is set at 45px (90 by 45px), #b's X the second 45px
// of it; with 5px of padding on each side #b takes 55px and the letter 100px.
TEST(InitialLetter, ItsContentHoldsBoxes) {
  {
    Page p("<div id=a><span id=l>X<b id=b>X</b></span> <span id=s>XX</span> XX XX</div>",
        std::string(kBase) + "#a{width:300px} #l{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 90, 45));
    EXPECT_EQ(l.rects[p.el("#l")].size(), 1u); // its own box is the letter's fragment, not one inside it
    EXPECT_EQ(l.at(p.el("#b")), R(45, 0, 45, 45));
    EXPECT_EQ(l.at(p.el("#s")), R(90, 0, 40, 20));
  }
  {
    // The block's indent and alignment are its lines', not the letter's own line's (it inherits them).
    Page p("<div id=a><span id=l>X<b id=b>X</b></span> <span id=s>XX</span></div>",
        std::string(kBase) + "#a{width:300px;text-indent:10px;text-align:center} #l{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).w, px(90));
    EXPECT_EQ(l.at(p.el("#b")).x - l.at(p.el("#l")).x, px(45));
  }
  {
    // A box of another computed font-size is set at the letter's used size too, as the same box with the letter's: CSS
    // Inline 3 calculates one "font size used for sizing the initial letter contents" (ISSUE 4988 asks about descendants).
    // Its em lengths are its computed font-size's: 1em of padding is 30px.
    Page p("<div id=a><span id=l>X<b id=b>X</b></span> <span id=s>XX</span> XX XX</div>"
           "<div id=c><span id=m>X<b id=d>X</b></span> <span id=t>XX</span> XX XX</div>",
        std::string(kBase) +
            "#a,#c{width:300px} #l,#m{initial-letter:2} #b{font-size:30px} #d{font-size:30px;padding-left:1em}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 90, 45));
    EXPECT_EQ(l.at(p.el("#b")), R(45, 0, 45, 45));
    EXPECT_EQ(l.at(p.el("#s")), R(90, 0, 40, 20));
    const int32_t c = l.at(p.el("#c")).y;
    EXPECT_EQ(l.at(p.el("#m")), R(0, c / 64.0, 120, 45));
    EXPECT_EQ(l.at(p.el("#d")), R(45, c / 64.0, 75, 45));
    EXPECT_EQ(l.at(p.el("#t")), R(120, c / 64.0, 40, 20));
  }
  {
    Page p("<div id=a><span id=l>X<b id=b>X</b>X</span> <span id=s>XX</span></div>",
        std::string(kBase) + "#a{width:300px} #l{initial-letter:2;padding:4px 0 0 3px} b{padding:2px 5px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    // Its 4px of padding over reach above the first line, which moves the lines down 4px.
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 148, 49));
    EXPECT_EQ(l.at(p.el("#b")), R(48, 2, 55, 49));
    EXPECT_EQ(l.at(p.el("#s")), R(148, 4, 40, 20));
  }
}

// An atomic initial letter (CSS Inline 3, Initial Letter Layout): an inline-block whose automatic block size "is
// determined as for an inline initial letter with border-box alignment, and is definite": its border box spans the
// body's cap height on the first line (16px) and one more line (20px), 36px, at the top of the first line. Its width is
// its content's (shrink-to-fit, 20px), and its margin box is excluded from the lines it reaches: the first line holds
// it and goes on after it, the second starts after it.
TEST(InitialLetter, AnAtomicInitialLetter) {
  {
    Page p("<div id=a><span id=l>X</span> <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX <span id=u>XX</span></div>",
        std::string(kBase) + "#a{width:200px} #l{display:inline-block;initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 20, 36));
    EXPECT_EQ(l.at(p.el("#s")), R(20, 0, 40, 20)); // (the space after it is collapsed away)
    EXPECT_EQ(l.at(p.el("#t")), R(80, 20, 40, 20));
    EXPECT_EQ(l.at(p.el("#u")), R(60, 40, 40, 20)); // the third line, clear of it, starts at the line's start
  }
  {
    // Placed by its content box's under edge (7.3: "If the initial letter is an atomic inline, use its over and under
    // content-box edges"): 3px of padding and 2px of border hang below the second baseline, and its border box (36px,
    // the automatic size) starts 5px down. Under border-box alignment its border box's under edge is on it.
    Page p("<div id=a><span id=l>X</span> XX</div><div id=b><span id=m>X</span> XX</div>",
        std::string(kBase) + "div{width:200px} span{display:inline-block;initial-letter:2;padding:3px;border:solid 2px}"
                             " #m{initial-letter-align:border-box}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 5, 30, 36));
    EXPECT_EQ(l.at(p.el("#m")).y - l.at(p.el("#b")).y, px(0));
    EXPECT_EQ(l.at(p.el("#m")).h, px(36));
  }
  {
    // A definite height is its own; a min-height holds the automatic one, and a letter taller than its place reaches
    // above the first line, which moves every line down by what it reaches (14px). Sunk three lines, its under edge is
    // on the third baseline (56px).
    Page p("<div id=a><span id=l>X</span> XX</div><div id=b><span id=m>X</span> XX</div><div id=c><span id=n>X</span> XX</div>",
        std::string(kBase) + "div{width:200px} span{display:inline-block} #l{initial-letter:2;height:10px}"
                             " #m{initial-letter:2;min-height:50px} #n{initial-letter:3}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 26, 20, 10));
    EXPECT_EQ(l.at(p.el("#m")).h, px(50));
    EXPECT_EQ(l.at(p.el("#m")).y - l.at(p.el("#b")).y, px(0));
    EXPECT_EQ(l.lines[p.el("#b")][0].y - l.at(p.el("#b")).y, px(14));
    EXPECT_EQ(l.at(p.el("#n")).h, px(56));
    EXPECT_EQ(l.at(p.el("#n")).y - l.at(p.el("#c")).y, px(0));
  }
  {
    // Its definite block size is what its preferred aspect ratio transfers: 36px tall at 2:1 is 72px wide, in its
    // layout and in its contribution to a max-content container (72px and 40px: the letter counted once).
    // (A replaced element's: Replaced.AnAtomicInitialLetter.)
    Page p("<div id=a><span id=l></span> XX</div><div id=b><span id=m></span> XX</div>",
        std::string(kBase) + "#a{width:200px} #b{width:max-content} span{display:inline-block;aspect-ratio:2;initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 72, 36));
    EXPECT_EQ(l.at(p.el("#b")).w, px(112));
  }
  {
    // initial-letter-wrap: first, after a space, behaves as none; a length moves the first line's start by it, and
    // after a space it too behaves as none ("behaves the same as first except that the adjustment to the first line is
    // given explicitly").
    Page p("<div id=a><span id=l>X</span> <span id=s>XX</span></div><div id=b><span id=m>X</span><span id=t>XX</span></div>"
           "<div id=c><span id=n>X</span> <span id=u>XX</span></div>",
        std::string(kBase) + "div{width:200px} #l,#m,#n{display:inline-block;initial-letter:2} #l{initial-letter-wrap:first}"
                             " #m,#n{initial-letter-wrap:10px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")).x, px(20));
    EXPECT_EQ(l.at(p.el("#t")).x, px(30));
    EXPECT_EQ(l.at(p.el("#u")).x, px(20));
  }
  {
    // Its margin box is what the lines keep clear of: 5px before it and 3px after.
    Page p("<div id=a><span id=l>X</span> <span id=s>XX</span> XX XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:200px} #l{display:inline-block;initial-letter:2;margin:0 3px 0 5px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(5, 0, 20, 36));
    EXPECT_EQ(l.at(p.el("#s")).x, px(28));
    EXPECT_EQ(l.at(p.el("#t")), R(88, 20, 40, 20)); // the second line starts at 28px: XX, then t
  }
  {
    // On the first line under a ::first-line: sized against the ::first-line's root inline box, as an inline letter
    // is (InitialLetter.UnderAFirstLine): at 40px the over point is at 0 and the under point at 52px.
    Page p("<div id=a><span id=l>X</span> XX</div>",
        std::string(kBase) + "#a{width:300px} #a::first-line{font-size:40px} #l{display:inline-block;initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).y, px(0));
    EXPECT_EQ(l.at(p.el("#l")).h, px(52));
  }
}

// `initial-letter-wrap: all`, and `first` where no space follows (which "behaves as for all on the first line"), fit
// the lines to "the initial letter's glyph outline". An atomic inline has none: the reading built takes its margin box,
// as Sizing the Initial Letter Box counts an atomic inline's margin box with the glyph outlines. What `shape-margin`
// expands it by "is clipped by the initial letter's margin edges", so both lay out as `none`: every line beside it
// starts at its margin box's end (20px of content and 5px of margin), on the first line and the second.
TEST(InitialLetter, AnAtomicLettersOutlineIsItsMarginBox) {
  for (const char * wrap : {"all", "first", "none"}) {
    Page p("<div id=a><span id=l>X</span><span id=s>XX</span> XX XX <span id=t>XX</span></div>",
        std::string(kBase) + "#a{width:150px} #l{display:inline-block;initial-letter:2;margin-right:5px;"
                             "initial-letter-wrap:" + wrap + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << wrap << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 20, 36)) << wrap;
    EXPECT_EQ(l.at(p.el("#s")), R(25, 0, 40, 20)) << wrap;
    EXPECT_EQ(l.at(p.el("#t")), R(85, 20, 40, 20)) << wrap;
  }
}

// An atomic initial letter orthogonal to its block container: "if the box has an automatic block size (height: auto),
// then its block size is determined as for an inline initial letter with border-box alignment" (Sizing the Initial
// Letter Box). The size so determined spans the lines, in the block container's block axis, which is the vertical-rl
// box's inline axis: its height is the span (36px), its width its one vertical line of content (20px, shrink-to-fit in
// its own block axis). A definite height is its own, a max-height holds the span, and padding past the span is kept.
// In its line it is the letter as any other is: the first two lines start after its 20px.
TEST(InitialLetter, AnOrthogonalAtomicInitialLetter) {
  {
    Page p("<div id=a><span id=l>X</span><span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX <span id=u>XX</span></div>"
           "<div id=b><span id=m>X</span>XX</div><div id=c><span id=n>X</span>XX</div><div id=d><span id=o>X</span>XX</div>",
        std::string(kBase) + "div{width:200px} span[id=l],#m,#n,#o{display:inline-block;writing-mode:vertical-rl;initial-letter:2}"
                             " #m{height:50px} #n{max-height:30px} #o{padding:25px 0}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 20, 36));
    EXPECT_EQ(l.at(p.el("#s")), R(20, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(80, 20, 40, 20));
    EXPECT_EQ(l.at(p.el("#u")), R(60, 40, 40, 20));
    EXPECT_EQ(l.at(p.el("#m")).h, px(50));
    EXPECT_EQ(l.at(p.el("#n")).h, px(30));
    EXPECT_EQ(l.at(p.el("#o")).h, px(50)); // its padding is more than the span: its border box holds it
  }
  {
    // In a vertical block container a horizontal one: the span is down the lines' block axis, right to left, which is
    // its width (36px); its height is its one line (20px).
    Page p("<div id=a><span id=l>X</span>XX XX</div>",
        std::string(kBase) + "#a{writing-mode:vertical-rl;height:200px} #l{display:inline-block;writing-mode:horizontal-tb;initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).w, px(36));
    EXPECT_EQ(l.at(p.el("#l")).h, px(20));
  }
  {
    // Its content wraps at the span: "X X" is two 20px columns in 36px, 40px wide. So does its contribution: an
    // inline-block holding it and a Y is 60px wide.
    Page p("<div id=a><span id=l>X X</span>Y</div><div id=w style='display:inline-block'><span id=m>X X</span>Y</div>",
        std::string(kBase) + "#a{width:200px} #l,#m{display:inline-block;writing-mode:vertical-rl;initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).w, px(40));
    EXPECT_EQ(l.at(p.el("#l")).h, px(36));
    EXPECT_EQ(l.at(p.el("#w")).w, px(60));
    EXPECT_EQ(l.at(p.el("#m")).w, px(40));
  }
}

// The root inline box's alignment points for each initial-letter-align (CSS Inline 3, 7.3), which an atomic letter's
// content box edges, and any letter's border box under border-box, are matched to. At 20px Ahem in 30px lines the first
// baseline is 21px down (5px of half-leading and the 16px ascent), the second 51px; Ahem has no BASE table. alphabetic:
// the cap height (16px) over, the baseline under: 5px to 51px. ideographic: without icft and icfb, the ascent and the
// descent (4px): 5px to 55px. hanging: without a hang baseline, .6em (12px) over: 9px to 51px. leading: the half-leading
// edges, 0 to 60px. An atomic letter's automatic block size is the span between them and it is placed on them.
TEST(InitialLetter, AlignmentPoints) {
  struct T {
    const char * align;
    double y, h;
  } cases[] = {{"alphabetic", 5, 46}, {"ideographic", 5, 50}, {"hanging", 9, 42}, {"leading", 0, 60}};
  for (const T & t : cases) {
    Page p("<div id=a><span id=l>X</span> XX</div><div id=b>XX</div>",
        std::string(kBase) + "div{width:200px;line-height:30px} #l{display:inline-block;initial-letter:2;initial-letter-align:" +
            t.align + "} #b::first-letter{initial-letter:2;initial-letter-align:border-box " + t.align + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << t.align << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).y - l.at(p.el("#a")).y, px(t.y)) << t.align;
    EXPECT_EQ(l.at(p.el("#l")).h, px(t.h)) << t.align;
    ASSERT_EQ(l.letters[p.el("#b")].size(), 1u) << t.align;
    EXPECT_EQ(l.letters[p.el("#b")][0].y - l.at(p.el("#b")).y, px(t.y)) << t.align;
    EXPECT_EQ(l.letters[p.el("#b")][0].h, px(t.h)) << t.align;
  }
  {
    // Sunk one line of two (raise), it keeps its size, its under edge on the first line's under point: 30px higher.
    Page p("<div id=a><span id=l>X</span> XX</div>",
        std::string(kBase) + "div{width:200px;line-height:30px} #l{display:inline-block;initial-letter:2 raise;initial-letter-align:leading}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")).h, px(60));
    EXPECT_EQ(l.lines[p.el("#a")][0].y - l.at(p.el("#l")).y, px(30));
  }
}

// `initial-letter-wrap: grid` rounds the exclusion up to a multiple of the containing block's `1ic` and letter spacing
// (CSS Inline 3, 7.5), its end edge on the character grid, and `justify-self` puts the letter in the room that adds.
TEST(InitialLetter, WrapOnTheCharacterGrid) {
  const struct {
    const char * sheet;
    Rect letter, first;
  } cases[] = {
      {"", R(0, 0, 45, 45), R(60, 0, 120, 20)},
      {"#s{justify-self:end}", R(15, 0, 45, 45), R(60, 0, 120, 20)},
      // (Its box is its outline's, without the letter spacing after it.)
      {"#s{justify-self:center}#a{letter-spacing:10px}", R(7.5, 0, 45, 45), R(0, 45, 180, 20)},
      {"#s{display:inline-block}", R(0, 0, 20, 36), R(20, 0, 120, 20)},
      {"#s{display:inline-block;letter-spacing:0}#a{letter-spacing:2px}", R(0, 0, 20, 36), R(22, 0, 132, 20)},
      // Right to left the end edge is the left one.
      {"#a{direction:rtl}", R(155, 0, 45, 45), R(20, 0, 120, 20)},
      {"#a{direction:rtl}#s{justify-self:end}", R(140, 0, 45, 45), R(20, 0, 120, 20)},
      {"#a{direction:rtl}#s{display:inline-block}", R(180, 0, 20, 36), R(60, 0, 120, 20)},
  };
  for (const auto & k : cases) {
    Page p("<div id=a><span id=s>X</span><span id=t>XXXXXX</span> <span id=u>XXXXXX</span></div>",
        std::string(kBase) + "#a{width:200px} #s{initial-letter:2;initial-letter-wrap:grid}" + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")), k.letter) << k.sheet;
    EXPECT_EQ(l.at(p.el("#t")), k.first) << k.sheet;
  }
}

// The used size of a letter is the one that fills its lines (CSS Inline 3, Font Sizing of Initial Letters), so `font-size-adjust` on it
// does not change that, nor on a box or a ruby annotation in it; on the containing block it changes the cap height of the first
// line, one of the two the letter reaches between: 20px and 16px, 8, 4, 0 or 32. Chromium has these sizes for a letter whose own
// value is `none`.
TEST(InitialLetter, ASizeAdjustmentDoesNotShrinkTheLetter) {
  const struct {
    const char * block;
    double size;
  } cases[] = {{"none", 45}, {"0.4", 35}, {"0.2", 30}, {"0", 25}, {"1.6", 65}};
  for (const auto & k : cases) {
    for (const char * letter : {"none", "inherit", "0.4", "1.6", "0"}) {
      Page p("<div id=a><span id=s>X<b id=b>X</b></span><span id=t>XXXXXX</span></div>",
          std::string(kBase) + "#a{width:400px;font-size-adjust:" + k.block + "} #s{initial-letter:2;font-size-adjust:" + letter +
              "} #b{font-size-adjust:0.8}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << k.block << ", " << letter;
      EXPECT_EQ(l.at(p.el("#s")).w, px(2 * k.size)) << k.block << ", " << letter;
      EXPECT_EQ(l.at(p.el("#b")).w, px(k.size)) << k.block << ", " << letter;
      EXPECT_EQ(l.at(p.el("#t")).x, px(2 * k.size)) << k.block << ", " << letter;
    }
  }
  Page p("<div id=a><span id=s><ruby>X<rt id=r>pp</rt></ruby></span><span id=t>XXXXXX</span></div>",
      std::string(kBase) + "#a{width:400px} #s{initial-letter:2} #r{font-size-adjust:0.4}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).w, px(90));
  EXPECT_EQ(l.at(p.el("#r")).w, px(90));
  // The annotation stands where it does without the property: neither its text nor its own strut is adjusted.
  Page q("<div id=a><span id=s><ruby>X<rt id=r>pp</rt></ruby></span><span id=t>XXXXXX</span></div>",
      std::string(kBase) + "#a{width:400px} #s{initial-letter:2}");
  Context cy(q);
  Laid m;
  ASSERT_NO_FATAL_FAILURE(lay(m, cy));
  EXPECT_EQ(l.at(p.el("#r")), m.at(q.el("#r")));
  EXPECT_EQ(l.at(p.el("#s")), m.at(q.el("#s")));
  EXPECT_EQ(l.at(p.el("#a")), m.at(q.el("#a")));
  // And merged annotations are one text in it, though one of them states the property: the letter's text is of one size.
  {
    const char * html = "<div id=a><span id=s><ruby><rb>X</rb><rb>X</rb><rt id=c>p</rt><rt id=r>ppp</rt></ruby></span></div>";
    const std::string sheet = std::string(kBase) + "#a{width:600px} #s{initial-letter:2} ruby{ruby-merge:merge;ruby-align:start}";
    Page u(html, sheet + "#r{font-size-adjust:0.4}"), v(html, sheet);
    Context cu(u), cv(v);
    Laid n, o;
    ASSERT_NO_FATAL_FAILURE(lay(n, cu));
    ASSERT_NO_FATAL_FAILURE(lay(o, cv));
    for (const char * id : {"#a", "#s", "#c", "#r"}) EXPECT_EQ(n.at(u.el(id)), o.at(v.el(id))) << id;
    EXPECT_EQ(o.at(v.el("#r")).x, o.at(v.el("#c")).x + px(45)) << "they are merged";
  }
  // Nor are the metrics that place the letter, and what is in it.
  for (const char * align : {"", "initial-letter-align:border-box;"}) {
    SCOPED_TRACE(align);
    const char * html = "<div id=a><span id=s>X<b id=b>X</b><i id=i></i></span><span id=t>XXXXXX</span></div>";
    const std::string sheet = std::string(kBase) + "#a{width:400px} #s{initial-letter:2;border:1px solid;" + align +
        "} #b{vertical-align:50%;border:1px solid} #i{display:inline-block;width:3px;height:3px;vertical-align:50%}";
    Page u(html, sheet + "#s,#b,#i{font-size-adjust:0.4}"), v(html, sheet);
    Context cu(u), cv(v);
    Laid n, o;
    ASSERT_NO_FATAL_FAILURE(lay(n, cu));
    ASSERT_NO_FATAL_FAILURE(lay(o, cv));
    for (const char * id : {"#a", "#s", "#b", "#i", "#t"}) EXPECT_EQ(n.at(u.el(id)), o.at(v.el(id))) << id;
  }
}

// A line is made of the metrics of the font as it is used (CSS Fonts 5, `font-size-adjust`: "The used value of font-size"), wherever they
// are read: Ahem's x-height is 0.8, so with 0.4 everything at 20px that has no `em` in it stands as it does at 10px.
TEST(InlineSizeAdjust, EveryLineMetricIsOfTheUsedSize) {
  const struct {
    const char * name;
    const char * html;
    const char * sheet;
  } cases[] = {
      {"a percentage of the line height", "<div id=a>X<span id=b>X</span></div>", "#b{vertical-align:50%}"},
      {"in a box of its own size", "<div id=a>X<span id=b>X</span></div>", "#b{border:1px solid;padding:2px}"},
      {"on an atomic inline", "<div id=a>X<span id=b></span></div>", "#b{display:inline-block;width:5px;height:5px;vertical-align:50%}"},
      {"a leader", "<div id=a>X<span id=b></span>X</div>", "#a{width:100px} #b::before{content:leader('.')}"},
      {"a leader with a line height", "<div id=a>X<span id=b></span>X</div>",
          "#a{width:100px} #b{line-height:40px} #b::before{content:leader('.')}"},
      {"an outside marker", "<div id=a><p id=b>X</p></div>", "#b{display:list-item;list-style:decimal outside;margin:0 0 0 50px}"},
      {"an outside marker with a line height", "<div id=a><p id=b>X</p></div>",
          "#b{display:list-item;list-style:decimal outside;margin:0 0 0 50px} #b::marker{line-height:50px}"},
      {"a ruby annotation", "<div id=a>X<ruby id=b>XX<rt id=c>pp</rt></ruby></div>", "rt{font-size:inherit}"},
      {"a ruby annotation in a column", "<div id=a>X<ruby id=b>XX<rt id=c>pp</rt></ruby></div>",
          "rt{font-size:inherit} #a{writing-mode:vertical-rl;height:100px}"},
      {"a raised box in an annotation", "<div id=a>X<ruby>XX<rt id=b>p<span id=c>p</span></rt></ruby></div>",
          "rt{font-size:inherit} #c{vertical-align:50%}"},
      {"an initial letter's block", "<div id=a><span id=b>X</span>XXXX XXXX XXXX</div>", "#a{width:80px} #b{initial-letter:2}"},
      {"an initial letter's first line", "<div id=a><span id=b>X</span>XXXX XXXX XXXX</div>",
          "#a{width:80px} #a::first-line{line-height:30px} #b{initial-letter:2}"},
      {"a column of an initial letter", "<div id=a><span id=b>X</span>XXXX XXXX XXXX</div>",
          "#a{height:80px;writing-mode:vertical-lr} #b{initial-letter:2}"},
      {"a trimmed block", "<div id=a>X<span id=b>X</span></div>", "#a{text-box:trim-both cap alphabetic}"},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(k.name);
    const std::string base = std::string(kBase) + "div{line-height:normal}" + k.sheet;
    Page p(k.html, base + "#a{font-size:20px;font-size-adjust:0.4}"), q(k.html, base + "#a{font-size:10px}");
    Context cx(p), cy(q);
    Laid l, m;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    ASSERT_NO_FATAL_FAILURE(lay(m, cy));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    for (const char * id : {"#a", "#b", "#c"}) {
      if (std::string(k.html).find(std::string("id=") + (id + 1)) != std::string::npos) {
        EXPECT_EQ(l.at(p.el(id)), m.at(q.el(id))) << id;
      }
    }
  }
}

// Two texts of one face and size, one of them adjusted: each has its own metrics, whichever is first, for its lines and for a percentage
// of them.
TEST(InlineSizeAdjust, OneFaceBothAdjustedAndNot) {
  for (const char * sheet : {"#a{font-size-adjust:0.4}", "#c{font-size-adjust:0.4}"}) {
    SCOPED_TRACE(sheet);
    Page p("<div id=a>X<span id=b>X</span></div><div id=c>X<span id=d>X</span></div>",
        std::string(kBase) + "div{line-height:normal} span{vertical-align:50%}" + sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    const bool first = sheet[1] == 'a';
    EXPECT_EQ(l.at(p.el("#a")).h, px(first ? 15 : 30));
    EXPECT_EQ(l.at(p.el("#c")).h, px(first ? 30 : 15));
  }
}

// What is in an initial letter is set at the letter's size and measured at it: with the property all stands as it does without.
TEST(InlineSizeAdjust, NothingInALetterIsMeasuredByIt) {
  const struct {
    const char * name;
    const char * html;
    const char * sheet;
  } cases[] = {
      {"a raised box", "X<b id=b>X</b>", "#b{vertical-align:50%}"},
      {"a leader", "X<b id=b></b>", "#s{width:120px} #b::before{content:leader('.')}"},
      {"a ruby annotation", "<ruby>X<rt id=r>p<b id=b>p</b></rt></ruby>", ""},
      {"a raised box in an annotation", "<ruby>X<rt id=r>p<b id=b>p</b></rt></ruby>", "#b{vertical-align:50%}"},
      {"a raised annotation", "<ruby>X<rt id=r>p<b id=b>p</b></rt></ruby>", "#r{vertical-align:50%}"},
      {"an annotation with no text", "<ruby>X<rt id=r><b id=b></b></rt></ruby>", "#b{padding:3px}"},
      {"an annotation of two lines", "<ruby>X<rt id=r>p<br><b id=b>p</b></rt></ruby>", ""},
  };
  for (const auto & k : cases) {
    for (const char * position : {"over", "under"}) {
      const std::string html = std::string("<div id=a><span id=s>") + k.html + "</span><span id=t>XX</span></div>";
      const std::string sheet = std::string(kBase) + "*{line-height:normal} #a{width:400px} #s{initial-letter:2} ruby{ruby-position:" + position +
          "}" + k.sheet;
      Page q(html, sheet);
      Context cy(q);
      Laid m;
      ASSERT_NO_FATAL_FAILURE(lay(m, cy));
      for (const char * adjust : {"0.4", "1.6"}) {
        SCOPED_TRACE(std::string(k.name) + ", " + position + ", " + adjust);
        Page p(html, sheet + "#r,#b{font-size-adjust:" + adjust + "}");
        Context cx(p);
        Laid l;
        ASSERT_NO_FATAL_FAILURE(lay(l, cx));
        EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
        for (const char * id : {"#a", "#s", "#b", "#r", "#t"}) {
          if (html.find(std::string("id=") + (id + 1)) != std::string::npos) {
            EXPECT_EQ(l.at(p.el(id)), m.at(q.el(id))) << id;
          }
        }
      }
    }
  }
}

// Text of no size beside a letter: the letter stands between the first and last of its lines' baselines, one of a single line has no
// size, and neither is a failure. (`font-size: 0` on a block is common, against the spaces between inline blocks.)
TEST(InitialLetter, BesideTextOfNoSize) {
  const struct {
    const char * sheet;
    double size;
  } cases[] = {
      {"#a{font-size:0;line-height:20px} #s{initial-letter:1}", 0},
      {"#a{font-size:0;line-height:20px} #s{initial-letter:2}", 25},
      {"#a{font-size:0;line-height:20px} #s{initial-letter:3}", 50},
      {"#a{font-size-adjust:0} #s{initial-letter:1;font-size-adjust:none}", 0},
      {"#a{font-size-adjust:0} #s{initial-letter:3}", 50},
      {"#a{font-size:0;line-height:20px} #s{initial-letter:1;initial-letter-align:border-box alphabetic}", 0},
      {"#a{font-size:0;line-height:20px} #s{initial-letter:1;padding:3px}", 6},
  };
  for (const auto & k : cases) {
    Page p("<div id=a><span id=s>X</span><span id=t>XXXXXX</span></div>", std::string(kBase) + "#a{width:200px}" + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << k.sheet;
    EXPECT_EQ(l.at(p.el("#s")).w, px(k.size)) << k.sheet;
    EXPECT_EQ(l.at(p.el("#t")).x, px(k.size)) << k.sheet;
    EXPECT_EQ(l.at(p.el("#t")).w, 0) << k.sheet;
  }
  Page p("<div id=a><span id=s>X</span></div>",
      std::string(kBase) + "#a{font-size:0;line-height:20px;writing-mode:vertical-rl} #s{initial-letter:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).w, 0);
  EXPECT_EQ(l.at(p.el("#s")).h, 0);
  // A length beside the size that is none is in range.
  Page q("<div id=a><span id=s>XX</span></div>",
      std::string(kBase) + "#a{font-size:0;line-height:20px} #s{initial-letter:1;letter-spacing:20px}");
  Context cy(q);
  Laid m;
  ASSERT_NO_FATAL_FAILURE(lay(m, cy));
  EXPECT_EQ(m.at(q.el("#s")).h, 0);
}

// Every edge of text of no size is its baseline, so one line trimmed on both sides leaves nothing (CSS Inline 3, `text-box-trim`).
TEST(TextBoxTrim, TextOfNoSizeIsTrimmedToItsBaseline) {
  for (const char * sheet : {"font-size:0", "font-size-adjust:0"}) {
    Page p("<div id=a>X</div><div id=b>X<br>X</div>",
        std::string(kBase) + "div{line-height:20px;text-box:trim-both cap alphabetic;" + sheet + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << sheet;
    EXPECT_EQ(l.at(p.el("#a")).h, 0) << sheet;
    EXPECT_EQ(l.at(p.el("#b")).h, px(20)) << sheet;
  }
}

// The grid's `1ic` is at the used size of the containing block's font: 5px under a fourth of the size, where the letter's cap
// height is a line and the 4px of the first line's, 24px, so its size 30px. A grid of the font size would leave 40px.
TEST(InitialLetter, TheCharacterGridIsAtTheUsedSize) {
  Page p("<div id=a><span id=s>X</span><span id=t>XXXXXX</span></div>",
      std::string(kBase) + "#a{width:200px;font-size-adjust:0.2} #s{initial-letter:2;initial-letter-wrap:grid}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).w, px(30));
  EXPECT_EQ(l.at(p.el("#t")).x, px(30));
  EXPECT_EQ(l.at(p.el("#t")).w, px(30));
}

// A size need not be a whole number of lines; `drop` sinks its floor; and a letter sunk further than it is tall is put
// by its over point on the first line's (CSS Inline 3, Block-axis Positioning), atomic or not, and has the room of its sink (Sizing
// the Initial Letter Box). Each letter is beside
// the lines its margin box reaches.
TEST(InitialLetter, AFractionOfALineAndADeepSink) {
  const struct {
    const char * sheet;
    Rect letter, first, third;
  } cases[] = {
      // Its under point on line 2, it stands half a line above the first: the lines move down 10px. Its outline is
      // 46px above its baseline and 11.5px below.
      {"#s{initial-letter:2.5 2}", R(0, 0, 57.5, 57.5), R(57.5, 10, 120, 20), R(57.5, 50, 120, 20)},
      {"#s{initial-letter:2.5}", R(0, 0, 57.5, 57.5), R(57.5, 10, 120, 20), R(57.5, 50, 120, 20)},
      {"#s{initial-letter:2 3}", R(0, 0, 45, 56), R(45, 0, 120, 20), R(45, 40, 120, 20)},
      {"#s{initial-letter:1 3}", R(0, 0, 20, 56), R(20, 0, 120, 20), R(20, 40, 120, 20)},
      {"#s{initial-letter:2 3;display:inline-block}", R(0, 0, 20, 36), R(20, 0, 120, 20), R(0, 40, 120, 20)},
      {"#s{initial-letter:2.5 2;display:inline-block}", R(0, 0, 20, 46), R(20, 10, 120, 20), R(0, 50, 120, 20)},
      // Its content box's over edge is the alignment point: 3px of padding above it move the lines down.
      {"#s{initial-letter:2 3;display:inline-block;padding-top:3px;padding-bottom:5px}", R(0, 0, 20, 36),
          R(20, 3, 120, 20), R(0, 43, 120, 20)},
      {"#s{initial-letter:2 3;initial-letter-align:border-box alphabetic;border-top:2px solid}", R(0, 0, 34, 36),
          R(34, 0, 120, 20), R(0, 40, 120, 20)},
  };
  for (const auto & k : cases) {
    Page p("<div id=a><span id=s>X</span><span id=t>XXXXXX</span> <span id=u>XXXXXX</span> <span id=v>XXXXXX</span></div>",
        std::string(kBase) + "#a{width:200px}" + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")), k.letter) << k.sheet;
    EXPECT_EQ(l.at(p.el("#t")), k.first) << k.sheet;
    EXPECT_EQ(l.at(p.el("#v")), k.third) << k.sheet;
  }
}

// CSS Inline 3, Applicability: `initial-letter` applies to "any inline-level box ... that is the first child of its
// parent", one with no text among them. Its content box fits "the specified sink" and "the glyph outlines of all the
// glyphs it contains" (Sizing the Initial Letter Box), of which it has none: it is as tall as from the
// first line's cap height to the second line's baseline (36px) and as wide as its edges, so an empty one
// excludes nothing and the first line's text starts at its start. With a 2px border it is 4px wide and 40px tall, its
// border 2px above the first line, which it moves down by that (InitialLetter.ARaisedCapMovesTheLinesDown).
TEST(InitialLetter, ALetterWithNoText) {
  for (const char * inner : {"", "<b></b>"}) {
    Page p(std::string("<div id=a><span id=s>") + inner + "</span>XX <span id=t>XX</span> XX XX XX XX XX XX</div>",
        std::string(kBase) + "#a{width:200px} #s{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 0, 36)) << inner;
    EXPECT_EQ(l.at(p.el("#t")), R(60, 0, 40, 20)) << inner;
    EXPECT_EQ(l.at(p.el("#a")).h, px(60)) << inner;
  }
  Page p("<div id=a><span id=s></span>XX <span id=t>XX</span> XX XX XX XX</div>",
      std::string(kBase) + "#a{width:200px} #s{initial-letter:2;border:2px solid}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 4, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(64, 2, 40, 20));
}

TEST(InitialLetter, Refusals) {
  refusals({
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2.5}",
          nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2 3}", nullptr},
      // No most number of lines (CSS Inline 3, 7.2): InitialLetter.ASizeAndASinkHaveNoMostNumberOfLines.
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:1001}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2 1001}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2;initial-letter-align:border-box leading}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2;initial-letter-align:border-box ideographic}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2;initial-letter-wrap:grid}", nullptr},
      {"<div id=a>XX</div>", "#a::first-letter{initial-letter:2;initial-letter-wrap:10%}", nullptr},
      // An inline box first-most in its block is one (InitialLetter.AFirstMostInlineBox); elsewhere it is normal.
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2}", nullptr},
      {"<div id=a>X<span id=s>XX</span></div>", "#s{initial-letter:2}", nullptr},
      {"<div id=a>X<span id=s>X<b>X</b></span></div>", "#s{initial-letter:2}", nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2.5}",
          nullptr},
      // CSS Inline 3's example: the outer is the letter, the inner's is normal (InitialLetter.ItsContentHoldsBoxes).
      {"<div id=a><em id=s><b>X</b>X</em></div>", "#s{initial-letter:2} b{initial-letter:3}", nullptr},
      {"<div id=a><span id=s>X<b>X</b></span></div>", "#s{initial-letter:2}", nullptr},
      {"<div id=a><div id=b>XX</div></div>", "#a::first-letter{initial-letter:2} #b::first-letter{color:red}", nullptr},
      {"<div id=a><div id=b>XX</div></div>", "#a::first-letter{color:red} #b::first-letter{initial-letter:2}", nullptr},
      // A box of another computed font-size in it (InitialLetter.ItsContentHoldsBoxes), and what it is not laid out from.
      {"<div id=a><span id=s>X<b>X</b></span></div>", "#s{initial-letter:2} b{font-size:30px}", nullptr},
      {"<div id=a><div id=b>XX</div></div>", "#a::first-letter{initial-letter:2} #b::first-letter{font-size:30px}", nullptr},
      // An atomic inline, a forced line break and ruby in it (InitialLetter.AtomicInlinesAndRubyInIt).
      {"<div id=a><span id=s>X<br>X</span></div>", "#s{initial-letter:2}", nullptr},
      {"<div id=a><span id=s>X<i style=display:inline-block>X</i></span></div>", "#s{initial-letter:2}", nullptr},
      {"<div id=a><span id=s>X<ruby>X<rt>X</rt></ruby></span></div>", "#s{initial-letter:2} rt{font-size:10px;line-height:1}", nullptr},
      {"<div id=a><span id=s><b></b></span>X</div>", "#s{initial-letter:2}", nullptr}, // (InitialLetter.ALetterWithNoText)
      // An atomic initial letter (InitialLetter.AnAtomicInitialLetter), and what it is not laid out with.
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2;display:inline-block}", nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2.5;display:inline-block}",
          nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2;display:inline-block;initial-letter-align:leading}", nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2;display:inline-block;initial-letter-align:ideographic}", nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2;display:inline-block;initial-letter-align:hanging}", nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2;display:inline-block;initial-letter-wrap:all}", nullptr},
      {"<div id=a><span id=s>XX</span>XX</div>", "#s{initial-letter:2;display:inline-block;initial-letter-wrap:first}", nullptr},
      {"<div id=a><span id=s>XX</span> XX</div>", "#s{initial-letter:2;display:inline-block;initial-letter-wrap:first}", nullptr},
      {"<div id=a><span id=s>XX</span></div>", "#s{initial-letter:2;display:inline-block;writing-mode:vertical-rl}", nullptr},
      // Wider than its line: CSS Inline 3 wraps it by the usual rules. One with no opportunity in it (a 45px X, an atomic
      // letter's 60px margin box, in 40px) is one line (InitialLetter.WiderThanItsLine); one with an opportunity wraps
      // (InitialLetter.MultiLine).
      {"<div id=a>XX</div>", "#a{width:45px} #a::first-letter{initial-letter:2}", nullptr},
      {"<div id=a>XX</div>", "#a{width:40px} #a::first-letter{initial-letter:2}", nullptr},
      {"<div id=a><span id=s>X</span> X</div>", "#a{width:40px} #s{initial-letter:2;display:inline-block;margin-left:40px}", nullptr},
      {"<div id=a><span id=s>X X</span> X</div>", "#a{width:60px} #s{initial-letter:2}", nullptr},
      {"<div id=a><span id=s>XX</span> X</div>", "#a{width:60px} #s{initial-letter:2}", nullptr},
      {"<div id=a><span id=s>X X</span> X</div>", "#a{width:140px} #s{initial-letter:2;margin-right:10px}", nullptr},
      {"<div id=a><span id=s>X X</span> X</div>", "#a{width:145px} #s{initial-letter:2;margin-right:10px}", nullptr},
      // Sized against the ::first-line's root inline box (InitialLetter.UnderAFirstLine).
      {"<div id=a>XX</div>", "#a::first-line{font-size:30px} #a::first-letter{initial-letter:2}", nullptr},
      {"<div id=a>XX</div>", "#a::first-line{line-height:30px} #a::first-letter{initial-letter:2}", nullptr},
  });
}

// "If an initial letter is too long to fit on one line, it wraps (according to the usual text-wrapping rules)" (CSS
// Inline 3, Multi-line Initial Letters): with no opportunity in it, it is one line past the block's end, and the text
// after it, which it leaves no room beside, goes below its margin box (45px, and the atomic one's 36px), as a line
// beside a float with no room does. An atomic letter is one unit.
TEST(InitialLetter, WiderThanItsLine) {
  Page p("<div id=a><span id=l>XX</span> <span id=s>XX</span></div><div id=b><span id=m>X</span> <span id=t>XX</span></div>",
      std::string(kBase) + "div{width:60px} #l{initial-letter:2} #m{initial-letter:2;display:inline-block;margin-left:50px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#l")), R(0, 0, 90, 45));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 45, 40, 20));
  const int32_t b = l.at(p.el("#b")).y;
  EXPECT_EQ(l.at(p.el("#m")), R(50, b / 64.0, 20, 36));
  EXPECT_EQ(l.at(p.el("#t")), R(0, b / 64.0 + 36, 40, 20));
}


// A probe of one initial letter's layout: its fragments' border boxes (one per line), those of #t and #u, the line
// boxes'.
struct Multi {
  std::vector<Rect> s, t, u, lines;
  Rect a;
  std::vector<std::string> refused;
};

Multi multi(const char * html, const std::string & css) {
  Page p(html, std::string(kBase) + css);
  Context cx(p, false);
  Laid l;
  Multi m;
  lay(l, cx);
  m.s = l.rects[p.el("#s")];
  m.t = l.rects[p.el("#t")];
  if (p.el("#u")) {
    m.u = l.rects[p.el("#u")];
  }
  m.lines = l.lines[p.el("#a")];
  m.a = l.at(p.el("#a"));
  m.refused = cx.refused.features;
  return m;
}

// The room the first line's ruby takes before the line's content is over the letter aligned to that line too (CSS Inline 3, Block-axis
// Positioning): with it, everything stands as without it and that much further down, less what a raised letter's own room holds of
// it. An atomic inline's height is no such room: beside one the ruby moves the letter by what it stands out above it alone.
TEST(InitialLetter, TheFirstLinesRubyMovesItWithTheLine) {
  const struct {
    const char * name, * css, * before;
    double down[3];   // in a row, in vertical-rl or sideways-lr, and in vertical-lr, whose ruby is after the line
    double after = 40; // how much longer the block is in vertical-lr
  } cases[] = {
      {"dropped", "#s{initial-letter:3}", "", {40, 40, 0}},
      {"raised by less than the ruby", "#s{initial-letter:2 1}", "", {20, 20, 0}},
      {"raised by as much", "#s{initial-letter:3 1}", "", {0, 0, 0}},
      {"raised by more", "#s{initial-letter:4 1}", "", {0, 0, 0}},
      {"sunk deep", "#s{initial-letter:2 3}", "", {40, 40, 0}},
      {"beside a taller atomic inline", "#s{initial-letter:3} #m{display:inline-block;width:10px;height:50px}", "<i id=m></i>", {6, -1, -1}},
      {"its outline", "#s{initial-letter:3;initial-letter-wrap:all}", "", {40, 40, 0}},
      {"its shape", "#s{initial-letter:3;initial-letter-wrap:all;shape-outside:polygon(0 0,100% 0,0 100%)}", "", {40, 40, 0}},
      {"an atomic letter", "#s{initial-letter:3;display:inline-block}", "", {40, 40, 0}},
      {"a letter of two lines", "div{inline-size:200px} #s{initial-letter:2}", "", {40, 40, 0}},
      {"beside a float", "#s{initial-letter:3} #f{float:left;inline-size:30px;block-size:30px}", "<b id=f></b>", {40, 40, 0}},
      // Clamped to two lines, the block ends with the letter, which ruby after its line does not move.
      {"clamped", "#s{initial-letter:3} div{line-clamp:2}", "", {40, 40, 0}, 20},
      // The line with the ruby is not shown.
      {"clamped at a letter's own line", "div{inline-size:200px;line-clamp:1} #s{initial-letter:2 1}", "", {0, 0, 0}, 0},
      {"in a ::first-line", "#s{initial-letter:3} div::first-line{color:red}", "", {40, 40, 0}},
  };
  const char * modes[] = {"", "div{writing-mode:vertical-rl}", "div{writing-mode:sideways-lr}", "div{writing-mode:vertical-lr;text-orientation:upright}"};
  for (const auto & c : cases) {
    for (int m = 0; m < 4; m++) {
      const double down = c.down[m == 0 ? 0 : m < 3 ? 1 : 2];
      if (down < 0) {
        continue;
      }
      SCOPED_TRACE(std::string(c.name) + " " + modes[m]);
      std::vector<Rect> got[2];
      size_t shown = SIZE_MAX;
      double sizes[2] = {0, 0};
      for (int with = 0; with < 2; with++) {
        const bool two = std::string(c.css).find("inline-size:200px") != std::string::npos;
        const std::string html = std::string("<div id=a>") + "<span id=s>" + (two ? "X X X X" : "X") +
            "</span>" + c.before + "<ruby><span id=t>XX</span>" + (with ? "<rt>X</rt>" : "") + "</ruby><br><span id=u>XX</span><br><span id=v>XX</span><br>" +
            "<span id=w>XX</span><br><span id=x>XX</span></div>";
        Page p(html, std::string(kBase) + "div{inline-size:300px} rt{font-size:40px;line-height:1} " + modes[m] + c.css);
        Context cx(p, false);
        Laid l;
        lay(l, cx);
        EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
        const Rect a = l.at(p.el("#a"));
        if (c.after == 0) {
          shown = l.rects[p.el("#s")].size();
        }
        sizes[with] = (m == 0 ? a.h : a.w) / 64.0;
        for (const char * id : {"#s", "#t", "#u", "#v", "#w", "#x"}) {
          for (Rect r : l.rects[p.el(id)]) {
            // From the block-start edge.
            if (m == 1) {
              r.x = a.x + a.w - (r.x + r.w);
            }
            else {
              r.x -= a.x;
            }
            got[with].push_back(r);
          }
        }
      }
      EXPECT_EQ(sizes[1] - sizes[0], m < 3 ? down : c.after);
      ASSERT_EQ(got[0].size(), got[1].size());
      for (size_t i = 0; m < 3 && i < got[0].size() && i < shown; i++) {
        Rect want = got[0][i];
        (m == 0 ? want.y : want.x) += (int32_t)(down * 64);
        EXPECT_EQ(got[1][i], want) << i;
      }
      if (m == 3) {
        EXPECT_EQ(got[1][0], got[0][0]);
        EXPECT_EQ(got[1][1], got[0][1]);
      }
    }
  }
}

// CSS Inline 3, Multi-line Initial Letters: "If an initial letter is too long to fit on one line, it wraps (according to
// the usual text-wrapping rules), each line filled and formatted exactly as if it were the first line and the initial
// letter too long to fit any subsequent normal text. Any normal text after the initial letter starts on its last line,
// affected exactly as if that line were the first line." "X X" (135px) wraps in 60px: "X" on a line box of its own,
// whose next is below the letter's 45px margin box, and "X" on the first line of the normal text, whose X has no room
// beside it (15px) and goes below it, as a line beside a float does (CSS 2 §9.5). Each line of the letter is a fragment
// of its box, its content's width, and the block holds three line boxes.
TEST(InitialLetter, MultiLine) {
  Multi m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:60px} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 45, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(0, 90, 20, 20)}));
  EXPECT_EQ(m.lines, (std::vector<Rect>{R(0, 0, 60, 20), R(0, 45, 60, 20), R(0, 90, 60, 20)}));
  EXPECT_EQ(m.a, R(0, 0, 60, 110));
  // With room beside its last line, the text is there.
  m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:100px} #s{initial-letter:2}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 45, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(45, 45, 20, 20)}));
  EXPECT_EQ(m.a, R(0, 0, 100, 65)); // its line boxes; the letter goes on beside what is after the block
  // A raised letter (sink 1, its top 20px above its line box's) moves each of its lines down by as much, and the next
  // is below its margin box: lines at 20, 65 and 110, the letter's fragments 45px apart.
  m = multi("<div id=a><span id=s>X X X</span> <span id=t>X</span></div>", "div{width:60px} #s{initial-letter:2 1}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 45, 45, 45), R(0, 90, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(0, 135, 20, 20)}));
  EXPECT_EQ(m.lines, (std::vector<Rect>{R(0, 20, 60, 20), R(0, 65, 60, 20), R(0, 110, 60, 20), R(0, 135, 60, 20)}));
}

// An inline-block whose first line box holds a multi-line initial letter's first line has that line's baseline set
// (CSS Align 3, 9.1): generated from its root inline box, 20px Ahem, whose central baseline is 6px above its alphabetic
// one, 16px down. Aligned by its first set on central baselines, it reaches 10px above the root's (the root's text 10px
// each way): the line's top is the inline-block's and the text's.
TEST(InitialLetter, ItsFirstLineIsTheBlocksFirstBaselineSet) {
  Page p("<div id=d><span id=x>X</span><span id=b><span id=s>X X</span> X</span></div>",
      std::string(kBase) + "#d{dominant-baseline:central} #b{display:inline-block;width:60px;baseline-source:first}"
                           " #s{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#b")).h, px(110));
  EXPECT_EQ(l.at(p.el("#b")).y - l.at(p.el("#d")).y, 0);
  EXPECT_EQ(l.at(p.el("#x")).y - l.at(p.el("#d")).y, 0);
  EXPECT_EQ(l.at(p.el("#d")).h, px(110));
}

// A forced line break in a letter breaks it into lines whatever its room; the text goes on beside its last.
TEST(InitialLetter, AForcedBreakInIt) {
  Multi m = multi("<p id=a><span id=s>X<br>X</span> <span id=t>XX</span></p>", "p{margin:0} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 45, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(45, 45, 40, 20)}));
  EXPECT_EQ(m.lines.size(), 2u);
  // A break at its end leaves its last line empty, and the normal text starts there: the letter's box on it is its
  // edges, none here, and the space after it is collapsed away.
  m = multi("<p id=a><span id=s>X<br></span> <span id=t>XX</span></p>", "p{margin:0} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 45, 0, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(0, 45, 40, 20)}));
}

// Its content box fits "the glyph outlines of all the glyphs it contains ... as well as the margin boxes of any atomic
// inlines it contains" (Sizing the Initial Letter Box): a 70px inline-block on its baseline (36px down its 45px content
// area) makes it 79px tall, 34px above where its glyphs put its top, so it is raised and the line moves down 34px. A ruby
// annotation in it, set at its used size as all its content is (45px), is in its fragment, over its base, and the box
// holds it.
TEST(InitialLetter, AtomicInlinesAndRubyInIt) {
  Multi m = multi("<div id=a><span id=s>X<i id=t></i></span> X</div>", "#s{initial-letter:2} #t{display:inline-block;width:10px;height:70px}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  // Without padding or a border there its top is its over alignment point, "and any content overflowing above that point is
  // ignored for the purpose of layout"; with some, the box holds the content, raised over the line.
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 55, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(45, -34, 10, 70)}));
  EXPECT_EQ(m.lines, (std::vector<Rect>{R(0, 0, 1280, 20)}));
  m = multi("<div id=a><span id=s>X<i id=t></i></span> X</div>",
      "#s{initial-letter:2;padding-top:1px} #t{display:inline-block;width:10px;height:70px}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 55, 80)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(45, 1, 10, 70)}));
  EXPECT_EQ(m.lines, (std::vector<Rect>{R(0, 35, 1280, 20)}));
  m = multi("<div id=a><span id=s>X<ruby>X<rt id=t>p</rt></ruby></span> X</div>",
      "#s{initial-letter:2;padding-top:1px} rt{font-size:10px;line-height:1}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  ASSERT_EQ(m.s.size(), 1u);
  ASSERT_EQ(m.t.size(), 1u);
  EXPECT_EQ(m.t[0].x, px(45));
  EXPECT_EQ(m.t[0].y, m.s[0].y + px(1));
  EXPECT_EQ(m.t[0].h, px(45));
  EXPECT_EQ(m.s[0].h, px(91));
  // On a line of its own: "X<br><i>" puts the inline-block on its second line, its last.
  m = multi("<div id=a><span id=s>X<br>X<i id=t></i></span> X</div>", "#s{initial-letter:2} #t{display:inline-block;width:10px;height:10px}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 45, 55, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(45, 71, 10, 10)}));
  // Its content where the letter's edges put it on each line: inside its padding and margin on its first line, at
  // the start of its last, which has no start edges, and below its 5px of padding on both.
  m = multi("<div id=a><span id=s>X<i id=t></i><br>X<i id=u></i></span> X</div>",
      "#s{initial-letter:2;padding:5px;margin:0 3px} #t,#u{display:inline-block;width:10px;height:10px}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(3, 0, 60, 55), R(0, 55, 60, 55)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(53, 31, 10, 10)}));
  EXPECT_EQ(m.u, (std::vector<Rect>{R(45, 86, 10, 10)}));
}

// Its glyphs are at the start of its content box on each line, whatever the block's alignment does with the box.
TEST(InitialLetter, ItsContentIsAtItsContentBoxsStart) {
  Multi m = multi("<div id=a><span id=s>X<br><b id=t>X</b></span> X</div>", "div{width:200px;text-align:center} #s{initial-letter:2}");
  ASSERT_EQ(m.s.size(), 2u);
  ASSERT_EQ(m.t.size(), 1u);
  EXPECT_EQ(m.t[0].x, m.s[1].x);
}

// Its edges are an inline box's broken across lines (CSS Break 3, 5.4): its start padding and margin on its first line
// and its end ones on its last, or under `box-decoration-break: clone` on each.
TEST(InitialLetter, ItsEdgesOnItsLines) {
  Multi m = multi("<div id=a><span id=s>XX XX</span> <span id=t>X</span></div>", "div{width:120px} #s{initial-letter:2;padding:0 5px;margin:0 3px}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(3, 0, 95, 45), R(0, 45, 95, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(98, 45, 20, 20)}));
  m = multi("<div id=a><span id=s>XX XX</span> <span id=t>X</span></div>",
      "div{width:120px} #s{initial-letter:2;padding:0 5px;margin:0 3px;box-decoration-break:clone}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(3, 0, 100, 45), R(3, 45, 100, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(0, 90, 20, 20)}));
  // On a line between its first and last: none of its edges sliced, all of them cloned.
  m = multi("<div id=a><span id=s>XX XX XX</span> <span id=t>X</span></div>", "div{width:120px} #s{initial-letter:2;padding:0 5px;margin:0 3px}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(3, 0, 95, 45), R(0, 45, 90, 45), R(0, 90, 95, 45)}));
  m = multi("<div id=a><span id=s>XX XX XX</span> <span id=t>X</span></div>",
      "div{width:120px} #s{initial-letter:2;padding:0 5px;margin:0 3px;box-decoration-break:clone}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(3, 0, 100, 45), R(3, 45, 100, 45), R(3, 90, 100, 45)}));
}

// Each line of it is aligned and indented as the first line is (Inline Flow Layout: an initial letter takes part in its
// line's alignment); its last with the text after it.
TEST(InitialLetter, ItsLinesAreAlignedAsTheFirst) {
  Multi m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:100px;text-align:center} #s{initial-letter:2}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(27.5, 0, 45, 45), R(17.5, 45, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(62.5, 45, 20, 20)}));
  m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:100px;text-indent:10px} #s{initial-letter:2}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(10, 0, 45, 45), R(10, 45, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(55, 45, 20, 20)}));
  // "X X" wraps in 100px less the 10px indent, broken as the first line is: at 150px it fits on one line.
  m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:140px;text-indent:10px} #s{initial-letter:2}");
  EXPECT_EQ(m.s.size(), 2u);
  m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:150px;text-indent:10px} #s{initial-letter:2}");
  EXPECT_EQ(m.s.size(), 1u);
}

// A definite inline size is its box whatever its text, which no wrapping makes fit: it is broken only where its content
// forces it, each line its box at that size.
TEST(InitialLetter, ADefiniteWidthBreaksOnlyWhereForced) {
  Multi m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>", "div{width:60px} #s{initial-letter:2;width:50px}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 50, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(0, 45, 20, 20)}));
  m = multi("<div id=a><span id=s>X<br>X</span> <span id=t>X</span></div>", "div{width:100px} #s{initial-letter:2;width:50px}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 50, 45), R(0, 45, 50, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(50, 45, 20, 20)}));
  // Aligned as one box: centered in 100px its first line is at 25px, and its last, with the text, at 5px.
  m = multi("<div id=a><span id=s>X<br>X</span> <span id=t>X</span></div>", "div{width:100px;text-align:center} #s{initial-letter:2;width:50px}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(25, 0, 50, 45), R(15, 45, 50, 45)}));
}

// Its first line box is the block's first: text-box-trim trims it (its 10px of half-leading over the cap height), and
// it gives the block's first baseline, which #t is aligned with (the last letter line's is 45px lower).
TEST(InitialLetter, ItsFirstLineIsTheBlocks) {
  Multi m = multi("<div id=a><span id=s>X X</span> <span id=t>X</span></div>",
      "div{width:100px;line-height:40px;text-box:trim-start cap alphabetic} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.lines[0].y, px(-10));
  // Its own line box, not the first line of the normal text, whose 60px span sets its root inline box lower.
  m = multi("<div id=a><span id=s>X X</span> <span id=t style='font-size:60px;line-height:60px'>X</span></div>",
      "div{width:200px;line-height:40px;text-box:trim-start cap alphabetic} #s{initial-letter:2}");
  EXPECT_EQ(m.lines[0].y, px(-10));
  m = multi("<div id=a><div id=b><span id=s>X X</span> X</div><span id=t>X</span></div>",
      "#b{display:inline-block;baseline-source:first;width:60px} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.t, (std::vector<Rect>{R(60, 0, 20, 20)}));
}

// The intrinsic sizes: at min-content it breaks at every opportunity, and its lines count as any line does; at
// max-content it is one line.
TEST(InitialLetter, AMultiLineLettersIntrinsicSizes) {
  Multi m = multi("<div id=w><div id=a><span id=s>XX X</span> <span id=t>X</span></div></div>", "#w{width:0} #a{width:min-content} #s{initial-letter:2}");
  EXPECT_EQ(m.a.w, px(90));
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 90, 45), R(0, 45, 45, 45)}));
  m = multi("<div id=w><div id=a><span id=s>X X</span> <span id=t>X</span></div></div>", "#a{width:max-content} #s{initial-letter:2}");
  EXPECT_EQ(m.a.w, px(155));
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 135, 45)}));
}

// What is before the letter is on its first line: an outside marker, and the start of an inline box the letter is in,
// whose start edge each line from the letter on has, each being formatted as if it were the first.
TEST(InitialLetter, WhatIsBeforeItIsOnItsFirstLine) {
  Multi m = multi("<ul><li id=a><span id=s>X X</span> <span id=t>X</span></li></ul>", "ul{margin:0;padding:0 0 0 40px;width:60px} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s, (std::vector<Rect>{R(40, 0, 45, 45), R(40, 45, 45, 45)}));
  ASSERT_EQ(m.lines.size(), 4u); // three line boxes, and the marker's
  EXPECT_EQ(m.lines[3], R(22, 0, 18, 20)) << "a disc marker is as wide as its shape and gap";
  // The marker's line box contribution is to the first line box only: a 40px marker makes it 40px tall.
  m = multi("<ul><li id=a><span id=s>X X</span> <span id=t>X</span></li></ul>",
      "ul{margin:0;padding:0 0 0 80px;width:60px} #s{initial-letter:2} li::marker{font-size:40px}");
  ASSERT_GE(m.lines.size(), 3u);
  EXPECT_EQ(m.lines[0].h, px(40));
  EXPECT_EQ(m.lines[1].h, px(20));
  m = multi("<div id=a><b id=t><span id=s>X X</span> X</b></div>", "div{width:60px} #s{initial-letter:2} b{padding:0 4px}");
  EXPECT_EQ(m.s, (std::vector<Rect>{R(4, 0, 45, 45), R(4, 45, 45, 45)}));
  EXPECT_EQ(m.t, (std::vector<Rect>{R(0, 0, 49, 20), R(0, 45, 49, 20), R(0, 90, 24, 20)}));
}

// Its lines before its last are line boxes: a clamp point is between them. One after its first line suppresses the
// rest; the block overflow ellipsis goes on the line before, which holds only the letter's line (test_clamp.cpp,
// Clamp.EllipsisOnALineOfAMultiLineInitialLetter and after).
TEST(InitialLetter, ALineClampAmongItsLines) {
  Multi m = multi("<div id=a><span id=s>X X X</span> <span id=t>X</span></div>",
      "div{width:60px;max-lines:1;continue:collapse} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.a.h, px(45));
  m = multi("<div id=a><span id=s>X X X</span> <span id=t>X</span></div>", "div{width:60px;line-clamp:2} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  // In 60px the 45px letter's second line and the 20px mark do not fit: the whole of it is displaced, and the line
  // holds the mark and the strut (20px) below the letter's first line; the letter's third line is suppressed.
  EXPECT_EQ(m.s, (std::vector<Rect>{R(0, 0, 45, 45), R(0, 90, 45, 45)}));
  EXPECT_EQ(m.a.h, px(65));
  // Past its lines, the ellipsis is on a line of the normal text.
  m = multi("<div id=a><span id=s>X X</span> XX XX</div>", "div{width:100px;line-clamp:2} #s{initial-letter:2}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
}

// ---- text-box-trim (CSS Inline 3, 6) ----

// Trimmed to the cap height over and the alphabetic baseline under: a 40px line box's half-leading is 10px, Ahem's
// cap height 16px of its 16px ascent, so the first line loses 10px over and the last 10px of half-leading and 4px of
// descent under.
TEST(TextBoxTrim, TheFirstAndLastLines) {
  struct T {
    const char * trim;
    double height, s_y;
  } cases[] = {{"trim-both", 56, 0}, {"trim-start", 70, 0}, {"trim-end", 66, 10}, {"none", 80, 10}};
  for (const T & k : cases) {
    Page p("<div id=a><span id=s>XX</span> XX XX <span id=t>XX</span></div><div id=b>X</div>",
        std::string(kBase) + "#a{width:100px;line-height:40px;text-box-trim:" + k.trim + ";text-box-edge:cap alphabetic}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.height)) << k.trim;
    EXPECT_EQ(l.at(p.el("#s")).y, px(k.s_y)) << k.trim;
    EXPECT_EQ(l.at(p.el("#b")).y, px(k.height)) << k.trim;
  }
}

// What the last line's break clears is above no end: the float beside it, whose bottom the untrimmed line reached (20 of
// 20px, and 16 where the line is trimmed), or passed by less than the trim (18), and not where the trimmed line reaches it (16).
TEST(TextBoxTrim, ABreakThatClearsIsMetByTheTrimmedEnd) {
  const struct {
    int floated;
    double trimmed, whole;
  } cases[] = {{20, 20, 20}, {18, 18, 20}, {16, 16, 20}, {12, 16, 20}, {30, 30, 30}};
  for (const auto & k : cases) {
    for (const bool trim : {true, false}) {
      // The white space around the break, and after it at the text's end, is no line of its own.
      for (const char * text : {"XX<br id=c>", "\n XX\n <br id=c>\n"}) {
        SCOPED_TRACE(std::to_string(k.floated) + (trim ? " trimmed " : " ") + text);
        const double height = trim ? k.trimmed : k.whole;
        Page p(std::string("<div id=f></div><div id=a>") + text + "</div><div id=b>X</div>",
            std::string(kBase) + "#f{float:left;width:20px;height:" + std::to_string(k.floated) +
                "px}#a{line-height:20px" + (trim ? ";text-box:trim-end text alphabetic" : "") + "}#c{clear:both}");
        Context cx(p);
        Laid l;
        ASSERT_NO_FATAL_FAILURE(lay(l, cx));
        EXPECT_EQ(l.at(p.el("#a")).h, px(height));
        EXPECT_EQ(l.at(p.el("#b")).y, px(height));
      }
    }
  }
}

// It reaches the first and last formatted lines through nested blocks with no padding or border between.
TEST(TextBoxTrim, ThroughNestedBlocks) {
  Page p("<div id=a><div id=c><span id=s>XX</span> XX</div><div id=d>XX <span id=t>XX</span></div></div><div id=b>X</div>",
      std::string(kBase) + "#a{width:100px;line-height:40px;text-box:trim-both cap alphabetic}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 0, 100, 30));
  EXPECT_EQ(l.at(p.el("#d")), R(0, 30, 100, 26));
  EXPECT_EQ(l.at(p.el("#b")).y, px(56));
}

// Through a flow root too: "Like ::first-line, this property does not apply to, or propagate through, flex, grid, or
// table formatting contexts" (CSS Inline 3, 6.1), and a flow root's first and last lines are its parent's first and
// last formatted lines (CSS Pseudo 4, 2.3).
TEST(TextBoxTrim, ThroughAFlowRoot) {
  Page p("<div id=a><div id=c style='display:flow-root'><span id=s>XX</span></div></div><div id=b>X</div>",
      std::string(kBase) + "#a{width:100px;line-height:40px;text-box:trim-both cap alphabetic}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 0, 100, 16));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")).y, px(16));
}

TEST(TextBoxTrim, Refusals) {
  refusals({
      {"<div id=a>X</div>", "#a{text-box:trim-both cap alphabetic}", nullptr},
      {"<div id=a><span id=s>X</span></div>", "#s{text-box-trim:trim-both}", nullptr},
      {"<div id=a>X</div>", "#a::first-letter{initial-letter:2;text-box-trim:trim-both}", nullptr},
  });
}

// ---- decorations (CSS Text Decoration 4, 2.1) ----

namespace {

// The decorating boxes of each run of a line's fragment, as nodes (with the ::first-line's flagged by a trailing '*'),
// keyed by the run's text.
std::map<std::string, std::vector<std::string>> decorations(const GLAY_Fragment * line, const std::map<const void *, std::string> & names) {
  std::map<std::string, std::vector<std::string>> out;
  const char * text = nullptr;
  size_t n = 0;
  const GLAYINLINE_Line * l = glay__inline_fragment_line(line, &text, &n);
  EXPECT_NE(l, nullptr);
  for (size_t i = 0; l && i < l->run_count; i++) {
    size_t count = 0;
    const GLAY_InlineDecoration * d = glay__inline_run_decorations(line, i, &count);
    std::vector<std::string> v;
    for (size_t j = 0; j < count; j++) {
      auto it = names.find(glay_box_node(d[j].box));
      v.push_back((it == names.end() ? std::string("?") : it->second) + (d[j].first_line ? "*" : ""));
    }
    out[std::string(text + l->runs[i].start, l->runs[i].end - l->runs[i].start)] = v;
  }
  return out;
}

} // namespace

// From the block through an inline box, innermost first; not into an atomic inline, whose own decorates its content.
TEST(Decorations, PropagatedToTheTextTheyDecorate) {
  Page p("<div id=a>AA <span id=s>BB <span id=t>CC</span></span> <span id=i>DD</span> EE</div>",
      std::string(kBase) +
          "#a{width:400px;text-decoration:underline} #s{text-decoration:line-through} #i{display:inline-block;text-decoration:overline}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  std::map<const void *, std::string> names{{p.el("#a"), "a"}, {p.el("#s"), "s"}, {p.el("#t"), "t"}, {p.el("#i"), "i"}};
  ASSERT_EQ(l.line_fragments[p.el("#a")].size(), 1u);
  auto d = decorations(l.line_fragments[p.el("#a")][0], names);
  EXPECT_EQ(d["AA "], (std::vector<std::string>{"a"}));
  EXPECT_EQ(d["BB "], (std::vector<std::string>{"s", "a"}));
  EXPECT_EQ(d["CC"], (std::vector<std::string>{"s", "a"})); // #t sets none
  EXPECT_EQ(d[" EE"], (std::vector<std::string>{"a"}));
  // The inline-block's text decorates with its own only.
  ASSERT_EQ(l.line_fragments[p.el("#i")].size(), 1u);
  auto di = decorations(l.line_fragments[p.el("#i")][0], names);
  EXPECT_EQ(di["DD"], (std::vector<std::string>{"i"}));
  // And it moves nothing.
  EXPECT_EQ(l.at(p.el("#t")), R(120, 0, 40, 20));
}

// From an inline box into the blocks that split it, and what is in them; not into a float or a positioned box in it, or a table's cell.
TEST(Decorations, PropagatedToTheBlocksThatSplitAnInlineBox) {
  Page p("<div id=a><span id=s>AA <span id=t><div id=b>BB<div id=c>CC</div></div></span><div id=f>FF</div><div id=o>OO</div></span><div id=d>DD</div></div>",
      std::string(kBase) + "#a{width:400px} #s{text-decoration:underline} #t{text-decoration:overline} #c{text-decoration:line-through}"
                           " #f{float:left} #o{position:absolute}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  std::map<const void *, std::string> names{{p.el("#a"), "a"}, {p.el("#s"), "s"}, {p.el("#t"), "t"}, {p.el("#c"), "c"}};
  const auto of = [&](const char * id, const char * text) {
    const auto & lines = l.line_fragments[p.el(id)];
    EXPECT_EQ(lines.size(), 1u) << id;
    return lines.empty() ? std::vector<std::string>{"none"} : decorations(lines[0], names)[text];
  };
  EXPECT_EQ(of("#b", "BB"), (std::vector<std::string>{"t", "s"}));
  EXPECT_EQ(of("#c", "CC"), (std::vector<std::string>{"c", "t", "s"}));
  EXPECT_EQ(of("#f", "FF"), (std::vector<std::string>{}));
  EXPECT_EQ(of("#o", "OO"), (std::vector<std::string>{}));
  EXPECT_EQ(of("#d", "DD"), (std::vector<std::string>{}));
}

// A ::first-line that decorates is a decorating box on the first line only, just inside its element.
TEST(Decorations, TheFirstLinesOnTheFirstLine) {
  Page p("<div id=a>AA <span id=s>BB</span> CC DD</div>", std::string(kBase) + "#a{width:200px} #a::first-line{text-decoration:underline}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  std::map<const void *, std::string> names{{p.el("#a"), "a"}, {p.el("#s"), "s"}};
  ASSERT_EQ(l.line_fragments[p.el("#a")].size(), 2u);
  auto first = decorations(l.line_fragments[p.el("#a")][0], names);
  auto second = decorations(l.line_fragments[p.el("#a")][1], names);
  EXPECT_EQ(first["AA "], (std::vector<std::string>{"a*"}));
  EXPECT_EQ(first["BB"], (std::vector<std::string>{"a*"}));
  for (const auto & kv : second) {
    EXPECT_TRUE(kv.second.empty()) << kv.first;
  }
}

// The ::first-line that is the line's is a decorating box inside the innermost block, and the blocks' own are outside it (CSS
// Pseudo 4, 2.3). An outer ::first-line's decoration is not drawn, as the rest of it is not.
TEST(Decorations, TheFirstLineInsideTheInnermostBlock) {
  Page p("<div id=a><div id=b>AA <span id=s>BB</span> CC DD</div></div>",
      std::string(kBase) +
          "#a{width:200px;text-decoration:overline} #a::first-line{text-decoration:underline} #b::first-line{text-decoration:line-through}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  std::map<const void *, std::string> names{{p.el("#a"), "a"}, {p.el("#b"), "b"}, {p.el("#s"), "s"}};
  ASSERT_EQ(l.line_fragments[p.el("#b")].size(), 2u);
  auto first = decorations(l.line_fragments[p.el("#b")][0], names);
  auto second = decorations(l.line_fragments[p.el("#b")][1], names);
  EXPECT_EQ(first["AA "], (std::vector<std::string>{"b*", "a"}));
  EXPECT_EQ(first["BB"], (std::vector<std::string>{"b*", "a"}));
  for (const auto & kv : second) {
    EXPECT_EQ(kv.second, (std::vector<std::string>{"a"})) << kv.first;
  }
}

TEST(Decorations, Refusals) {
  refusals({
      // CSS Text Decoration 4, 2.1: no effect on descendants on an element with display: contents.
      {"<div id=a><span id=c>X</span></div>", "#c{display:contents;text-decoration:underline}", nullptr},
  });
}

// ---- restyles ----

// An edit of a ::first-line or ::first-letter rebuilds, and the result is a layout from scratch's: on a block with inline
// content, and on one whose first formatted line is a child's (whose own restyle would otherwise keep the boxes).
TEST(FirstRestyle, AnEditOfEitherIsLaidOutAgain) {
  const char * bodies[] = {"<div id=a>XX <span id=s>XX</span> XX XX <span id=t>XX</span></div>",
      "<div id=a><div id=b>XX <span id=s>XX</span> XX XX <span id=t>XX</span></div></div>"};
  for (const char * body : bodies) {
    Page p(body, std::string(kBase) +
        "#a{width:200px} .f::first-line{font-size:40px} .g::first-letter{font-size:40px} .h::first-letter{color:red}");
    Context cx(p);
    Laid before;
    ASSERT_NO_FATAL_FAILURE(lay(before, cx));
    EXPECT_EQ(before.at(p.el("#t")), R(60, 20, 40, 20));
    GMARK_Tree_Node * a = p.el("#a");
    const char * classes[] = {"f", "g", "", "f h", "", "g"};
    for (const char * cls : classes) {
      ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
      p.sync();
      GLAY_Change ch{a, GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
      Laid got;
      ASSERT_NO_FATAL_FAILURE(lay(got, cx));
      Context scratch(p);
      Laid want;
      ASSERT_NO_FATAL_FAILURE(lay(want, scratch));
      EXPECT_EQ(got.at(p.el("#s")), want.at(p.el("#s"))) << body << " " << cls;
      EXPECT_EQ(got.at(p.el("#t")), want.at(p.el("#t"))) << body << " " << cls;
      EXPECT_EQ(letter_texts(got), letter_texts(want)) << body << " " << cls;
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
// ---- initial-letter in a column ----

// The letter in a column is laid out as in a row along the block axis (CSS Inline 3, 7.4: "In the block axis, the
// initial letter is positioned with respect to the line box in which it originates"), every distance from the
// block-start edge of the first line box. 20px Ahem (no BASE table: its cap height is its 16px ascent, its central
// baseline 6px toward the line-over side from its alphabetic one), two lines of 20px. In vertical-rl the block start is
// the right, the line-over side: the first column's cap height is at its right edge and the second's alphabetic
// baseline 36px from it, so the letter is 36 / 0.8 = 45px, its alphabetic baseline 36px from the right and its content
// area 36px right of that and 9px left: 45px from the right, as in a row (InitialLetter.ADropCapExcludesTheLinesBesideIt),
// its 45px advance down the column. sideways-rl, on alphabetic baselines, is laid out the same. In sideways-lr the
// block start is the left, also the line-over side, and the inline start the bottom: the same from the left and from the
// bottom of the 200px column. In vertical-lr the line-over side faces the block end: the letter's under point (its
// alphabetic baseline) is put on the first column's (4px from its left: 6px under its axis) and its over point on the
// second column's cap height (40px), and its 9px of descent reach 5px before the block start, which moves every line
// 5px toward the block end (7.4.1: its block-start margin edge is below the containing block's block-start content
// edge). The letter then ends 40px into the lines, at the third column's start, which it leaves clear.
TEST(InitialLetter, InEveryColumnMode) {
  struct T {
    const char * sheet;
    Rect letter, s, t, u;
    int32_t w;
  } cases[] = {
      {"#a{writing-mode:vertical-rl}", R(55, 0, 45, 45), R(80, 85, 20, 40), R(40, 45, 20, 40), R(20, 120, 20, 40), px(100)},
      {"#a{writing-mode:vertical-rl;dominant-baseline:alphabetic}", R(55, 0, 45, 45), R(80, 85, 20, 40), R(40, 45, 20, 40),
          R(20, 120, 20, 40), px(100)},
      {"#a{writing-mode:sideways-rl}", R(55, 0, 45, 45), R(80, 85, 20, 40), R(40, 45, 20, 40), R(20, 120, 20, 40), px(100)},
      {"#a{writing-mode:sideways-rl;dominant-baseline:central}", R(55, 0, 45, 45), R(80, 85, 20, 40), R(40, 45, 20, 40),
          R(20, 120, 20, 40), px(100)},
      {"#a{writing-mode:sideways-lr}", R(0, 155, 45, 45), R(0, 75, 20, 40), R(40, 115, 20, 40), R(60, 40, 20, 40), px(100)},
      {"#a{writing-mode:vertical-lr}", R(0, 0, 45, 45), R(5, 85, 20, 40), R(45, 0, 20, 40), R(65, 60, 20, 40), px(105)},
  };
  for (const T & c : cases) {
    Page p("<div id=a>XX <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX XX <span id=u>XX</span> XX XX</div>",
        std::string(kBase) + "#a{height:200px} #a::first-letter{initial-letter:2} " + c.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << c.sheet << ": " << cx.refused.features[0];
    ASSERT_EQ(l.letters[p.el("#a")].size(), 1u) << c.sheet;
    EXPECT_EQ(l.letters[p.el("#a")][0], c.letter) << c.sheet;
    EXPECT_EQ(l.at(p.el("#s")), c.s) << c.sheet;
    EXPECT_EQ(l.at(p.el("#t")), c.t) << c.sheet;
    EXPECT_EQ(l.at(p.el("#u")), c.u) << c.sheet;
    EXPECT_EQ(l.at(p.el("#a")).w, c.w) << c.sheet;
  }
}

// An atomic letter in a column (7.3: "use its over and under content-box edges"): its block-start content edge on the
// first column's block-start alignment point and its block-end one on the second's block-end point, 36px apart, as in
// a row (InitialLetter.AnAtomicInitialLetter); its 20px of inline size down the column. In vertical-rl from the right
// edge of the three columns (60px wide); in sideways-lr from the left and from the bottom of the 200px column; in
// vertical-lr its block-start point is the first column's alphabetic baseline, 4px from its left, and its block-end
// point the second column's cap height, at 40px.
TEST(InitialLetter, AnAtomicLetterInAColumn) {
  struct T {
    const char * wm;
    Rect l, s, t, u;
  } cases[] = {
      {"vertical-rl", R(24, 0, 36, 20), R(40, 20, 20, 40), R(20, 80, 20, 40), R(0, 60, 20, 40)},
      {"sideways-lr", R(0, 180, 36, 20), R(0, 140, 20, 40), R(20, 80, 20, 40), R(40, 100, 20, 40)},
      {"vertical-lr", R(4, 0, 36, 20), R(0, 20, 20, 40), R(20, 80, 20, 40), R(40, 60, 20, 40)},
  };
  for (const T & c : cases) {
    Page p("<div id=a><span id=l>X</span> <span id=s>XX</span> XX XX XX <span id=t>XX</span> XX XX <span id=u>XX</span></div>",
        std::string(kBase) + "#a{height:200px;writing-mode:" + c.wm + "} #l{display:inline-block;initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << c.wm << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#l")), c.l) << c.wm;
    EXPECT_EQ(l.at(p.el("#s")), c.s) << c.wm;
    EXPECT_EQ(l.at(p.el("#t")), c.t) << c.wm;
    EXPECT_EQ(l.at(p.el("#u")), c.u) << c.wm;
    EXPECT_EQ(l.at(p.el("#a")).w, px(60)) << c.wm;
  }
}

// Under `border-box` alignment (7.3) in 30px lines the letter's border box spans the first column's block-start point
// to the second's block-end point: in a row the cap height 5px down (half-leading 5px) to the second baseline at 51px,
// 46px (InitialLetter.AlignmentPoints). From the right in vertical-rl and from the left in sideways-lr; in vertical-lr
// from the first column's alphabetic baseline (5px of half-leading and 4px of descent from its left, 9px) to the
// second's cap height (30 + 9 + 16 = 55px). Its content fills it: set at 46px, 46px along the column.
TEST(InitialLetter, BorderBoxInAColumn) {
  struct T {
    const char * wm;
    double from_start;
  } cases[] = {{"vertical-rl", 5}, {"sideways-rl", 5}, {"sideways-lr", 5}, {"vertical-lr", 9}};
  for (const T & c : cases) {
    Page p("<div id=b>XX</div>", std::string(kBase) + "#b{height:200px;line-height:30px;writing-mode:" + c.wm +
                                     "} #b::first-letter{initial-letter:2;initial-letter-align:border-box alphabetic}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << c.wm << ": " << cx.refused.features[0];
    ASSERT_EQ(l.letters[p.el("#b")].size(), 1u) << c.wm;
    Rect b = l.at(p.el("#b")), k = l.letters[p.el("#b")][0];
    bool right = std::string(c.wm).find("-rl") != std::string::npos;
    EXPECT_EQ(right ? (b.x + b.w) - (k.x + k.w) : k.x - b.x, px(c.from_start)) << c.wm;
    EXPECT_EQ(k.w, px(46)) << c.wm;
    EXPECT_EQ(k.h, px(46)) << c.wm;
  }
}

// A multi-line letter in a column (Multi-line Initial Letters), as InitialLetter.MultiLine's in a row along the block
// axis: "X X" (135px along the column) wraps in 60px, its first line on a line box of its own and its second beside the
// first line of the normal text, 45px further (its margin box's extent); "X" has no room beside it and goes past it, to
// 90px. In vertical-rl from the right of the 110px of columns; in vertical-lr from the left, where the letter's 5px
// before its first column (InitialLetter.InEveryColumnMode) moves the lines 5px and the letter reaches 40px past each
// line box's start, so the steps are 45px still and the text past it starts at 90px.
TEST(InitialLetter, MultiLineInAColumn) {
  struct T {
    const char * wm;
    Rect s0, s1, t;
  } cases[] = {
      {"vertical-rl", R(65, 0, 45, 45), R(20, 0, 45, 45), R(0, 0, 20, 20)},
      {"vertical-lr", R(0, 0, 45, 45), R(45, 0, 45, 45), R(90, 0, 20, 20)},
  };
  for (const T & c : cases) {
    Page p("<div id=a><span id=s>X X</span> <span id=t>X</span></div>",
        std::string(kBase) + "div{height:60px;writing-mode:" + c.wm + "} #s{initial-letter:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << c.wm << ": " << cx.refused.features[0];
    EXPECT_EQ(l.rects[p.el("#s")], (std::vector<Rect>{c.s0, c.s1})) << c.wm;
    EXPECT_EQ(l.at(p.el("#t")), c.t) << c.wm;
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 110, 60)) << c.wm;
  }
}

// A line clamp among a multi-line letter's lines in a column (InitialLetter.ALineClampAmongItsLines along the block
// axis): one line kept holds the letter's first line box, whose fragment reaches 45px; two put the mark on a line
// 45px past the first, 20px thick, and the block is 65px, in vertical-lr 5px more (its lines moved by the letter's
// descent before the block start, InitialLetter.InEveryColumnMode).
TEST(InitialLetter, ALineClampInAColumn) {
  for (const char * wm : {"vertical-rl", "vertical-lr"}) {
    int32_t more = std::string(wm) == "vertical-lr" ? px(5) : 0;
    {
      Page p("<div id=a><span id=s>X X X</span> <span id=t>X</span></div>",
          std::string(kBase) + "div{height:60px;max-lines:1;continue:collapse;writing-mode:" + wm + "} #s{initial-letter:2}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << wm << ": " << cx.refused.features[0];
      EXPECT_EQ(l.at(p.el("#a")).w, px(45)) << wm;
    }
    {
      Page p("<div id=a><span id=s>X X X</span> <span id=t>X</span></div>",
          std::string(kBase) + "div{height:60px;line-clamp:2;writing-mode:" + wm + "} #s{initial-letter:2}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << wm << ": " << cx.refused.features[0];
      EXPECT_EQ(l.at(p.el("#a")).w, px(65) + more) << wm;
    }
  }
}

// The letter's content box fits the margin boxes of the atomic inlines in it in a column too (Sizing the Initial Letter
// Box), across the column as InitialLetter.AtomicInlinesAndRubyInIt's down a row. On alphabetic baselines a 70px
// (across) inline-block's alphabetic baseline is its line-under margin edge (CSS Inline 3, A.3), the left in a column,
// so it reaches 70px toward the line-over side from the letter's baseline, where its glyphs reach 36px. In vertical-rl
// the line-over side is the block start: the letter, with 1px of padding there (without, what is over its alignment point is
// ignored), is 80px across and raised 35px, its first column 35px further
// from the right edge, and the inline-block's left edge on its baseline, 71px from the right. In vertical-lr it is the block end: the letter, 79px across, reaches past the lines' end, and its
// 9px of descent 5px before the block start (InitialLetter.InEveryColumnMode), which moves the column 5px. A ruby
// annotation in it, at the letter's 45px, is on the line-over side of its base and the box holds it: 90px across and the padding.
TEST(InitialLetter, AtomicInlinesAndRubyInItInAColumn) {
  struct T {
    const char * wm;
    Rect s, t, line;
  } cases[] = {
      {"vertical-rl;--p:1px", R(0, 0, 80, 55), R(9, 45, 70, 10), R(25, 0, 20, 200)},
      {"vertical-lr", R(0, 0, 79, 55), R(9, 45, 70, 10), R(5, 0, 20, 200)},
  };
  for (const T & c : cases) {
    Multi m = multi("<div id=a><span id=s>X<i id=t></i></span> X</div>",
        std::string("div{height:200px;dominant-baseline:alphabetic;writing-mode:") + c.wm +
            "} #s{initial-letter:2;padding-block-start:var(--p,0)} #t{display:inline-block;width:70px;height:10px}");
    EXPECT_TRUE(m.refused.empty()) << c.wm << ": " << m.refused[0];
    EXPECT_EQ(m.s, (std::vector<Rect>{c.s})) << c.wm;
    EXPECT_EQ(m.t, (std::vector<Rect>{c.t})) << c.wm;
    EXPECT_EQ(m.lines, (std::vector<Rect>{c.line})) << c.wm;
  }
  Multi m = multi("<div id=a><span id=s>X<ruby>X<rt id=t>p</rt></ruby></span> X</div>",
      "div{height:200px;writing-mode:vertical-rl} #s{initial-letter:2;padding-right:1px} rt{font-size:10px;line-height:1}");
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  ASSERT_EQ(m.s.size(), 1u);
  ASSERT_EQ(m.t.size(), 1u);
  EXPECT_EQ(m.t[0].x + m.t[0].w + px(1), m.s[0].x + m.s[0].w);
  EXPECT_EQ(m.t[0].y, px(45));
  EXPECT_EQ(m.t[0].w, px(45));
  EXPECT_EQ(m.s[0].w, px(91));
}

// A box in the letter is set where the letter's own line puts it inside the letter's fragment: its content area, the
// letter's, from the letter's edge on the block-start side, in every column mode as in a row.
TEST(InitialLetter, ABoxInItInAColumn) {
  for (const char * wm : {"vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr"}) {
    Multi m = multi("<div id=a><span id=s><b id=t>X</b></span> XX XX XX XX</div>",
        std::string("div{height:200px;writing-mode:") + wm + "} #s{initial-letter:2}");
    EXPECT_TRUE(m.refused.empty()) << wm << ": " << m.refused[0];
    ASSERT_EQ(m.s.size(), 1u) << wm;
    EXPECT_EQ(m.t, m.s) << wm;
  }
}

// A multi-line letter's last line is laid out again alone, on one line, in a column as in a row: "XX X XX X" at 45px
// (360px down the column) wraps in 200px as "XX X" (180px) twice, and its last line, which has a break opportunity,
// stays one line of 180px. Each line is 45px across, the block 90px; the first from the right edge in vertical-rl.
TEST(InitialLetter, ItsLastLineStaysWholeInAColumn) {
  Page p("<div id=a><span id=s>XX X XX X</span></div>",
      std::string(kBase) + "div{height:200px;writing-mode:vertical-rl} #s{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.rects[p.el("#s")], (std::vector<Rect>{R(45, 0, 45, 180), R(0, 0, 45, 180)}));
  EXPECT_EQ(l.at(p.el("#a")).w, px(90));
}

// css-inline-3 gives a size and a sink no upper bound. A letter of 1001 lines of 20px is set so its cap height reaches the
// last line's baseline; one of 2 lines sunk 1001 has the room of its sink, as one sunk 3 has. One longer than a length can be is
// saturated, and the result says so (glay_layout_result_clamped()); its other side is still exact. Past INT32_MAX lines
// the layout fails with GLAY_ERR_LIMIT.
TEST(InitialLetter, ASizeAndASinkHaveNoMostNumberOfLines) {
  struct Case {
    const char * value;
    const char * more;
    Rect letter;
    bool clamped;
  };
  const double most = glay_unit_to_px(glay_unit_max());
  const Case cases[] = {
      {"1001", "", R(0, 0, 50040, 25020), false},
      {"2 1001", "", R(0, 0, 90, 20016), false},
      {"2 3", "", R(0, 0, 90, 56), false},
      {"1001", "display:inline-block;", R(0, 0, 40, 20016), false},
      {"1001", "initial-letter-align:border-box alphabetic;", R(0, 0, 40032, 20016), false},
      {"1000000", "display:inline-block;", R(0, 0, 40, 19999996), false},
      // 49999990 and 39999992 across.
      {"1000000", "", R(0, 0, most, 24999995), true},
      {"1000000", "initial-letter-align:border-box alphabetic;", R(0, 0, most, 19999996), true},
  };
  for (const Case & k : cases) {
    Page p("<div id=a><span id=s>XX</span> XX XX XX</div>",
        std::string(kBase) + "#a{width:200px} #s{" + k.more + "initial-letter:" + k.value + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << k.value << " " << k.more;
    EXPECT_EQ(l.at(p.el("#s")), k.letter) << k.value << " " << k.more;
    EXPECT_EQ(glay_layout_result_clamped(l.result), k.clamped) << k.value << " " << k.more;
  }
  const char * const past = "An initial letter's size or sink is past INT32_MAX lines";
  struct Limit {
    const char * value;
    const char * more;
  };
  const Limit limits[] = {
      {"1e12", ""},
      {"1e12 raise", ""},
      {"calc(infinity)", ""},
      {"calc(infinity) 1", ""},
      {"calc(infinity)", "display:inline-block;"},
      {"1e308 1", "display:inline-block;"},
  };
  for (const Limit & k : limits) {
    Page p("<div id=a><span id=s>XX</span> XX XX XX</div>",
        std::string(kBase) + "#a{width:200px} #s{" + k.more + "initial-letter:" + k.value + "}");
    Context cx(p);
    Laid l;
    GLAY_Environment env = viewport();
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(cx.c, &env, &l.result, &e), GLAY_ERR_LIMIT) << k.value << " " << k.more;
    EXPECT_STREQ(e.message, past) << k.value << " " << k.more;
  }
}

// CSS Text 4, `text-autospace-size`: the space between an ideograph and a letter is that many ic, 0.125 where nothing says,
// and a negative one, which the grammar does not take, leaves what was there. A number past what can be held is as large
// as one can be, 32766.
TEST(TextAutospaceSize, IsTheSpaceBetweenAnIdeographAndALetter) {
  const std::pair<const char *, int> cases[] = {{"", 85}, {"text-autospace-size:0.5", 100}, {"text-autospace-size:0", 80},
      {"text-autospace-size:-0.25", 85}, {"text-autospace-size:1000000", 80 + 40 * 32766},
      {"text-autospace-size:1e40", 80 + 40 * 32766}};
  for (const auto & [declaration, width] : cases) {
    Page p("<div id=a><span>\xe5\x9b\xbdX</span></div>", std::string(kBase) + "#a{width:max-content;font-size:40px;" + declaration + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(width)) << declaration;
  }
}

// The advance a `tab-size` number counts in is kept for each face, set of features and location, not for each size: paragraphs
// that alternate sizes, and more sets of features than are kept, each have their own stops, on a second layout too.
TEST(TabSize, TheSpaceIsOfEachParagraphsSettings) {
  std::string body, style = std::string(kBase) + "div{white-space:pre;tab-size:4} i{display:inline-block;width:5px;height:5px}";
  const int n = 24;
  for (int i = 0; i < n; i++) {
    body += "<div id=d" + std::to_string(i) + ">&#9;<i id=s" + std::to_string(i) + "></i></div>";
    style += " #d" + std::to_string(i) + "{font-size:" + (i % 2 ? "40px" : "20px") + ";font-feature-settings:'ss" +
             std::to_string(10 + i % 11) + "'}";
  }
  Page p(body.c_str(), style);
  Context cx(p);
  for (int again = 0; again < 2; again++) {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    for (int i = 0; i < n; i++) {
      EXPECT_EQ(l.at(p.el(("#s" + std::to_string(i)).c_str())).x, px(i % 2 ? 160 : 80)) << i;
    }
  }
}
