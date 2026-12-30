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

// Ruby (step 3.3h; CSS Ruby 1): box generation, the anonymous ruby boxes and pairing (2.2, 2.3), and the layout of
// bases and annotations in their columns through layout-inline's annotations (3), with the refusals of what another step
// builds.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct Laid {
  std::map<const void *, std::vector<Rect>> rects;
  std::map<const void *, std::vector<Rect>> lines; // by the node of the box the lines are in
  std::map<const void *, GLAY_Baselines> baselines;
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), lines(std::move(o.lines)), baselines(std::move(o.baselines)), result(o.result) {
    o.result = nullptr;
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  // The union of a node's fragments.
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
    } else if (glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.rects[glay_box_node(b)].push_back(r);
      out.baselines[glay_box_node(b)] = glay_fragment_baselines(k);
      next = glay_box_node(b);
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

// Every case: 20px Ahem (16px ascent, 4px descent) on 20px lines, annotations at 10px. markup's sheet gives `rt` no
// font size, so the cases give it one.
// The cases whose annotations have spaces give rt and rtc `text-justify: ruby`, CSS Ruby 1's Appendix A.1, which
// markup's sheet leaves out: under it an annotation is not spread at its spaces.
const char * const kPlain = "body{font:20px/1 Ahem} rt{font-size:10px;line-height:1}";
const char * const kBase = "body{font:20px/1 Ahem} rt{font-size:10px;line-height:1} rt,rtc{text-justify:ruby}";

// Whether a refusal starts with `feature` and names `step`.
bool refused(const Context & cx, const std::string & feature, const std::string & step) {
  for (const std::string & f : cx.refused.features) {
    if (f.compare(0, feature.size(), feature) == 0 && f.size() >= step.size() + 3 &&
        f.compare(f.size() - step.size() - 3, std::string::npos, " (" + step + ")") == 0) {
      return true;
    }
  }
  return false;
}

std::string all(const Context & cx) {
  std::string s;
  for (const std::string & f : cx.refused.features) {
    s += f + "; ";
  }
  return s;
}

} // namespace

// One annotation over a base: the ruby container is the base's column, the annotation stands over it in its own
// track, and with no half-leading the line grows by the annotation's 10px (CSS Ruby 1, 3.6). rp makes no box.
TEST(Ruby, AnAnnotationStandsOverItsBase) {
  Page p("<div id=a>Y<ruby id=r>XX<rp>(</rp><rt id=t>pp</rt><rp>)</rp></ruby><span id=y>Y</span></div>"
         "<div id=b style='line-height:40px'>Y<ruby id=r2>XX<rt id=t2>pp</rt></ruby></div>",
      kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#y")), R(60, 10, 20, 20));
  // A 10px half-leading holds the 10px annotation: the line does not grow.
  EXPECT_EQ(l.at(p.el("#b")), R(0, 30, 1280, 40));
  EXPECT_EQ(l.at(p.el("#t2")), R(20, 30, 40, 10));
}

// Each column is as wide as its widest content, and every base and annotation spans its column (CSS Ruby 1, 3.1.1);
// an annotation wider than its base widens the column, and hangs 5 px (0.5ic of its font) over the Y beside the ruby,
// which overlaps the ruby container box (5.1).
TEST(Ruby, ColumnsAreAsWideAsTheirWidestContent) {
  Page p("<div id=a>Y<ruby id=r><span id=b1 style='display:ruby-base'>X</span><span id=b2 style='display:ruby-base'>XX"
         "</span><rt id=t1>pppp</rt><rt id=t2>p</rt></ruby><span id=y>Y</span></div>"
         "<div id=b>Y<ruby id=r2>XX<rt id=t3>pppppppppp</rt></ruby><span id=y2>Y</span></div>",
      kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(15, 10, 80, 20));
  EXPECT_EQ(l.at(p.el("#b1")), R(15, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#b2")), R(55, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(15, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(55, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#y")), R(95, 10, 20, 20));
  EXPECT_EQ(l.at(p.el("#r2")), R(15, 40, 100, 20));
  EXPECT_EQ(l.at(p.el("#t3")), R(15, 30, 100, 10));
  EXPECT_EQ(l.at(p.el("#y2")), R(110, 40, 20, 20));
}

// CSS Ruby 1, 5.1: an annotation longer than its base hangs over the text beside the ruby (by 0.5ic of its font, as
// Chromium does). The ruby container box keeps spanning its column, which the text beside it overlaps, and so does an
// annotation of another level over the same base. Over an empty base nothing hangs.
TEST(Ruby, AnOverhangKeepsEveryBoxSpanningItsColumn) {
  Page p("<div>Y<ruby id=r>X<rt id=t1>pppp</rt><rtc style='ruby-position:under'><rt id=t2>pp</rt></rtc></ruby>"
         "<span id=y>Y</span></div>"
         "<div>Y<ruby id=e><rt id=t3>pppp</rt></ruby><span id=y2>Y</span></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(15, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(15, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(15, 30, 40, 10));
  EXPECT_EQ(l.at(p.el("#y")), R(50, 10, 20, 20));
  EXPECT_EQ(l.at(p.el("#e")).x, px(20));
  EXPECT_EQ(l.at(p.el("#t3")).x, px(20));
  EXPECT_EQ(l.at(p.el("#y2")).x, px(60));
}

// A ruby wider than its line overflows it with each annotation over its own base: none is moved back into the line.
TEST(Ruby, AnOverflowingRubyKeepsEachAnnotationOverItsBase) {
  Page p("<div id=a style='width:100px'>YYY<ruby id=r>XX<rt id=t1>pp</rt>XX<rt id=t2>pp</rt>XX<rt id=t3>pp</rt></ruby>"
         "</div>",
      kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(60, 10, 120, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(60, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(100, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#t3")), R(140, 0, 40, 10));
}

// CSS Ruby 1, 2.2 and 2.3: internal ruby boxes outside a ruby are wrapped in an anonymous one, a lone annotation pairs
// with an anonymous empty base whose column is the annotation's, inline content in a ruby is one anonymous base, and
// an annotation past the bases pairs with an empty base.
TEST(Ruby, AnonymousBoxesAndPairing) {
  Page p("<div id=a>Y<span id=s style='display:ruby-text;font-size:10px'>pp</span><span id=y>Y</span></div>"
         "<div id=b>Y<span id=b1 style='display:ruby-base'>XX</span><span id=t1 style='display:ruby-text;"
         "font-size:10px'>pppp</span>Y</div>"
         "<div id=c><ruby id=r2><span id=b2>X</span><span id=b3>YY</span><rt id=t2>p</rt><rt id=t3>pppppp</rt></ruby>"
         "</div>",
      kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#s")), R(20, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#y")), R(40, 10, 20, 20));
  EXPECT_EQ(l.at(p.el("#b1")), R(20, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(20, 30, 40, 10));
  EXPECT_EQ(l.at(p.el("#r2")), R(0, 70, 120, 20));
  EXPECT_EQ(l.at(p.el("#b3")), R(20, 70, 40, 20));
  EXPECT_EQ(l.at(p.el("#t2")), R(0, 60, 60, 10));
  EXPECT_EQ(l.at(p.el("#t3")), R(60, 60, 60, 10));
}

// Two annotations after one base are one level: the second pairs with an anonymous empty base after it (CSS Ruby 1,
// 2.3). Levels are annotation containers, which hold their annotations and take their own ruby-position (3.1.2, 4.1).
TEST(Ruby, LevelsAndAnnotationContainers) {
  Page p("<div id=a>Y<ruby id=r>XX<rt id=t1>pp</rt><rt id=t2>ppp</rt></ruby>Y</div>"
         "<div id=c>Y<ruby id=r4>XX<rtc id=c1 style='display:ruby-text-container'><rt id=t5>pp</rt></rtc>"
         "<rtc id=c2 style='display:ruby-text-container;ruby-position:under'><rt id=t6>ppp</rt></rtc></ruby>Y</div>",
      kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 10, 70, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(20, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(60, 0, 30, 10));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 30, 1280, 40));
  EXPECT_EQ(l.at(p.el("#r4")), R(20, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#c1")), R(20, 30, 40, 10));
  EXPECT_EQ(l.at(p.el("#t5")), R(20, 30, 40, 10));
  EXPECT_EQ(l.at(p.el("#c2")), R(20, 60, 40, 10));
  EXPECT_EQ(l.at(p.el("#t6")), R(20, 60, 40, 10));
}

// In vertical-rl over is the right of the column and under its left; inter-character is over there (CSS Ruby 1, 4.1).
// The blocks stack down the page, each 100px tall.
// A box that holds nothing, in a paragraph with no text at all: an empty range of it, not a read past its spans (the
// sanitizer builds see one).
TEST(Ruby, BoxesAroundNoText) {
  for (const char * body : {"<ruby><b></b></ruby>", "<ruby></ruby>", "<ruby><rt></rt></ruby>",
           "<span><span style='display:contents'></span></span>", "<ruby><b style='display:contents'></b></ruby>",
           "X<ruby><b></b></ruby>", "<rt></rt>", "<rt style='font-size:0px'></rt>", "<rt style='font-size:0px'>X</rt>",
           "X<rt style='font-size:0px'></rt>", "<ruby>X<rt style='font-size:0px'>X</rt></ruby>",
           "<ruby><rt style='font-size:0px'></rt></ruby>", "<span style='font-size:0px;text-emphasis:dot'>XX</span>",
           "<ruby style='text-emphasis:dot'>X<rt style='font-size:0px'>X</rt></ruby>",
           "<ruby>X<rt>X<ruby>X<rt style='font-size:0px'>X</rt></ruby></rt></ruby>"}) {
    SCOPED_TRACE(body);
    Page p(std::string("<div id=a>") + body + "</div>", kBase);
    Context cx(p, false);
    Laid l;
    lay(l, cx);
  }
}

// A base whose boxes hold no text has an annotation as an empty base has: the annotation stands where one over no base does.
TEST(Ruby, AnAnnotationOverBoxesAroundNoText) {
  for (const char * rt : {"pp", ""}) {
    std::vector<Rect> want;
    for (const char * base : {"", "<b></b>", "<b><i></i></b>", "<b></b><i></i>", "<object></object>", "<slot></slot>", "<rb></rb>", "<rb><b></b></rb>"}) {
      SCOPED_TRACE(base);
      Page p(std::string("<div id=a>Y<ruby id=r>") + base + "<rt id=t>" + rt + "</rt></ruby><span id=y>Y</span></div><div id=b>Y<ruby>X<rt>p</rt>" + base +
              "<rt id=u>" + rt + "</rt></ruby><span id=z>Y</span></div>",
          kBase);
      Context cx(p, false);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
      std::vector<Rect> got;
      for (const char * id : {"#a", "#r", "#t", "#y", "#b", "#u", "#z"}) {
        got.push_back(l.at(p.el(id)));
      }
      if (want.empty()) {
        want = got;
        EXPECT_EQ(got[2].w, *rt ? 20 * 64 : 0);
      }
      EXPECT_EQ(got, want);
    }
  }
}

// A paragraph that goes on in another column is the one that began: an annotation there has its atomic inlines too.
TEST(Ruby, AnAtomicInlineInAnAnnotationInALaterColumn) {
  const std::string i = "<i style='display:inline-block;width:5px;height:5px'></i>";
  for (int before = 0; before < 4; before++) {
    for (int rows = 1; rows < 4; rows++) {
      std::string text;
      for (int k = 0; k < before; k++) {
        text += i;
      }
      for (int k = 0; k < rows; k++) {
        text += "XXXX ";
      }
      Page p("<div id=c style='columns:2;column-gap:0;column-fill:auto;width:160px;height:" + std::to_string(rows * 30 + 5) + "px;line-height:30px'>" + text +
              "<ruby id=r>XXX<rt id=t>p<i id=i style='display:inline-block;width:10px;height:5px'></i></rt></ruby></div>",
          kBase);
      Context cx(p, false);
      for (int again = 0; again < 2; again++) {
        SCOPED_TRACE(std::to_string(before) + " before, " + std::to_string(rows) + " rows, layout " + std::to_string(again));
        Laid l;
        ASSERT_NO_FATAL_FAILURE(lay(l, cx));
        const Rect at = l.at(p.el("#i")), rt = l.at(p.el("#t"));
        EXPECT_GE(rt.x, 80 * 64) << "it is in the second column";
        EXPECT_EQ(at.w, 10 * 64);
        EXPECT_EQ(at.h, 5 * 64);
        EXPECT_GE(at.x, rt.x);
        EXPECT_LE(at.x + at.w, rt.x + rt.w);
      }
    }
  }
}

// Floats round the bases of a ruby that have no text are met in the order of the tree, as its block container lays them
// out; and a ruby with no text and no annotation makes no line.
TEST(Ruby, FloatsAndBasesWithoutText) {
  const std::string f = "<u></u>";
  const std::string sheet = std::string(kBase) + " rb{display:ruby-base} u{float:left;width:10px;height:10px}";
  for (const char * open : {"<b>", "<rb>", "<b><i>"}) {
    const std::string close = std::string(open) == "<rb>" ? "</rb>" : std::string(open) == "<b>" ? "</b>" : "</i></b>";
    for (const char * rt : {"", "<rt></rt>", "<rt>p</rt>"}) {
      for (int where = 1; where < 16; where++) {
        const std::string body = std::string("<div id=a><ruby>") + (where & 1 ? f : "") + open + (where & 2 ? f : "") + close + (where & 4 ? f : "") + rt +
            (where & 8 ? f : "") + "</ruby></div>";
        SCOPED_TRACE(body);
        Page p(body, sheet);
        Context cx(p, false);
        Laid l;
        ASSERT_NO_FATAL_FAILURE(lay(l, cx));
        EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
      }
    }
  }
  for (const char * empty : {"<b></b>", "<b><i></i></b><b></b>"}) {
    Page p(std::string("<div id=a><ruby>") + empty + "</ruby></div>", kBase);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).h, 0) << empty;
  }
}

// Whatever two things are in a ruby, or in an annotation as a ruby nested in it, they are laid out: bases and annotations
// without text have objects put among the rest, which moves what is after them and nothing before.
TEST(Ruby, EveryPairOfThingsInARubyAndInAnAnnotation) {
  const char * const things[] = {"", "<rt></rt>", "<rt>p</rt>", "<rtc><rt></rt><rt></rt></rtc>", "<rtc>p</rtc>", "<rtc><rt>p</rt><rt></rt></rtc>",
      "<b></b>", "X", "<rb></rb>", "<rb><i style='position:absolute'></i></rb>", "<rb>X</rb>", " ", "<i style='display:inline-block;width:5px'></i>",
      "<ruby><rt></rt></ruby>"};
  const std::string sheet = std::string(kBase) + " rb{display:ruby-base} rtc{display:ruby-text-container}";
  for (const char * outer : {"rt", "ruby"}) {
    for (const char * a : things) {
      for (const char * b : things) {
        const std::string body = std::string("<div>Y<") + outer + ">" + a + b + "</" + outer + "><span id=y>Y</span></div>";
        SCOPED_TRACE(body);
        Page p(body, sheet);
        Context cx(p, false);
        Laid l;
        ASSERT_NO_FATAL_FAILURE(lay(l, cx));
        EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
        EXPECT_EQ(l.at(p.el("#y")).w, 20 * 64);
      }
    }
  }
}

// An annotation of font size 0 (`rt { font-size: 0 }`) takes no room of its own, so its base stands as it does alone.
TEST(Ruby, AnAnnotationOfFontSizeZero) {
  Page p("<div id=a>Y<ruby>XX<rt id=t style='font-size:0'>pppppp</rt></ruby><span id=y>Y</span></div>", kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#y")), R(60, 0, 20, 20));
  EXPECT_EQ(l.at(p.el("#t")).h, 0);
}

// What its content takes all the same it takes: its letter-spacing widens the pair past the base, and a child of a size
// of its own gives it that width and a line of its own over the base.
TEST(Ruby, AnAnnotationOfFontSizeZeroWhoseContentTakesRoom) {
  {
    Page p("<div id=a><ruby>X<rt id=t style='font-size:0;letter-spacing:5px'>XXXXXXXXXX</rt></ruby><span id=y>Y</span></div>",
        kBase);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#t")).w, px(50));
    EXPECT_EQ(l.at(p.el("#y")), R(50, 0, 20, 20));
  }
  Page p("<div id=a><ruby style='ruby-overhang:none'>X<rt id=t style='font-size:0'><span style='font-size:10px'>XXXX</span>"
         "</rt></ruby><span id=y>Y</span></div>",
      kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#t")).w, px(40));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30));
  EXPECT_EQ(l.at(p.el("#y")), R(40, 10, 20, 20));
}

// `ruby-overhang: spaces` hangs over the spaces beside the ruby, which `auto` never does, and over no letter.
TEST(Ruby, OverhangSpacesHangsOverSpacesOnly) {
  const struct {
    const char * space, * value;
    double y;
  } cases[] = {{" ", "auto", 140}, {" ", "spaces", 100}, {" ", "none", 100}, {"&nbsp;", "spaces", 100}, {"X", "spaces", 140}};
  for (const auto & k : cases) {
    SCOPED_TRACE(std::string(k.space) + k.value);
    Page p(std::string("<div>Y") + k.space + "<ruby style='ruby-overhang:" + k.value + "'>X<rt id=t>pppppppp</rt></ruby>" + k.space
            + "<span id=y>Y</span></div>",
        kBase);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#t")), R(k.y == 140 ? 40 : 20, 0, 80, 10));
    EXPECT_EQ(l.at(p.el("#y")), R(k.y, 10, 20, 20));
  }
}

TEST(Ruby, VerticalText) {
  Page p("<div id=a>Y<ruby id=r>XX<rt id=t>pp</rt></ruby>Y</div>"
         "<div id=b>Y<ruby id=r2 style='ruby-position:under'>XX<rt id=t2>pp</rt></ruby>Y</div>"
         "<div id=c>Y<ruby id=r3 style='ruby-position:inter-character'>XX<rt id=t3>pp</rt></ruby>Y</div>",
      std::string(kBase) + "div{writing-mode:vertical-rl;height:100px}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(0, 20, 20, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 20, 10, 40));
  EXPECT_EQ(l.at(p.el("#r2")), R(10, 120, 20, 40));
  EXPECT_EQ(l.at(p.el("#t2")), R(0, 120, 10, 40));
  EXPECT_EQ(l.at(p.el("#r3")), R(0, 220, 20, 40));
  EXPECT_EQ(l.at(p.el("#t3")), R(20, 220, 10, 40));
}

// CSS Ruby 1, 2.1: floats "are trapped by the ruby container's containing block, not any of the ruby box types": one in a base
// or an annotation goes to the edge of the block container and shortens the line, and the ruby is made of the rest. The float of
// an annotation comes after the base it is over: one as wide as the block goes below the line, and one with room beside it
// is placed in document order after a float of the base. A floated annotation annotates nothing.
TEST(Ruby, AFloatInARubyIsTheBlockContainers) {
  Page p("<div id=a>YY<ruby id=ra>X<i id=fa></i>X<rt id=ta>p</rt></ruby></div>"
         "<div id=b>YY<ruby id=rb>XX<rt id=tb>p<i id=fb></i></rt></ruby></div>"
         "<div id=c><ruby id=rc>XX<rt>p<i id=fc style='width:100px'></i></rt></ruby></div>"
         "<div id=d><ruby id=rd>X<i id=fd></i>X<rt>p<i id=fe style='width:20px'></i></rt></ruby></div>"
         "<div id=e><ruby id=re>XX<rt id=te style='float:right'>pp</rt></ruby></div>"
         "<div id=f style='width:160px'><ruby>XX<rt>p<i id=ff style='width:60px'></i></rt><rb><span style='padding-left:70px'></span>X</rb>"
         "<rt>p</rt></ruby></div>",
      std::string(kBase) + "#a,#b,#c,#d,#e,#f{width:120px;display:flow-root}i{float:left;width:30px;height:10px}", false, true);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const auto at = [&](const char * id, const char * in) {
    const Rect r = l.at(p.el(id)), o = l.at(p.el(in));
    return std::vector<int64_t>{r.x - o.x, r.y - o.y, r.w};
  };
  using V = std::vector<int64_t>;
  EXPECT_EQ(at("#fa", "#a"), (V{0, 0, px(30)}));
  EXPECT_EQ(at("#ra", "#a")[0], px(70));
  EXPECT_EQ(at("#ra", "#a")[2], px(40));
  EXPECT_EQ(at("#ta", "#a")[1], 0);
  EXPECT_EQ(at("#fb", "#b"), (V{0, 0, px(30)}));
  EXPECT_EQ(at("#rb", "#b"), at("#ra", "#a"));
  EXPECT_EQ(at("#rc", "#c")[0], 0);
  EXPECT_EQ(at("#fc", "#c"), (V{0, at("#rc", "#c")[1] + px(20), px(100)}));
  EXPECT_EQ(at("#fd", "#d"), (V{0, 0, px(30)}));
  EXPECT_EQ(at("#fe", "#d"), (V{px(30), 0, px(20)}));
  EXPECT_EQ(at("#rd", "#d")[0], px(50));
  EXPECT_EQ(at("#te", "#e")[0] + at("#te", "#e")[2], px(120));
  EXPECT_EQ(at("#re", "#e"), (V{0, 0, px(40)}));
  // What the next base begins with comes after the float: 40px of the line are taken where it is met, not 110.
  EXPECT_EQ(at("#ff", "#f"), (V{0, 0, px(60)}));
}

// The ruby of a principal box begins with its first child in flow: one that is absolutely positioned or floats before it, a block
// there as an inline, is no part of it (CSS Ruby 1, 2.1, 2.1.2).
TEST(Ruby, AFloatBeforeABlockRubysContent) {
  for (const char * first : {"<i id=f></i>", "<div id=f></div>"}) {
    for (const char * display : {"block ruby", "ruby;float:left"}) {
      Page p(std::string("<div id=a>") + first + "XX<rt id=t>p</rt></div>",
          std::string(kBase) + "#a{width:120px;display:" + display + "}#f{float:left;width:30px;height:10px}", false, true);
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_EQ(l.at(p.el("#f")).x, l.at(p.el("#a")).x) << first << display;
      EXPECT_GE(l.at(p.el("#t")).x, l.at(p.el("#f")).x + px(30)) << first << display;
      Page q(std::string("<div id=a>") + first + "XX<rt id=t>p</rt></div>",
          std::string(kBase) + "#a{width:120px;display:" + display + "}#f{position:absolute;width:30px;height:10px}", false, true);
      Context cq(q);
      Laid lq;
      ASSERT_NO_FATAL_FAILURE(lay(lq, cq));
      EXPECT_LT(lq.at(q.el("#t")).x, lq.at(q.el("#a")).x + px(30)) << first << display;
    }
  }
}

// A negative margin of an annotation takes no more of its side than its line has there, as in both browsers under it and Chromium
// over it; a larger one than its thickness was an error. 10px Ahem is 8px over its baseline and 2px under it.
TEST(Ruby, ANegativeMarginTakesNoMoreThanItsSideOfTheAnnotation) {
  struct Case { const char * css; double top; };
  for (const Case & k : {Case{"", 10}, Case{"margin-bottom:-1px", 9}, Case{"margin-bottom:-4px", 8}, Case{"margin-bottom:-30px", 8},
           Case{"margin-top:-4px", 6}, Case{"margin-top:-30px", 2}, Case{"margin:-30px 0", 0}}) {
    SCOPED_TRACE(k.css);
    Page p(std::string("<div id=a>X<ruby id=r>XX<rt style='") + k.css + "'>X</rt></ruby></div>",
        std::string(kBase) + "#a{font:20px/1 Ahem}rt{font-size:10px}", false, true);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#r")).y - l.at(p.el("#a")).y, px(k.top));
  }
}

// Under `ruby-merge: merge` nothing is hidden (CSS Ruby 1, 2.4), an annotation with nothing to merge with included, and
// it is aligned by its container's ruby-align, not its own (3.1.1): "X" over "X" is shown, the line growing by its 10px
// track, and a lone annotation that asks for `start` over a container that centers it stands centered.
TEST(Ruby, ALoneAnnotationUnderMergeIsShownAndAlignedByItsContainer) {
  Page p("<div id=a>Y<ruby id=r style='ruby-merge:merge'><rb>X</rb><rt id=t>X</rt></ruby>Y</div>"
         "<div id=b>Y<ruby style='ruby-merge:merge;ruby-align:center'><rb>XXXX</rb><rt style='ruby-align:start'><span id=u>p</span></rt>"
         "</ruby>Y</div>"
         "<div id=c>Y<ruby>XXXX<rt>p<ruby style='ruby-merge:merge'><rb>q</rb><rt id=v>q</rt></ruby></rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#b")).h, px(30));
  EXPECT_EQ(l.at(p.el("#u")), R(55, 30, 10, 10));
  EXPECT_GT(l.at(p.el("#v")).w, 0);
}

// An annotation spanning both bases, alone in its level under `merge`: one whose text is its bases' is shown (the line
// growing by its track), and a longer one still shares what it is longer by between its columns, as under `separate`.
TEST(Ruby, ALoneSpanningAnnotationUnderMerge) {
  for (const char * text : {"XY", "pppppppppp"}) {
    Rect at[2][3];
    int k = 0;
    for (const char * merge : {"separate", "merge"}) {
      Page p(std::string("<div id=a>Y<ruby id=r><rb id=b1>X</rb><rb id=b2>Y</rb><rtc id=c>") + text + "</rtc></ruby>Y</div>",
          std::string(kBase) + "ruby{ruby-align:start;ruby-merge:" + merge + "}", false, true);
      Context cx(p, false);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
      at[k][0] = l.at(p.el("#a"));
      at[k][1] = l.at(p.el("#b2"));
      at[k][2] = l.at(p.el("#c"));
      k++;
    }
    if (std::string(text) == "XY") {
      EXPECT_EQ(at[1][0].h, px(30));
      EXPECT_EQ(at[0][0].h, px(20));
    }
    else {
      for (int i = 0; i < 3; i++) {
        EXPECT_EQ(at[1][i], at[0][i]) << i;
      }
    }
  }
}

// A merged annotation whose text cannot be divided where a forced break divides a base stays with that base's first
// piece, and each later one goes to its base's line (CSS Ruby 1, "Breaking Within Bases").
TEST(Ruby, AForcedBreakInABaseOfAMergedAnnotation) {
  Page p("<div id=a>Y<ruby style='ruby-merge:merge'><rb id=b1>XXXX<br>X</rb><rb id=b2>X</rb><rt id=t1>ppp</rt>"
         "<rt id=t2>p</rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  // Over "XXXX" on the first line, "ppp", centered on it; on the second, "p" over the two "X".
  EXPECT_EQ(l.rects[p.el("#t1")][0], R(45, 0, 30, 10));
  EXPECT_EQ(l.rects[p.el("#t2")][0], R(15, 30, 10, 10));
}

// A ruby column is as wide as its base's margin box (CSS Ruby 1, 3.1.1): the margins, borders and padding of a base and
// of the inline boxes in it are part of it, a wider annotation spreading the base less by them and a narrower one set
// over them too. A nested ruby's annotations stand against its bases' boxes the same way. Block-axis edges move neither.
TEST(Ruby, ABasesEdgesArePartOfItsColumn) {
  const struct {
    const char * body;
    const char * style;
    Rect base, annotation, ruby;
  } cases[] = {
      {"<ruby id=r><rb id=b style='padding:0 5px'>X</rb><rt id=t>pppp</rt></ruby>", "ruby{ruby-overhang:spaces}",
          R(20, 10, 40, 20), R(20, 0, 40, 10), R(20, 10, 40, 20)},
      {"<ruby id=r><rb id=b style='margin:0 6px;border:solid 2px'>X</rb><rt id=t>p</rt></ruby>", "",
          R(26, 8, 24, 24), R(20, 0, 36, 10), R(20, 10, 36, 20)},
      {"<ruby id=r>X<span id=b style='padding:0 2px'>X</span><rt id=t>p</rt></ruby>", "",
          R(40, 10, 24, 20), R(20, 0, 44, 10), R(20, 10, 44, 20)},
      // The annotation hangs 5px over each neighbor, so the column is 70px.
      {"<ruby id=r><rb id=b style='padding:0 5px'>X</rb><rt id=t>pppppppp</rt></ruby>", "", R(20, 10, 70, 20),
          R(15, 0, 80, 10), R(20, 10, 70, 20)},
      {"<ruby id=r>XXXX<rt>p<ruby><rb id=b style='margin:3px 0'>p</rb><rt id=t>q</rt></ruby></rt></ruby>", "",
          R(60, 10, 10, 10), R(60, 0, 10, 10), R(20, 20, 80, 20)},
      {"<ruby id=r>XXXX<rt>p<ruby><rb id=b style='padding:0 4px'>p</rb><rt id=t>q</rt></ruby>p</rt></ruby>", "",
          R(51, 10, 18, 10), R(51, 0, 18, 10), R(20, 20, 80, 20)},
      // A nested ruby's column keeps out of the edges of the base it is in, where the ruby around it has a column of its
      // own over the same text.
      {"<ruby id=r><rb style='padding:0 10px'><ruby><rb id=b>X</rb><rt id=t>pp</rt></ruby></rb>"
       "<rt>pppppppppppppppp</rt></ruby>", "", R(25, 20, 140, 20), R(25, 10, 140, 10), R(20, 20, 150, 20)},
      {"<ruby id=r><ruby style='border-right:1px solid'><rb id=b>X</rb><rt id=t>p</rt></ruby><rt>pp</rt></ruby>", "",
          R(20, 20, 20, 20), R(20, 10, 20, 10), R(20, 20, 21, 20)},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div>Y") + k.body + "Y</div>", std::string(kBase) + k.style, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#b")), k.base) << k.body;
    EXPECT_EQ(l.at(p.el("#t")), k.annotation) << k.body;
    EXPECT_EQ(l.at(p.el("#r")), k.ruby) << k.body;
  }
}

// Under space-around and space-between an annotation narrower than its column is spread at its own `text-justify`'s
// justification opportunities (`ruby` has none between Latin words), and centered where there are
// none (CSS Ruby 1, 4.3; CSS Text 4). "pp p", 40px, in a 120px column.
TEST(Ruby, AnAnnotationIsSpreadByItsOwnTextJustify) {
  const std::pair<const char *, std::pair<int, int>> cases[] = {
      {"ruby", {50, 70}}, {"none", {50, 70}}, {"inter-word", {10, 110}},
      {"no-compress", {10, 110}}, // beside no value it is `auto`, which spreads Latin at its spaces
      {"inter-character", {2347, 7040}}, // every gap, in 1/64 px
  };
  for (const auto & [value, at] : cases) {
    Page p("<div><ruby>XXXXXX<rt>p<span id=s>p</span> <span id=u>p</span></rt></ruby></div>",
        std::string(kBase) + "ruby{ruby-align:space-between} rt{text-justify:" + value + "}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << value << ": " << all(cx);
    bool fine = std::string(value) == "inter-character";
    EXPECT_EQ(l.at(p.el("#s")).x, fine ? at.first : at.first * 64) << value;
    EXPECT_EQ(l.at(p.el("#u")).x, fine ? at.second : at.second * 64) << value;
  }
  /* With no value of its own it is `auto`, which spreads Latin at its spaces, as browsers do. */
  Page plain("<div><ruby>XXXXXX<rt>p<span id=s>p</span> <span id=u>p</span></rt></ruby></div>",
      std::string(kPlain) + "ruby{ruby-align:space-between}", false, true);
  Context cx(plain, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(plain.el("#s")).x, px(10));
  EXPECT_EQ(l.at(plain.el("#u")).x, px(110));
}

// A merging level (CSS Ruby 1, 4.2): its annotations set as one text over their bases, each in its own boxes and styles,
// across the white space between the bases, whose inter-annotation white space is in the text; merged, aligned and
// justified as their container is (css-ruby-1 3.1.1), and under `merge` nothing hidden.
TEST(Ruby, MergingLevels) {
  const struct {
    const char * body;
    const char * style;
    Rect first, second;
  } cases[] = {
      // The space between the annotations is the container's to justify at, by its `text-justify` (the initial `auto`;
      // `ruby` would be rt's only where an author set it).
      {"<ruby style='ruby-merge:merge'><rb>XX</rb> <rb>XX</rb><rt id=a>p</rt> <rt id=b>p</rt></ruby>", "",
          R(17.5, 0, 10, 10), R(72.5, 0, 10, 10)},
      {"<ruby style='ruby-merge:merge;text-justify:none'><rb>XX</rb> <rb>XX</rb><rt id=a>p</rt> <rt id=b>p</rt></ruby>",
          "", R(35, 0, 10, 10), R(55, 0, 10, 10)},
      // White space between the bases with none between the annotations pairs with an anonymous empty one (2.3.2), a
      // column of the merged annotation's: the same as with both.
      {"<ruby style='ruby-merge:merge'><rb id=a>X</rb> <rb id=b>X</rb><rt>pppppppp</rt><rt>p</rt></ruby>", "",
          R(0, 10, 30, 20), R(60, 10, 30, 20)},
      // Each in its own font and spacing, about the track's baseline.
      {"<ruby style='ruby-merge:merge'><rb>XX</rb><rb>XX</rb><rt id=a>p</rt><rt id=b>p</rt></ruby>",
          "#b{font-size:20px;letter-spacing:2px}", R(24, 8, 10, 10), R(34, 0, 22, 20)},
      {"<ruby style='ruby-merge:merge;ruby-align:start'><rb>XXXX</rb><rb>XXXX</rb><rt id=a>p</rt><rt id=b>p</rt></ruby>",
          "rt{ruby-align:center}", R(0, 0, 10, 10), R(10, 0, 10, 10)},
      {"<ruby style='ruby-merge:merge'><rb>X</rb><rb>Y</rb><rt id=a>p</rt> <rt id=b>p</rt></ruby>", "", R(2.5, 0, 10, 10),
          R(27.5, 0, 10, 10)},
      // `visibility: collapse` hides nothing under merge.
      {"<ruby style='ruby-merge:merge'><rb>X</rb><rb>Y</rb><rt id=a>p</rt><rt id=b>p</rt></ruby>",
          "#a{visibility:collapse}", R(10, 0, 10, 10), R(20, 0, 10, 10)},
      {"<ruby style='ruby-merge:auto'><rb>X</rb> <rb>X</rb><rt id=a>pp</rt> <rt id=b>pppppp</rt></ruby>", "",
          R(0, 0, 20, 10), R(30, 0, 60, 10)},
      // The anonymous empty one is no annotation to differ from the level's others in how it is set.
      {"<ruby style='ruby-merge:auto'><rb>X</rb> <rb>X</rb><rt id=a>pp</rt><rt id=b>pppppp</rt></ruby>", "",
          R(0, 0, 20, 10), R(20, 0, 60, 10)},
      // Under merge an annotation whose text is its base's is no more hidden than any other.
      {"<ruby style='ruby-merge:merge'><rb>X</rb><rb>Y</rb><rt id=a>X</rt><rt id=b>pp</rt></ruby>", "",
          R(5, 0, 10, 10), R(15, 0, 20, 10)},
      // Merged by `auto`, whatever each asks for itself: the container's `ruby-align` places the run.
      {"<ruby style='ruby-merge:auto;ruby-align:start'><rb>X</rb><rb>X</rb><rt id=a style='ruby-align:center'>p</rt>"
       "<rt id=b style='text-justify:inter-word'>pppppp</rt></ruby>", "", R(0, 0, 10, 10), R(10, 0, 60, 10)},
      // A level holding emphasis marks or nested rubies merges as any other.
      {"<ruby style='ruby-merge:merge'><rb>X</rb><rb>X</rb><rt id=a>pp</rt><rt id=b style='text-emphasis:dot'>pp</rt></ruby>",
          "", R(0, 5, 20, 10), R(20, 5, 20, 10)},
      {"<ruby style='ruby-merge:merge'><rb>XXXX</rb><rb>XXXX</rb><rt id=a>p</rt>"
       "<rt><ruby><rb id=b>p</rb><rt>q</rt></ruby>p</rt></ruby>", "", R(65, 10, 10, 10), R(75, 10, 10, 10)},
      {"<ruby style='ruby-merge:merge'><rb>XXXX</rb><rb>XXXX</rb><rt><ruby><rb>p</rb><rt id=a>q</rt></ruby></rt>"
       "<rt><ruby><rb>p</rb><rt id=b>qqq</rt></ruby>p</rt></ruby>", "", R(57.5, 0, 10, 10), R(67.5, 0, 30, 10)},
      // A nested ruby's merging level, its bases' boxes spanning their own columns.
      {"<ruby>XXXXXXXXXXXX<rt>p<ruby style='ruby-merge:merge'><rb>pp</rb> <rb>pp</rb><rt id=a>q</rt> <rt id=b>q</rt>"
       "</ruby></rt></ruby>", "", R(110, 0, 10, 10), R(130, 0, 10, 10)},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div>") + k.body + "</div>", std::string(kBase) + k.style, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), k.first) << k.body;
    EXPECT_EQ(l.at(p.el("#b")), k.second) << k.body;
  }
}

// An annotation over more than one base has a column for each, and for the white space between them, and what it is
// longer than them by is shared equally among the columns, each placed by its own ruby-align (CSS Ruby 1, "Column
// sizing").
TEST(Ruby, SpanningAnnotationsShareTheirRoomByColumn) {
  const struct {
    const char * body;
    const char * style;
    Rect first, second;
  } cases[] = {
      {"<ruby style='ruby-overhang:spaces'><rb id=a>X</rb><rb id=b style='ruby-align:start'>X</rb>"
       "<rtc style='display:ruby-text-container'>pppppppppp</rtc></ruby>", "", R(0, 10, 50, 20), R(50, 10, 50, 20)},
      {"<ruby><rb id=a>XXX</rb><rb id=b>X</rb><rtc style='display:ruby-text-container'>pppppppppppp</rtc></ruby>", "",
          R(0, 10, 80, 20), R(80, 10, 40, 20)},
      {"<ruby><rb id=a>X</rb> <rb id=b>X</rb><rtc style='display:ruby-text-container'>pppppppppppp</rtc></ruby>", "",
          R(0, 10, 40, 20), R(80, 10, 40, 20)},
      {"<ruby>XXXXXXXXXXXX<rt>p<ruby><rb id=a>p</rb><rb id=b style='ruby-align:start'>p</rb>"
       "<rtc style='display:ruby-text-container'>qqqqqqqq</rtc></ruby></rt></ruby>", "",
          R(103.75, 5, 20, 10), R(123.75, 5, 20, 10)},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div>") + k.body + "</div>", std::string(kBase) + k.style, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), k.first) << k.body;
    EXPECT_EQ(l.at(p.el("#b")), k.second) << k.body;
  }
}

// A ruby box whose writing mode is not its line's is laid out in its line's writing mode: CSS Writing Modes 4, 3.2 makes
// a ruby container no inline-block (its display is `ruby`, its inner display type `ruby`), and CSS Ruby 1, 2.1.1 puts its
// contents in "the same inline formatting context that contains the ruby container". Each is laid out as the same ruby
// with no `writing-mode`: the 40px base and the 20px annotation over it in the line. A block ruby's principal box is a
// block container, which 3.2 makes a formatting context of its own in its own writing mode: its line, and its ruby, are
// vertical, as in a vertical block.
TEST(Ruby, AnotherWritingModeIsTheLines) {
  const char * cases[] = {
      "<ruby id=r>XX<rt id=t style='writing-mode:vertical-rl'>pp</rt></ruby>",
      "<ruby id=r><rb style='writing-mode:vertical-lr'>XX</rb><rt id=t>pp</rt></ruby>",
      "<ruby id=r style='writing-mode:vertical-rl'>XX<rt id=t>pp</rt></ruby>",
      "<ruby id=r style='writing-mode:sideways-lr'>XX<rt id=t>pp</rt></ruby>",
      "<ruby id=r>XX<rtc style='writing-mode:vertical-rl'><rt id=t>pp</rt></rtc></ruby>",
  };
  for (const char * body : cases) {
    Page p(std::string("<div id=a>Y") + body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30)) << body;
    EXPECT_EQ(l.at(p.el("#r")), R(20, 10, 40, 20)) << body;
    EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 10)) << body;
  }
  {
    Page p("<div id=a style='display:block ruby;writing-mode:vertical-rl;height:100px'>XX<rt id=t>pp</rt></div><div id=b>Y</div>",
        kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 30, 100));
    EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 10, 40));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 100, 1280, 20));
  }
}

// A ruby whose outer display type is not inline "generates two boxes: a principal box of the required outer display
// type type, and an inline-level ruby container. All properties specified on the element apply to the principal box
// (and if inheritable, inherit to the ruby container box)" (CSS Ruby 1, 2.1.2). A block ruby is a block box with its
// margin, border, padding and width, whose one line holds the ruby: the annotation over its base as in an inline ruby,
// the line grown by it, `text-align` placing it; Firefox lays it out so. A floated or positioned ruby computes to
// `block ruby`. A run-in ruby is a run-in that holds the ruby, here run into the block after it.
TEST(Ruby, ABlockRuby) {
  {
    Page p("<div id=a style='display:block ruby;margin:5px;border:2px solid;padding:3px;width:200px;text-align:center'>"
           "XX<rt id=t>pp</rt></div><div id=b>Y</div>"
           "<div id=c><ruby id=r style='text-align:center'>XX<rt id=u>pp</rt></ruby></div>",
        kBase);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(5, 5, 210, 40));
    EXPECT_EQ(l.at(p.el("#t")), R(90, 10, 40, 10));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 50, 1280, 20));
    // As the same ruby inline in a block: the annotation over its base, the line grown by it.
    EXPECT_EQ(l.at(p.el("#c")), R(0, 70, 1280, 30));
    EXPECT_EQ(l.at(p.el("#u")), R(0, 70, 40, 10));
  }
  {
    // Text and boxes around a base pair as in a ruby container: one anonymous base before the annotation.
    Page p("<div id=a style='display:block ruby'>X<span id=s>X</span><rt id=t>pppp</rt></div>", kBase);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30));
    EXPECT_EQ(l.at(p.el("#s")), R(20, 10, 20, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 0, 40, 10));
  }
  {
    Page p("<div id=a><span id=r style='display:run-in ruby'>XX<rt id=t>pp</rt></span><div id=d>Y<span id=y>Y</span></div></div>",
        kBase);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#d")), R(0, 0, 1280, 30));
    EXPECT_EQ(l.at(p.el("#r")), R(0, 10, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 0, 40, 10));
    EXPECT_EQ(l.at(p.el("#y")), R(60, 10, 20, 20));
  }
}

// A ::first-letter whose letter is in a ruby base is an inline box in the base (CSS Pseudo 4, 3.1: "the first letter of
// the first formatted line"; a ruby base holds inline content), laid out with the ruby as any inline box there is: the
// 40px base, the 20px annotation centered over it. One in a larger font reaches past its base's content area, and the
// annotation stands on it (Ruby.ContentPastABaseOrAnAnnotationGrowsTheirs).
TEST(Ruby, AFirstLetterInsideIsLaidOut) {
  {
    Page p("<div>Y<ruby id=r>XX<rt id=t>pp</rt></ruby>Y</div>", std::string(kBase) + "div::first-letter{color:red}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#r")), R(20, 10, 40, 20));
    EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 10)); // its box spans the column
  }
  Page p("<div><ruby id=r>XX<rt id=t>pp</rt></ruby>Y</div>", std::string(kBase) + "div::first-letter{font-size:40px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t")), R(0, 0, 60, 10));
}

// CSS Ruby 1, 2.2: "Convert all forced line breaks inside ruby annotations (regardless of 'white-space' value) as defined
// for collapsible segment breaks" (CSS Text 3, 4.1.2 and 4.1.3). A br, a segment break the annotation's white space
// collapses and one it keeps are each one space between two letters, the collapsible spaces around it go, and an
// annotation whose white space is kept keeps its spaces.
TEST(Ruby, ForcedBreaksInAnAnnotationAreSegmentBreaks) {
  Page p("<div id=a>Y<ruby>X<rt id=t1>pp<br>pp</rt></ruby>Y</div>"
         "<div>Y<ruby>X<rt id=t2>pp\npp</rt></ruby>Y</div>"
         "<div>Y<ruby>X<rt id=t3>pp <br> pp</rt></ruby>Y</div>"
         "<div style='white-space:pre'>Y<ruby>X<rt id=t4 style='white-space:pre'>p  p</rt></ruby>Y</div>"
         "<div style='white-space:pre'>Y<ruby>X<rt id=t5 style='white-space:pre'>pp\npp</rt></ruby>Y</div>"
         "<div style='white-space:pre-line'>Y<ruby>X<rt id=t6 style='white-space:pre-line'>pp \n\n pp<br></rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  for (const char * id : {"#t1", "#t2", "#t3", "#t5", "#t6"}) {
    EXPECT_EQ(l.at(p.el(id)).w, 50 * 64) << id;
  }
  EXPECT_EQ(l.at(p.el("#t4")).w, 40 * 64);
}

// The segment break of an annotation is removed, not made a space, between two ideographic characters and beside a zero
// width space where its white space collapses, as layout-inline removes one in a paragraph; where it is kept (a forced
// line break, converted), beside
// a zero width space and between two East Asian wide characters neither of them Hangul (CSS Text 3, 4.1.3 leaves the
// rule to the UA; this is the one CSS Text 4 drafted, as the block overflow ellipsis has it); under `discard` every space and break goes; under `preserve-breaks` the
// spaces beside a break go with it; one at the start or end is removed; a run of them is one. Each annotation is
// measured against the text it should be.
TEST(Ruby, ASegmentBreakBesideEastAsianTextOrAZeroWidthSpaceIsRemoved) {
  const char * const a = "\xE3\x81\x82", * const han = "\xED\x95\x9C";
  auto div = [](const char * id, const std::string & text, const char * style = "") {
    return std::string("<div style='") + style + "'>Y<ruby>X<rt id=" + id + " style='" + style + "'>" + text + "</rt></ruby>Y</div>";
  };
  Page p(div("t1", std::string(a) + "\n" + a) + div("r1", std::string(a) + a) + div("t2", "p\xE2\x80\x8B\np", "white-space-collapse:preserve-breaks") +
             div("r2", "p\xE2\x80\x8Bp") + div("t3", std::string(han) + "\n" + han) + div("r3", std::string(han) + " " + han) +
             div("t4", std::string(a) + "<br>p") + div("r4", std::string(a) + " p") +
             div("t5", "p p\npp", "white-space-collapse:discard") + div("r5", "pppp") +
             div("t6", std::string(a) + " \n " + a, "white-space-collapse:preserve-breaks") + div("r6", std::string(a) + a) +
             div("t7", "\npp<br>", "white-space-collapse:preserve") + div("r7", "pp") +
             div("t8", "p \n\n p", "white-space-collapse:preserve") + div("r8", "p   p", "white-space-collapse:preserve") +
             div("t9", std::string(han) + "\n" + han, "white-space-collapse:preserve-breaks") + div("r9", std::string(han) + " " + han) +
             div("t10", "p\xE2\x80\x8B\np") + div("r10", "p\xE2\x80\x8Bp") +
             // An annotation in `collapse` under a block in `preserve-breaks`, and the other way round
             // (Ruby.AnAnnotationsPreserveBreaksIsItsBlocksCollapse): the spaces beside the break go with it.
             "<div style='white-space-collapse:preserve-breaks'>Y<ruby>X<rt id=t11 style='white-space-collapse:collapse'>" + a +
             " \n " + a + "</rt></ruby>Y</div>" + div("r11", std::string(a) + a) +
             "<div>Y<ruby>X<rt id=t12 style='white-space-collapse:preserve-breaks'>" + a + " \n " + a + "</rt></ruby>Y</div>" +
             div("r12", std::string(a) + a),
      std::string(kBase) + "ruby{ruby-align:center}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  for (int i = 1; i <= 12; i++) {
    std::string t = "#t" + std::to_string(i), r = "#r" + std::to_string(i);
    EXPECT_EQ(l.at(p.el(t.c_str())).w, l.at(p.el(r.c_str())).w) << t;
  }
}

// Nine annotation levels, each an annotation container over the one base: each is laid out (CSS Ruby 1, 2.3 sets no
// limit); under `ruby-position: over` the first is over the base and each later one over the one before it.
TEST(Ruby, MoreThanEightLevels) {
  std::string body = "<div>Y<ruby id=r>X";
  for (int i = 0; i < 9; i++) {
    body += "<i id=c" + std::to_string(i) + "><rt>p</rt></i>";
  }
  body += "</ruby>Y</div>";
  Page p(body, std::string(kBase) + "i{display:ruby-text-container} ruby{ruby-position:over}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  for (int i = 0; i < 9; i++) {
    EXPECT_EQ(l.at(p.el(("#c" + std::to_string(i)).c_str())).h, 10 * 64) << i;
    if (i) {
      EXPECT_EQ(l.at(p.el(("#c" + std::to_string(i)).c_str())).y + 10 * 64, l.at(p.el(("#c" + std::to_string(i - 1)).c_str())).y) << i;
    }
  }
}

// White space is each box's own (CSS Text 3, 4.1.1), and an anonymous ruby box's is its parent's (CSS Ruby 1, 2.2: it
// inherits it): an anonymous base in a ruby collapses "X  Y" to 60px. A `display: contents` element whose white space
// is its own holds the anonymous boxes made inside it (CSS Display 3, 2.7: its children are its parent's for box
// generation, their text its own): the anonymous ruby round a base and an annotation inside one that preserves spaces,
// the two spaces after it kept (Z at 80px); and its preserved "X  " base inside a ruby, 60px beside Z's 20px column.
TEST(Ruby, AnonymousBoxesTakeTheWhiteSpaceTheyAreIn) {
  Page p("<div>Y<ruby id=r6>X  Y<rt>p</rt></ruby></div>"
         "<div>Y<span style='display:contents;white-space-collapse:preserve'><rb>X</rb><rt>p</rt>  <span id=z>Z</span></span>"
         "</div><div>Y<ruby id=r8><span style='display:contents;white-space-collapse:preserve'>X  <rt>p</rt>Z<rt>q</rt></span>"
         "</ruby></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r6")).w, px(60));
  EXPECT_EQ(l.at(p.el("#z")).x, px(80));
  EXPECT_EQ(l.at(p.el("#r8")).w, px(80));
}

// CSS Ruby 1, 2.2 step 1: an in-flow block inside a ruby box is inlinified, at any depth through inline boxes and
// `display: contents` (CSS Display 3, 2.7), as markup computes: an inline-block in its base, the ruby laid out.
TEST(Ruby, ABlockInsideIsInlinified) {
  const char * bodies[] = {
      "<ruby id=r>X<div id=k>X</div><rt id=t>pppppp</rt></ruby>",
      "<ruby id=r>X<span><div id=k>X</div></span><rt id=t>pppppp</rt></ruby>",
      "<ruby id=r>X<span style='display:contents'><div id=k>X</div></span><rt id=t>pppppp</rt></ruby>",
      "<ruby id=r><rb>X<div id=k>X</div></rb><rt id=t>pppppp</rt></ruby>",
  };
  for (const char * body : bodies) {
    Page p(std::string("<div>Y") + body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << all(cx);
    // The annotation hangs 5 px over each Y (5.1).
    EXPECT_EQ(l.at(p.el("#k")), R(45, 10, 20, 20)) << body;
    EXPECT_EQ(l.at(p.el("#t")), R(15, 0, 60, 10)) << body;
  }
}

// Every ruby property's value layout builds is taken without a refusal: `ruby-overhang` either way, `ruby-merge: merge`
// and `auto` over one annotation, and the four ruby-align values.
TEST(Ruby, BuiltValuesAreNotRefused) {
  const char * styles[] = {
      "ruby{ruby-overhang:none}",
      "ruby{ruby-overhang:auto}",
      "ruby{ruby-align:start}",
      // A ruby container's own white space: its annotations' text-wrap-mode is not read (none is broken).
      "ruby{white-space:nowrap}",
      "ruby{ruby-merge:merge}",
      "ruby{ruby-merge:auto}",
      "ruby{ruby-align:center}",
      "ruby{ruby-align:space-between}",
      "ruby{ruby-align:space-around}",
      "ruby{ruby-position:under}",
      "ruby{ruby-position:alternate under}",
      "ruby{ruby-position:over}",
      // The UA sheet's text-justify, and one of no opportunity in this text, under the alignments that read it.
      "ruby{ruby-align:space-between} rt{text-justify:auto}",
      "ruby{ruby-align:space-around} rt{text-justify:inter-word}",
      "ruby{ruby-align:space-around} rt{text-justify:none}",
      "ruby{ruby-align:center} rt{text-justify:inter-character}",
      // A ruby box's own isolate in a paragraph that reorders nothing.
      "ruby, rt{unicode-bidi:isolate}",
      // Annotations past the 10px half-leading but within twice it (CSS Ruby 1, 3.6: the line does not grow).
      "div{line-height:40px} rt{font-size:15px}",
  };
  for (const char * s : styles) {
    Page p("<div>Y<ruby>XX<rt>pppppp</rt></ruby>Y</div>", std::string(kBase) + s, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << s << ": " << all(cx);
  }
}

namespace {

// The box a node generated, found through the fragments that carry it.
const GLAY_Box * box_of(const GLAY_Fragment * f, const void * node) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node) {
      return b;
    }
    if (const GLAY_Box * in = box_of(k, node)) {
      return in;
    }
  }
  return nullptr;
}

} // namespace

// A ruby plan that disagrees with itself or with its boxes is an internal error, never indexed: the plan's own check
// (which glay__ruby_plan() ends with and every reader of a plan begins with) and the inline layout's reader of a plan
// both refuse each inconsistency with GLAY_ERR_INTERNAL. The plan is built by hand over the boxes of a laid-out ruby,
// one base under one annotation, and then broken one way at a time.
TEST(Ruby, AnInconsistentPlanIsAnInternalError) {
  Page p("<div>Y<ruby>XX<rt>pp</rt></ruby>Y</div>", kBase);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_NE(l.result, nullptr);
  const GLAY_Box * ruby = box_of(glay_layout_result_fragment(l.result), p.el("ruby"));
  ASSERT_NE(ruby, nullptr);
  const GLAY_Box * text = glay_box_first_child(ruby);
  ASSERT_NE(text, nullptr);
  const GLAY_Box * rt = glay_box_next_sibling(text);
  ASSERT_NE(rt, nullptr);

  GLAY_RubyBase base{};
  base.kind = GLAY_RUBY_BASE_ANON;
  base.first = base.last = text;
  GLAY_RubyAnnotation ann{};
  ann.box = rt;
  ann.first = glay_box_first_child(rt);
  auto plan_of = [&](GLAY_RubyBase * b, GLAY_RubyAnnotation * a) {
    GLAY_RubyPlan plan{};
    plan.ruby = ruby;
    plan.first = text;
    plan.bases = b;
    plan.base_count = 1;
    plan.annotations = a;
    plan.annotation_count = 1;
    plan.segment_count = 1;
    return plan;
  };
  {
    GLAY_RubyBase b = base;
    GLAY_RubyAnnotation a = ann;
    GLAY_RubyPlan plan = plan_of(&b, &a);
    GLAY_Error e{};
    EXPECT_EQ(glay__ruby_plan_check(&plan, &e), GLAY_OK) << (e.message ? e.message : "");
  }
  const struct {
    const char * what;
    void (*breakit)(GLAY_RubyPlan &, GLAY_RubyBase &, GLAY_RubyAnnotation &, const GLAY_Box *);
  } cases[] = {
      {"an annotation past the last base", [](GLAY_RubyPlan &, GLAY_RubyBase &, GLAY_RubyAnnotation & a, const GLAY_Box *) {
         a.base_last = 1;
       }},
      {"an annotation whose bases run backwards", [](GLAY_RubyPlan & p, GLAY_RubyBase &, GLAY_RubyAnnotation & a, const GLAY_Box *) {
         p.base_count = 2; // the second base is held (bases[1] below)
         a.base_first = 1;
         a.base_last = 0;
       }},
      {"an annotation in a segment the plan does not hold",
          [](GLAY_RubyPlan &, GLAY_RubyBase &, GLAY_RubyAnnotation & a, const GLAY_Box *) { a.segment = 1; }},
      {"bases counted but not held", [](GLAY_RubyPlan & p, GLAY_RubyBase &, GLAY_RubyAnnotation &, const GLAY_Box *) {
         p.bases = nullptr;
       }},
      {"annotations counted but not held", [](GLAY_RubyPlan & p, GLAY_RubyBase &, GLAY_RubyAnnotation &, const GLAY_Box *) {
         p.annotations = nullptr;
       }},
      {"no container and no first box", [](GLAY_RubyPlan & p, GLAY_RubyBase &, GLAY_RubyAnnotation &, const GLAY_Box *) {
         p.ruby = nullptr;
         p.first = nullptr;
       }},
      {"an anonymous ruby whose run does not reach its last box",
          [](GLAY_RubyPlan & p, GLAY_RubyBase &, GLAY_RubyAnnotation &, const GLAY_Box * r) {
            p.ruby = nullptr;
            p.last = r;
          }},
      {"a base box with no box", [](GLAY_RubyPlan &, GLAY_RubyBase & b, GLAY_RubyAnnotation &, const GLAY_Box *) {
         b.kind = GLAY_RUBY_BASE_BOX;
         b.first = nullptr;
       }},
      {"an anonymous base whose run does not reach its last box",
          [](GLAY_RubyPlan &, GLAY_RubyBase & b, GLAY_RubyAnnotation &, const GLAY_Box * r) { b.last = r; }},
      {"white space with no run", [](GLAY_RubyPlan &, GLAY_RubyBase & b, GLAY_RubyAnnotation &, const GLAY_Box *) {
         b.kind = GLAY_RUBY_BASE_SPACE;
         b.last = nullptr;
       }},
      {"a base of no known kind", [](GLAY_RubyPlan &, GLAY_RubyBase & b, GLAY_RubyAnnotation &, const GLAY_Box *) {
         b.kind = (GLAY_RubyBaseKind)9;
       }},
      {"an anonymous annotation with no run", [](GLAY_RubyPlan &, GLAY_RubyBase &, GLAY_RubyAnnotation & a, const GLAY_Box *) {
         a.box = nullptr;
         a.last = nullptr;
       }},
  };
  for (const auto & k : cases) {
    GLAY_RubyBase bases[2] = {base, base};
    GLAY_RubyBase & b = bases[0];
    GLAY_RubyAnnotation a = ann;
    GLAY_RubyPlan plan = plan_of(bases, &a);
    k.breakit(plan, b, a, ruby);
    GLAY_Error e{};
    GLAY_Result checked = glay__ruby_plan_check(&plan, &e);
    EXPECT_EQ(checked, GLAY_ERR_INTERNAL) << k.what;
    EXPECT_NE(e.message, nullptr) << k.what;
    if (checked != GLAY_ERR_INTERNAL) {
      continue; // the reader below would index the inconsistency (with an environment it never reaches)
    }
    // The inline layout's reader refuses it before it reads anything of the plan or of its environment.
    GLAY_InlineEnv env{};
    GLAY_Error e2{};
    bool ok = true;
    EXPECT_EQ(glay__inline_ruby_check(&env, &plan, nullptr, nullptr, &ok, &e2), GLAY_ERR_INTERNAL) << k.what;
    EXPECT_FALSE(ok) << k.what;
    EXPECT_NE(e2.message, nullptr) << k.what;
  }
}

// Under the default style sheet of CSS Ruby 1, a base is `white-space: nowrap`, so a segment break that is all an `rb` holds
// is collapsed, while the one between two bases is kept as the text around them is (css-ruby/ruby-line-break-suppression-004).
TEST(Ruby, ASegmentBreakThatABaseHoldsIsCollapsedByItsNowrap) {
  const struct {
    const char * body;
    int y;
  } cases[] = {{"<span><rb>a</rb>\n<rb id=b>b</rb></span>", 1280}, {"<span><rb>a</rb><rb>\n</rb><rb id=b>b</rb></span>", 0}};
  for (const auto & k : cases) {
    Page p(k.body, std::string(kBase) + "span{white-space:pre} rb{display:ruby-base;white-space:nowrap}");
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#b")).y, k.y) << k.body;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// CSS Ruby 1, 2.2 step 6 and 2.3.2: white space between two annotations is inter-annotation white space, paired with the
// inter-base white space between their bases or, where there is none, with an anonymous empty one between them: a
// column as wide as the wider. An annotation container is sized to hold its annotations ("Block-axis Interlinear
// Layout"), which that white space is not, so it takes no room across the line, whatever its size.
TEST(Ruby, InterAnnotationWhiteSpaceHasAColumn) {
  struct {
    const char * body;
    Rect b1, b2, t1, t2;
  } cases[] = {
      // No inter-base white space: an empty base, its column the 20px space's.
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pppp</rt> <rt id=t2>pppp</rt></ruby>", R(20, 10, 40, 20),
          R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
      // Inter-base white space: the column is that space's.
      {"<ruby><rb id=b1>XX</rb> <rb id=b2>XX</rb><rt id=t1>pp</rt> <rt id=t2>pp</rt></ruby>", R(20, 10, 40, 20),
          R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
      // In an annotation container, the space is in its style.
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rtc style='display:ruby-text-container;font-size:5px'><rt id=t1>pppp</rt> "
       "<rt id=t2>pppp</rt></rtc></ruby>",
          R(20, 10, 40, 20), R(65, 10, 40, 20), R(20, 0, 40, 10), R(65, 0, 40, 10)},
      // A line break in it is a space, whatever its white-space (2.2, "Suppress line breaks").
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pppp</rt> \n  <rt id=t2>pppp</rt></ruby>", R(20, 10, 40, 20),
          R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
      {"<ruby style='white-space:pre'><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pppp</rt>\n<rt id=t2>pppp</rt></ruby>",
          R(20, 10, 40, 20), R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
      // Beside a zero width space it is removed (CSS Text 3, 4.1.3), read from the annotations on either side: from the
      // end of the one before, and the start of the one after.
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pp<b>pp&#x200B;</b> </rt>\n<rt id=t2>pppp</rt></ruby>",
          R(20, 10, 40, 20), R(60, 10, 40, 20), R(20, 0, 40, 10), R(60, 0, 40, 10)},
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pppp</rt>\n<rt id=t2> <b>&#x200B;pp</b>pp</rt></ruby>",
          R(20, 10, 40, 20), R(60, 10, 40, 20), R(20, 0, 40, 10), R(60, 0, 40, 10)},
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pp&#x200B;pp</rt>\n<rt id=t2>pp&#x200B;pp</rt></ruby>",
          R(20, 10, 40, 20), R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
      // An atomic inline is a character of its own there.
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pp&#x200B;<i style='display:inline-block;width:20px'></i></rt>\n"
       "<rt id=t2>pppp</rt></ruby>",
          R(20, 10, 40, 20), R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
      // A nested ruby's annotation is in no line of the annotation it is in: the character before the break is its base's.
      {"<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1><ruby><rb>pppp</rb><rt style='font-size:0'>p&#x200B;</rt></ruby></rt>\n"
       "<rt id=t2>pppp</rt></ruby>",
          R(20, 10, 40, 20), R(80, 10, 40, 20), R(20, 0, 40, 10), R(80, 0, 40, 10)},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div id=a>Y") + k.body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")).h, px(30)) << k.body;
    EXPECT_EQ(l.at(p.el("#b1")), k.b1) << k.body;
    EXPECT_EQ(l.at(p.el("#b2")), k.b2) << k.body;
    EXPECT_EQ(l.at(p.el("#t1")), k.t1) << k.body;
    EXPECT_EQ(l.at(p.el("#t2")), k.t2) << k.body;
  }
  // Nor across the line's half-leading: under 36px lines (8px of it on each side) the 10px annotations stand in it, where
  // the 20px space would not.
  Page p("<div id=a>Y<ruby><rb>XX</rb><rb>XX</rb><rt>pppp</rt> <rt>pppp</rt></ruby>Y</div>", std::string(kBase) + "div{line-height:36px}",
      false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(36));
}

// CSS Ruby 1, "Inline-axis Interlinear Layout": "Each ruby base and ruby annotation is then sized to exactly span its
// column(s)", an empty annotation too; and "Block-axis Interlinear Layout": an annotation container with no in-flow
// content is sized "as if it contained a single empty ruby annotation". Neither takes room along the line, and each
// takes its level across it.
TEST(Ruby, EmptyAnnotationsSpanTheirColumns) {
  struct {
    const char * body;
    const char * empty;
    Rect box;
  } cases[] = {
      {"<ruby id=r>XX<rt id=e></rt></ruby>", "#e", R(20, 0, 40, 10)},
      {"<ruby id=r>XX<rtc id=e style='display:ruby-text-container'></rtc></ruby>", "#e", R(20, 0, 40, 10)},
      {"<ruby id=r><rb>XX</rb><rb>XX</rb><rt>pp</rt><rt id=e></rt></ruby>", "#e", R(60, 0, 40, 10)},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div id=a>Y") + k.body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")).h, px(30)) << k.body;
    EXPECT_EQ(l.at(p.el("#r")).x, px(20)) << k.body;
    EXPECT_EQ(l.at(p.el(k.empty)), k.box) << k.body;
  }
}

// CSS Ruby 1, "Hiding Annotations": a hidden annotation (visibility: collapse, or one whose text is its base's) "has no
// impact on layout other than to separate adjacent sequences of ruby annotation boxes", its base laid out as an
// intervening inline: no room across the line, and none along it.
TEST(Ruby, HiddenAnnotationsTakeNoRoom) {
  for (const char * body : {"<ruby id=r>XX<rt style='visibility:collapse'>pppppp</rt></ruby>", "<ruby id=r>XX<rt>XX</rt></ruby>"}) {
    Page p(std::string("<div id=a>Y") + body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")).h, px(20)) << body;
    EXPECT_EQ(l.at(p.el("#r")), R(20, 0, 40, 20)) << body;
  }
  Page p("<div id=a>Y<ruby><rb id=b1>XX</rb><rb id=b2>XX</rb><rt id=t1>pppp</rt><rt style='visibility:collapse'>pppppp</rt>"
         "</ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  EXPECT_EQ(l.at(p.el("#b2")), R(60, 10, 40, 20)); // no wider for the hidden annotation
  EXPECT_EQ(l.at(p.el("#t1")), R(20, 0, 40, 10));
}

// CSS Text 4, #text-justify-property: `no-compress` says justification may not reduce the spacing, and layout-inline
// compresses no annotation (centered, or spread where ruby-align says), so an annotation under it is laid out as under
// the UA sheet's `text-justify: ruby` alone.
TEST(Ruby, NoCompressOnAnAnnotationIsLaidOut) {
  const char * const body = "<div>Y<ruby id=r>XX<rt id=t>pp</rt></ruby>Y</div>";
  Page p(body, std::string(kBase) + "rt{text-justify:ruby no-compress}", false, true);
  Page q(body, kBase, false, true);
  Context cx(p, false), cq(q, false);
  Laid l, m;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_NO_FATAL_FAILURE(lay(m, cq));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t")), m.at(q.el("#t")));
  EXPECT_EQ(l.at(p.el("#r")), m.at(q.el("#r")));
}

// CSS Text Decoration 4, 3.6: emphasis marks over text that has ruby are "placed outside the ruby"; the UA sheet's
// `rt { text-emphasis: none }` (CSS Ruby 1, Appendix A) keeps them off the annotation.
TEST(Ruby, EmphasisOverRubyIsOutsideIt) {
  Page p("<div id=a style='text-emphasis:filled dot'>Y<ruby id=r>XX<rt id=t>pp</rt></ruby>YY</div>", kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 10, 40, 10));
}

// CSS Pseudo 4, 2.4: on the first formatted line a ruby is in the styles it inherits from the ::first-line, its
// annotations included (a font-size of 50% is half the first line's); on a later line in its own.
TEST(Ruby, OnTheFirstLineItTakesTheFirstLinesStyles) {
  Page p("<div id=a>Y<ruby id=r1>XX<rt id=t1>pp</rt></ruby><ruby id=r3>X<rt id=t3 style='font-size:50%'>p</rt></ruby> YY YY "
         "<ruby id=r2>XX<rt id=t2>pp</rt></ruby><ruby id=r4>X<rt id=t4 style='font-size:50%'>p</rt></ruby></div>",
      std::string(kBase) + "#a{width:140px} #a::first-line{font-size:30px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r1")), R(30, 15, 60, 30));
  EXPECT_EQ(l.at(p.el("#t1")), R(30, 5, 60, 10));
  EXPECT_EQ(l.at(p.el("#t3")), R(90, 0, 30, 15));
  EXPECT_EQ(l.at(p.el("#r2")), R(0, 75, 40, 20));
  EXPECT_EQ(l.at(p.el("#t4")), R(40, 65, 20, 10));
}

// A ruby nested in an annotation (CSS Ruby 1, 2.2) is laid out inside it: its base "pp" is part of the annotation's text
// "pppp", 40px of 10px Ahem centered in the 80px column from 40px, and its 6px annotation stands over that base, outside
// the outer annotation ("Block-axis Interlinear Layout": the annotation container contains "the base and annotation
// containers of descendant ruby containers"). With no half-leading the line grows by both levels, 10 + 6px; a 60px
// line's 20px half-leading holds both. The annotation's box is its own content area, the nested ruby container's is
// the content area across its base's runs; the nested annotation spans its column. Under ruby-position: under the
// nested annotation goes between the outer annotation and the outer base. Chromium lays both out so
// (ruby-nested-over, ruby-nested-under).
TEST(Ruby, NestedRuby) {
  for (bool under : {false, true}) {
    Page p("<div id=a>Y<ruby id=r>XXXX<rt id=t>p<ruby id=n>pp<rt id=u>q</rt></ruby>p</rt></ruby>Y</div>"
           "<div id=b style='line-height:60px'>Y<ruby id=r2>XXXX<rt id=t2>p<ruby id=n2>pp<rt id=u2>q</rt></ruby>p</rt></ruby>Y</div>",
        std::string(kBase) + "rt rt{font-size:6px}" + (under ? " #n,#n2{ruby-position:under}" : ""), false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 36)) << under;
    EXPECT_EQ(l.at(p.el("#r")), R(20, 16, 80, 20)) << under;
    EXPECT_EQ(l.at(p.el("#t")), R(20, under ? 0 : 6, 80, 10)) << under;
    EXPECT_EQ(l.at(p.el("#n")), R(50, under ? 0 : 6, 20, 10)) << under;
    EXPECT_EQ(l.at(p.el("#u")), R(50, under ? 10 : 0, 20, 6)) << under;
    EXPECT_EQ(l.at(p.el("#b")), R(0, 36, 1280, 60)) << under;
    EXPECT_EQ(l.at(p.el("#r2")), R(20, 56, 80, 20)) << under;
    EXPECT_EQ(l.at(p.el("#t2")), R(20, under ? 40 : 46, 80, 10)) << under;
    EXPECT_EQ(l.at(p.el("#u2")), R(50, under ? 50 : 40, 20, 6)) << under;
  }
}

// A ruby in a ruby base (CSS Ruby 1, 3.1): the inner annotation stands against its base, the outer one past it over the
// whole outer base; and a level that annotates bases one by one is stood past likewise by a spanning one.
TEST(Ruby, ARubyInABaseAndASpanOverAnnotatedBases) {
  Page p("<div id=a>Y<ruby id=r><ruby id=n>XX<rt id=u>pp</rt></ruby>XX<rt id=t>pp</rt></ruby><span id=y>Y</span></div>"
         "<div id=b>Y<ruby><span id=b1 class=b>XX</span><span id=b2 class=b>XX</span><rt id=t1>pp</rt><rt id=t2>pp</rt>"
         "<span class=c id=s>pppp</span></ruby><span id=z>Y</span></div>"
         "<div id=c>Y<span style='display:block ruby' id=k><ruby id=m>X<rt id=v>p</rt></ruby><rt id=w>pp</rt></span></div>",
      std::string(kBase) + ".b{display:ruby-base} .c{display:ruby-text-container;font-size:10px;line-height:1}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  // 10px of inner annotation and 10px of outer over the 20px base.
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#n")), R(20, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(20, 10, 40, 10));
  EXPECT_EQ(l.at(p.el("#t")).y, px(0));
  EXPECT_EQ(l.at(p.el("#y")), R(100, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#b")).h, px(40));
  // The levels alternate: the annotated bases' over, the spanning one under, though its base ends where the second does.
  EXPECT_EQ(l.at(p.el("#t1")).y, px(40));
  EXPECT_EQ(l.at(p.el("#t2")).y, px(40));
  EXPECT_EQ(l.at(p.el("#s")).y, px(70));
  EXPECT_EQ(l.at(p.el("#v")).y, l.at(p.el("#w")).y + px(10));
}

// A ruby box a base or a base container does not take is wrapped in an anonymous ruby container there (CSS Ruby 1, 2.2
// steps 2 and 3): in a base container, itself in an anonymous base. Its annotation stands against its own content.
TEST(Ruby, MisparentedRubyInABaseOrBaseContainer) {
  // (The HTML parser closes an rt at an rb or rt start tag: these are spans with ruby displays.)
  Page p("<div id=a>Y<ruby><span class=b>X<span id=n class=b>p</span><span id=u class=t>q</span></span>"
         "<span id=t class=t>pp</span></ruby>Y</div>"
         "<div id=c>Y<ruby><span class=c><span class=b>XX</span><span id=u2 class=t>q</span></span><span id=t2 class=t>pp"
         "</span><span id=t3 class=t>pp</span></ruby>Y</div>",
      std::string(kBase) + ".b{display:ruby-base} .c{display:ruby-base-container} .t{display:ruby-text;font-size:10px;line-height:1}",
      false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#n")), R(40, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(40, 10, 20, 10));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 10));
  // In the container, the lone annotation annotates an empty anonymous base of its own, past the base before it.
  EXPECT_EQ(l.at(p.el("#c")).h, px(40));
  EXPECT_EQ(l.at(p.el("#u2")).y, px(50));
  EXPECT_EQ(l.at(p.el("#t3")).y, px(40));
  // A level is one row, past what is nested in any base: the annotation beside it, with nothing nested under it, too.
  EXPECT_EQ(l.at(p.el("#t2")).y, px(40));
}

// css-ruby-1 "Block-axis Interlinear Layout": a level is one annotation container, so its annotations are one row past
// the tallest base of the ruby, annotated or not, in a base container element or an anonymous one.
TEST(Ruby, ABaseWithNoAnnotationStillRaisesTheLevel) {
  const char * const rubies[] = {
      "<ruby><span class=b><span class=big>X</span></span><span class=b>X</span><span class=t>q</span></ruby>",
      "<ruby><span class=b>X</span><span class=b><span class=big>X</span></span><span id=q class=t>q</span></ruby>",
      "<ruby><span class=c><span class=b>X</span><span class=b><span class=big>X</span></span></span><span class=t>q"
      "</span></ruby>",
  };
  for (const char * ruby : rubies) {
    Page p("<div id=a>" + std::string(ruby) + "</div>",
        std::string(kBase) + ".b{display:ruby-base} .c{display:ruby-base-container} .big{font-size:40px;line-height:1}"
                             " .t{display:ruby-text;font-size:10px;line-height:1}",
        false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#a")).h, px(50)) << ruby;
  }
}

// Misparented internal ruby boxes in an annotation, and a base, base container or annotation container in an annotation
// container, are wrapped in an anonymous ruby container, itself in an anonymous annotation (CSS Ruby 1, 2.2 steps 2 and
// 3): a ruby nested in the annotation, as a ruby container there is. (An annotation in an annotation container is
// properly its own.)
TEST(Ruby, NestedAnonymousRuby) {
  // (The HTML parser closes an rt or rtc at an rb or rt start tag: these are spans with ruby displays.)
  Page p("<div id=a>Y<ruby id=r>XXXX<rt id=t>p<span id=n class=b>pp</span><span id=u class=t>q</span>p</rt></ruby>Y</div>"
         "<div id=b>Y<ruby id=r2>XXXX<rtc id=c>p<span id=n2 class=b>pp</span><span class=c><span id=u2 class=t>q</span></span>p"
         "</rtc></ruby>Y</div>",
      std::string(kBase) +
          "rtc{font-size:10px;line-height:1} .b{display:ruby-base} .c{display:ruby-text-container} .t{display:ruby-text;"
          "font-size:6px}",
      false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(36));
  EXPECT_EQ(l.at(p.el("#n")), R(50, 6, 20, 10));
  EXPECT_EQ(l.at(p.el("#u")), R(50, 0, 20, 6));
  EXPECT_EQ(l.at(p.el("#b")).h, px(36));
  EXPECT_EQ(l.at(p.el("#c")), R(20, 36, 80, 16));
  EXPECT_EQ(l.at(p.el("#n2")), R(50, 42, 20, 10));
  EXPECT_EQ(l.at(p.el("#u2")), R(50, 36, 20, 6));
}

// Emphasis marks over an annotation's text, where the sheet's `rt { text-emphasis: none }` is overridden, are its
// child in layout-inline: set outside it, half its size (5px), and the line grows by them too.
TEST(Ruby, EmphasisOverAnAnnotation) {
  Page p("<div id=a>Y<ruby id=r>XX<rt id=t style='text-emphasis:filled dot'>pp</rt></ruby>Y</div>"
         "<div id=b>Y<ruby id=r2>XX<rt id=t2>p<span style='text-emphasis:filled dot'>p</span></rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(35));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 15, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 5, 40, 10));
  // Marks over an inline box's text in the annotation are set over that text, and grow the track as well.
  EXPECT_EQ(l.at(p.el("#b")).h, px(35));
  EXPECT_EQ(l.at(p.el("#r2")), R(20, 50, 40, 20));
  EXPECT_EQ(l.at(p.el("#t2")), R(20, 40, 40, 10));
}

// Each of a nested ruby's annotations is over its own base in the annotation's text, its levels in order across the
// line; a base container spans its bases; a ruby nested in a nested annotation is laid out inside that one in turn.
// "p" "pp" "p" is 40px over the 80px base from 40px: the nested bases "p" and "p" are at 50 and 60px, each with its
// annotation over it (6px) and its second level's under it (`alternate`, between the outer annotation and its base), and
// the base container spans both.
TEST(Ruby, NestedRubyLevelsAndDepth) {
  Page p("<div id=a>Y<ruby id=r>XXXX<rt id=t>p<ruby id=n><rbc id=c class=bc><rb id=b1>p</rb><rb id=b2>p</rb></rbc>"
         "<rt id=u1>q</rt><rt id=u2>q</rt><rtc id=l2 class=tc><rt id=v1>s</rt><rt id=v2>s</rt></rtc></ruby>p</rt></ruby>Y</div>"
         "<div id=d>Y<ruby id=r3>XXXX<rt id=t3>pp<ruby id=n3>pp<rt id=u3>qq<ruby id=m3>qq<rt id=w3>s</rt></ruby></rt></ruby></rt>"
         "</ruby>Y</div>",
      std::string(kBase) + "rt rt, rtc{font-size:6px;line-height:1} .bc{display:ruby-base-container} .tc{display:ruby-text-container}"
                           " #w3{font-size:4px}",
      false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(42));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 22, 80, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 6, 80, 10));
  EXPECT_EQ(l.at(p.el("#c")), R(50, 6, 20, 10));
  EXPECT_EQ(l.at(p.el("#b1")), R(50, 6, 10, 10));
  EXPECT_EQ(l.at(p.el("#b2")), R(60, 6, 10, 10));
  EXPECT_EQ(l.at(p.el("#u1")), R(50, 0, 10, 6));
  EXPECT_EQ(l.at(p.el("#u2")), R(60, 0, 10, 6));
  EXPECT_EQ(l.at(p.el("#v1")), R(50, 16, 10, 6));
  EXPECT_EQ(l.at(p.el("#v2")), R(60, 16, 10, 6));
  EXPECT_EQ(l.at(p.el("#l2")), R(50, 16, 20, 6));
  // Three deep: "pppp" (40px) from 40px, "pp" from 60px, its column as wide as "qqqq" (24px of 6px) over it; "qq" in
  // that, its column as wide as "s" (4px) over it. 20 + 10 + 6 + 4px across.
  Rect n3 = l.at(p.el("#n3")), u3 = l.at(p.el("#u3")), m3 = l.at(p.el("#m3")), w3 = l.at(p.el("#w3"));
  EXPECT_EQ(l.at(p.el("#d")).h, px(40));
  EXPECT_EQ(n3.y, px(42 + 10));
  EXPECT_EQ(n3.h, px(10));
  EXPECT_EQ(u3.y, px(42 + 4));
  EXPECT_EQ(u3.h, px(6));
  EXPECT_EQ(n3.x, u3.x);
  EXPECT_EQ(n3.w, u3.w);
  EXPECT_GE(u3.w, px(20));
  EXPECT_EQ(m3.y, u3.y);
  EXPECT_EQ(m3.h, px(6));
  EXPECT_EQ(w3.y, px(42));
  EXPECT_EQ(w3.h, px(4));
  EXPECT_EQ(w3.x, m3.x);
  EXPECT_EQ(w3.w, m3.w);
  EXPECT_GE(m3.x, u3.x + px(10));
  EXPECT_LE(m3.x + m3.w, u3.x + u3.w);
}

// The annotation's white space processing moves what follows a forced break: two breaks in an annotation are one space
// (CSS Ruby 1, 2.4.2 and preserve-breaks), and the nested base "pp" is after "p p", from 65px of the 50px "p ppp"
// centered over the 80px base from 35px. A base that begins in the spaces removed before a segment break begins with the
// space the break becomes: "pq  \nq" is "pq q", whose first base "q " is "q" at 50px and whose second " \nq" is " q",
// 20px from 60px.
TEST(Ruby, NestedRubyBasesFollowTheWhiteSpaceProcessing) {
  Page p("<div id=a>Y<ruby id=r>XXXX<rt id=t>p<br><br>p<ruby id=n>pp<rt id=u>q</rt></ruby></rt></ruby>Y</div>"
         "<div id=b>Y<ruby id=r2>XXXX<rt id=t2>p<ruby><rb id=b1>q </rb><rb id=b2> \nq</rb><rt id=u1>s</rt><rt id=u2>s</rt>"
         "</ruby></rt></ruby>Y</div>",
      std::string(kBase) + "div,rt,rb{white-space-collapse:preserve-breaks} rt rt{font-size:6px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t")).w, px(80));
  EXPECT_EQ(l.at(p.el("#n")).x, px(65));
  EXPECT_EQ(l.at(p.el("#n")).w, px(20));
  EXPECT_EQ(l.at(p.el("#b1")).x, px(50));
  EXPECT_EQ(l.at(p.el("#b1")).w, px(10));
  EXPECT_EQ(l.at(p.el("#b2")).x, px(60));
  EXPECT_EQ(l.at(p.el("#b2")).w, px(20));
}

// `collapse` and `preserve-breaks` set annotation text alike, so an annotation in either under a block container in the
// other is laid out: its segment breaks and forced breaks (CSS Ruby 1, 2.2) are one space between "p" and "q", the spaces
// beside them collapsed: "p q", 30px of 10px over the 20px base, which the ruby widens to.
TEST(Ruby, AnAnnotationsPreserveBreaksIsItsBlocksCollapse) {
  struct Case {
    const char * block;
    const char * annotation;
  } cases[] = {{"collapse", "preserve-breaks"}, {"preserve-breaks", "collapse"}};
  for (const Case & c : cases) {
    Page p("<div id=a>Y<ruby id=r>X<rt id=t>p \n\n q</rt></ruby>Y</div><div id=b>Y<ruby id=s>X<rt id=u>p <br> q</rt></ruby>Y</div>",
        std::string(kBase) + "div{white-space-collapse:" + c.block + "} rt{white-space-collapse:" + c.annotation + "}", false,
        true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx) << c.block;
    EXPECT_EQ(l.at(p.el("#t")).w, px(30)) << c.block;
    EXPECT_EQ(l.at(p.el("#r")).w, px(30)) << c.block;
    EXPECT_EQ(l.at(p.el("#u")).w, px(30)) << c.block;
    EXPECT_EQ(l.at(p.el("#s")).w, px(30)) << c.block;
  }
}

// A ::first-line that changes the font reaches every level of a ruby on its line, a nested ruby's included, by
// inheritance (CSS Pseudo 4, 2.4): #d's first line is 40px, its annotations 50% of that and their annotations 50% of
// theirs. The base "XXXX" is 160px from 40px, the annotation "pppp" 80px centered in it, the nested base "pp" 40px from
// 100px and its 10px "q" over it; the line holds all three levels, 40 + 20 + 10px. On the next line a ruby is in its own
// 20px: #r2 on the first line is 80px wide under a 20px annotation, #r3 after it 40px under a 10px one.
TEST(Ruby, AFirstLineThatChangesTheFontReachesEveryLevel) {
  Page p("<div id=d>Y<ruby id=r>XXXX<rt id=t>p<ruby id=n>pp<rt id=u>q</rt></ruby>p</rt></ruby></div>"
         "<div id=e>YY <ruby id=r2>XX<rt id=t2>pp</rt></ruby> <ruby id=r3>XX<rt id=t3>pp</rt></ruby></div>",
      "body{font:20px/1 Ahem} rt{font-size:50%;line-height:1} div{width:200px} div::first-line{font-size:40px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(40, 30, 160, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(40, 10, 160, 20));
  EXPECT_EQ(l.at(p.el("#n")), R(100, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(100, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#d")).h, px(70));
  EXPECT_EQ(l.at(p.el("#r2")), R(120, 90, 80, 40));
  EXPECT_EQ(l.at(p.el("#t2")), R(120, 70, 80, 20));
  EXPECT_EQ(l.at(p.el("#r3")), R(0, 140, 40, 20));
  EXPECT_EQ(l.at(p.el("#t3")), R(0, 130, 40, 10));
}

// "Each ruby annotation is inserted to the right of the ruby base it is paired with", laid out "exactly like inline
// blocks", vertical-rl, its content box as tall as the base's when its text is shorter and centered on it otherwise
// (CSS Ruby 1, "Inter-character Ruby Layout"): a column of its own in the base level, which the ruby container holds and
// the base does not. The line grows to hold a column longer than the base. "The ruby annotation container box of an
// inter-character annotation is sized and placed so that its content box coincides exactly with that of the ruby base
// container box"; an interlinear level on the same base spans the base's column without the inter-character one.
TEST(Ruby, InterCharacterAnnotationsAreColumnsBesideTheirBases) {
  Page p("<div id=a>Y<ruby id=r style='ruby-position:inter-character'>XX<rt id=t>pp</rt></ruby><span id=y>Y</span></div>"
         "<div id=b>Y<ruby id=r2 style='ruby-position:inter-character'><rb id=b1>X</rb><rb id=b2>X</rb><rtc id=c><rt id=t1>p</rt>"
         "<rt id=t2>pppp</rt></rtc></ruby><span id=y2>Y</span></div>"
         "<div id=d>Y<ruby id=r3><rb id=b3>XX</rb><rtc id=c3 style='ruby-position:inter-character'><rt id=t3>pp</rt></rtc>"
         "<rtc id=c4><rt id=t4>pppp</rt></rtc></ruby><span id=y3>Y</span></div>"
         "<div id=e style='line-height:22px'>Y<ruby id=r5 style='ruby-position:inter-character'>XX<rt>pp</rt></ruby></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  // Beside its base, as tall as the base's content box: the line does not grow.
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 0, 50, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(60, 0, 10, 20));
  EXPECT_EQ(l.at(p.el("#y")), R(70, 0, 20, 20));
  // One column after each base; "pppp" is 40px, centered on the 20px base, and the line grows by 10px each side.
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 40));
  EXPECT_EQ(l.at(p.el("#r2")), R(20, 30, 60, 20));
  EXPECT_EQ(l.at(p.el("#b1")), R(20, 30, 20, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(40, 30, 10, 20));
  EXPECT_EQ(l.at(p.el("#b2")), R(50, 30, 20, 20));
  EXPECT_EQ(l.at(p.el("#t2")), R(70, 20, 10, 40));
  EXPECT_EQ(l.at(p.el("#c")), R(20, 30, 60, 20));
  EXPECT_EQ(l.at(p.el("#y2")), R(80, 30, 20, 20));
  // With an interlinear level: that one over the base alone, the column after it.
  EXPECT_EQ(l.at(p.el("#d")), R(0, 60, 1280, 30));
  EXPECT_EQ(l.at(p.el("#b3")), R(20, 70, 40, 20));
  EXPECT_EQ(l.at(p.el("#t3")), R(60, 70, 10, 20));
  EXPECT_EQ(l.at(p.el("#c3")), R(20, 70, 50, 20));
  EXPECT_EQ(l.at(p.el("#t4")), R(20, 60, 40, 10));
  EXPECT_EQ(l.at(p.el("#c4")), R(20, 60, 40, 10));
  EXPECT_EQ(l.at(p.el("#r3")), R(20, 70, 50, 20));
  // An inter-character level takes no room across the line: a 1px half-leading is no reason to refuse it.
  EXPECT_EQ(l.at(p.el("#e")), R(0, 90, 1280, 22));
  EXPECT_EQ(l.at(p.el("#r5")), R(20, 91, 50, 20));
}

// A ruby nested in an inter-character annotation is laid out in the annotation's column (layout-inline sets it in the
// annotation's writing mode, vertical-rl): its boxes over its base's runs down the column, across the column the
// annotation's own content area, and its own annotation beside its base on the column's over side (the right; it
// inherits `inter-character`, which is `over` in vertical text, CSS Ruby 1, 4.1), widening the column by its 5px. The
// annotation's box is its column less that.
TEST(Ruby, ARubyNestedInAnInterCharacterAnnotation) {
  Page p("<div id=a>Y<ruby id=r style='ruby-position:inter-character'>XX<rt id=t>p<ruby id=n>q<rt id=u>r</rt></ruby></rt></ruby>"
         "<span id=y>Y</span></div>",
      std::string(kBase) + "rt rt{font-size:5px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 0, 55, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(60, 0, 10, 20));
  EXPECT_EQ(l.at(p.el("#n")), R(60, 10, 10, 10));
  EXPECT_EQ(l.at(p.el("#u")), R(70, 10, 5, 10));
  EXPECT_EQ(l.at(p.el("#y")), R(75, 0, 20, 20));
  {
    // Its annotation container holds its annotation, beside its base down the column, as the paragraph's do across a
    // line; and its base, of two characters, spans them down the column.
    Page q("<div id=a>Y<ruby style='ruby-position:inter-character'>XX<rt id=t>p<ruby id=n><rb id=b>qq</rb><rtc id=c>"
           "<rt id=u>r</rt></rtc></ruby></rt></ruby></div>",
        std::string(kBase) + "rt rt{font-size:5px}", false, true);
    Context cq(q, false);
    Laid m;
    ASSERT_NO_FATAL_FAILURE(lay(m, cq));
    EXPECT_TRUE(cq.refused.features.empty()) << all(cq);
    EXPECT_EQ(m.at(q.el("#t")), R(60, 0, 10, 30));
    EXPECT_EQ(m.at(q.el("#b")), R(60, 10, 10, 20));
    EXPECT_EQ(m.at(q.el("#c")), R(70, 10, 5, 20));
    EXPECT_EQ(m.at(q.el("#u")), R(70, 10, 5, 20));
  }
}

// "Line-breaking within a ruby base is only allowed if ... there exists a soft wrap opportunity within ... the content
// of each base/annotation box", the pieces of the annotation about in proportion to the base's (CSS Ruby 1, "Breaking
// Within Bases"): a forced line break in a base divides it, and its annotation at the opportunity in it nearest each
// piece's share, or not at all, on the first piece, where it has none. Each piece of the base is as wide as its piece
// of the annotation: nothing hangs before the line's start. (The annotations wrap: the sheet's `nowrap` would take
// their opportunities away, which is refused.)
TEST(Ruby, AForcedBreakInABaseDividesItsAnnotation) {
  Page p("<div id=a>Y<ruby id=r>X<br>X<rt id=t>pp pp</rt></ruby>Y</div>"
         "<div id=b>Y<ruby><rb id=b2>X<br>XX</rb><rt id=t2>pp ppp</rt></ruby>Y</div>"
         "<div id=c>Y<ruby><rb id=b3>XX<br>X</rb><rt id=t3>pppppppp</rt></ruby>Y</div>"
         "<div id=d>Y<ruby><rb id=b4 style='white-space-collapse:preserve'>X\nX</rb><rt id=t4>pp pp</rt></ruby>Y</div>",
      std::string(kBase) + "rt{text-wrap-mode:wrap}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  // "pp " over the first X, as wide without the space, which hangs at the line's end, and "pp" over the second.
  EXPECT_EQ(l.rects[p.el("#r")], (std::vector<Rect>{R(20, 10, 20, 20), R(0, 40, 20, 20)}));
  EXPECT_EQ(l.rects[p.el("#t")], (std::vector<Rect>{R(20, 0, 20, 10), R(0, 30, 20, 10)}));
  // "pp " and "ppp", a third and two thirds, over X and XX.
  EXPECT_EQ(l.rects[p.el("#b2")], (std::vector<Rect>{R(20, 70, 20, 20), R(0, 100, 40, 20)}));
  EXPECT_EQ(l.rects[p.el("#t2")], (std::vector<Rect>{R(20, 60, 20, 10), R(0, 90, 40, 10)}));
  // No opportunity: whole, on the first piece, which is as wide as it.
  EXPECT_EQ(l.rects[p.el("#b3")], (std::vector<Rect>{R(20, 130, 80, 20), R(0, 160, 20, 20)}));
  EXPECT_EQ(l.rects[p.el("#t3")], (std::vector<Rect>{R(20, 120, 80, 10)}));
  // A segment break the base's white space keeps is a forced break as a `br` is.
  EXPECT_EQ(l.rects[p.el("#b4")], (std::vector<Rect>{R(20, 190, 20, 20), R(0, 220, 20, 20)}));
  EXPECT_EQ(l.rects[p.el("#t4")], (std::vector<Rect>{R(20, 180, 20, 10), R(0, 210, 20, 10)}));
}

// A soft wrap divides a base as well where it and every annotation over it have an opportunity ("Breaking Within Bases"):
// each piece is a ruby of its own, as wide as the wider of the two, and the space it ends with hangs. White space that
// does not wrap, as the sheet has it on rb and on rt, in the base or in its annotation, an annotation of one word, one
// level of two that does not wrap, and an inter-character annotation each keep the base whole.
TEST(Ruby, ASoftWrapInABaseDividesItsAnnotation) {
  struct Case {
    const char * body;
    std::vector<Rect> base, text;
  };
  const Case cases[] = {
      // Five of nine characters of the base are on the first line, and "pp pp " of the annotation.
      {"<ruby><rb id=b>XXXX XXXX</rb><rt id=t>pp pp pp pp</rt></ruby>", {R(0, 10, 80, 20), R(0, 40, 80, 20)},
          {R(0, 0, 80, 10), R(0, 30, 80, 10)}},
      // The annotation is the wider: 70px and 80px over 20px each.
      {"<ruby><rb id=b>X X</rb><rt id=t>ppppppp pppppppp</rt></ruby>", {R(0, 10, 70, 20), R(0, 40, 80, 20)},
          {R(0, 0, 70, 10), R(0, 30, 80, 10)}},
      {"<ruby><rb id=b>XXXX XXXX</rb><rt id=t style='white-space:nowrap'>pp pp pp pp</rt></ruby>", {R(0, 10, 180, 20)},
          {R(0, 0, 180, 10)}},
      {"<ruby><rb id=b style='white-space:nowrap'>XXXX XXXX</rb><rt id=t>pp pp pp pp</rt></ruby>", {R(0, 10, 180, 20)},
          {R(0, 0, 180, 10)}},
      {"<ruby><rb id=b>XXXX XXXX</rb><rt id=t>pppppppp</rt></ruby>", {R(0, 10, 180, 20)}, {R(0, 0, 180, 10)}},
      {"<ruby><rb id=b>XXXX XXXX</rb><rtc><rt id=t>pp pp pp pp</rt></rtc><rtc><rt>pppp</rt></rtc></ruby>",
          {R(0, 10, 180, 20)}, {R(0, 0, 180, 10)}},   // `alternate`: the second level is under it
      {"<ruby style='ruby-position:inter-character'><rb id=b>XXXX XXXX</rb><rt id=t>p p</rt></ruby>", {R(0, 5, 180, 20)},
          {R(180, 0, 10, 30)}},
  };
  for (const Case & c : cases) {
    Page p("<div id=a>" + std::string(c.body) + "</div>",
        std::string(kBase) + "rb,rt{white-space:normal}#a{width:100px}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.rects[p.el("#b")], c.base) << c.body;
    EXPECT_EQ(l.rects[p.el("#t")], c.text) << c.body;
  }
}

// A ruby container or base container set off the baseline is an inline box like any other (CSS Ruby 1, "Styling Ruby
// Boxes"), its bases and their annotations moved with it, and the line grows to hold them; the base's text moves with
// the box it is in rather than being set off it.
TEST(Ruby, AShiftedRubyContainerOrBaseContainerMovesItsAnnotations) {
  Page p("<div id=a>Y<ruby id=r style='vertical-align:10px'>XX<rt id=t>pp</rt></ruby><span id=y>Y</span></div>"
         "<div id=b>Y<ruby id=r2><rbc id=c style='display:ruby-base-container;vertical-align:-6px'><rb>XX</rb></rbc>"
         "<rt id=t2>pp</rt></ruby><span id=y2>Y</span></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  // Raised 10px, its annotation 10px over it: 40px.
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 40));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#y")), R(60, 20, 20, 20));
  // The base container 6px down, the annotation on it, inside the ruby container's 4px above the line's text.
  EXPECT_EQ(l.at(p.el("#b")), R(0, 40, 1280, 30));
  EXPECT_EQ(l.at(p.el("#r2")), R(20, 44, 40, 20));
  EXPECT_EQ(l.at(p.el("#c")), R(20, 50, 40, 20));
  EXPECT_EQ(l.at(p.el("#t2")), R(20, 40, 40, 10));
  EXPECT_EQ(l.at(p.el("#y2")), R(60, 44, 20, 20));
}

// "the line-relative shift values of 'vertical-align' (top, bottom) must be ignored (treated as zero)" on ruby bases,
// ruby containers and ruby annotations (CSS Ruby 1, "Styling Ruby Boxes"): each stays on its baseline in a line a 40px
// Y makes taller, where a span with `top` goes to the line's top.
TEST(Ruby, TopAndBottomAreIgnoredOnRubyBoxes) {
  for (const char * sheet : {"#r{vertical-align:top}", "#r{vertical-align:bottom}", "#rb{vertical-align:top}",
           "#rb{vertical-align:bottom}", "#t{vertical-align:top}", "#t{vertical-align:bottom}",
           "#r,#rb{vertical-align:bottom} #t{vertical-align:top}"}) {
    Page p("<div id=a>Y<ruby id=r><rb id=rb>XX</rb><rt id=t>pp</rt></ruby><span id=s>Y</span><span id=y>Y</span></div>",
        kBase + std::string("#y{font-size:40px} #s{vertical-align:top} ") + sheet, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << sheet << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 40)) << sheet;
    EXPECT_EQ(l.at(p.el("#r")), R(20, 16, 40, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#rb")), R(20, 16, 40, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#t")), R(20, 6, 40, 10)) << sheet;
    EXPECT_EQ(l.at(p.el("#s")), R(60, 0, 20, 20)) << sheet;
  }
}

// Nested ruby in a column as in a row (Ruby.NestedRuby): the nested annotation beside its bases "pp" in the outer
// annotation's text, on the over side (the right in vertical-rl), the outer annotation's track grown by it. The outer
// annotation, 80px along the column over the 80px base, has "p", "pp" and "p" centered in it: "pp" from 50 to 70.
TEST(Ruby, NestedRubyInAVerticalWritingMode) {
  Page p("<div id=a>Y<ruby id=r>XXXX<rt id=t>p<ruby id=n>pp<rt id=u>q</rt></ruby>p</rt></ruby>Y</div>",
      std::string(kBase) + "div{writing-mode:vertical-rl;height:200px} rt rt{font-size:6px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 36, 200));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 20, 20, 80));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 20, 10, 80));
  EXPECT_EQ(l.at(p.el("#n")), R(20, 50, 10, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(30, 50, 6, 20));
}

// CSS Ruby 1, 3.6: leading is added where the annotations, both sides together, are taller than twice the ruby
// container's half-leading, "such that if a block consisted of three lines each containing ruby identical to this, none
// of the ruby containers would overlap", on a side the section leaves to the "appropriate side(s)": the annotations' own,
// the line growing by R - 2h for R of annotations over a half-leading h, a negative h included. 10px over a 24px line
// (h = 2) grows it by 6px to 30, the base's content area 8px down and the annotation 2px into the previous line's
// half-leading; over a 10px line (h = -5) by 20px, the content area 15px down and the annotation over it. A nested
// ruby's 6px annotations count: 16px over a 34px line (h = 7) grows it by 2px.
TEST(Ruby, AnnotationsTallerThanTheHalfLeadingGrowTheLine) {
  Page p("<div id=a style='line-height:24px'><ruby id=r>XX<rt id=t>pp</rt></ruby></div>"
         "<div id=b style='line-height:10px'><ruby id=r2>XX<rt id=t2>pp</rt></ruby></div>"
         "<div id=c style='line-height:34px'><ruby>XX<rt>p<ruby>X<rt style='font-size:6px'>q</rt></ruby></rt></ruby></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 8, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(0, -2, 40, 10));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 30, 1280, 30));
  EXPECT_EQ(l.at(p.el("#r2")), R(0, 45, 40, 20));
  EXPECT_EQ(l.at(p.el("#t2")), R(0, 35, 40, 10));
  EXPECT_EQ(l.at(p.el("#c")).h, px(36));
}

// CSS Ruby 1, 3.5: the ruby container and its bases are isolates, the bases ordered by their base container's direction
// (here the ruby's, rtl) and each annotation over its own base: b1 right of b2, t1 over b1 and t2 over b2, the ruby at
// the start of the right-to-left line after the first Y. In a left-to-right paragraph with Hebrew after the ruby, the
// ruby is an isolate and keeps its place; one whose base is a digit after Hebrew is an isolate the Y after it makes
// left to right (UAX #9, N1 and N2), so it stays right of the Hebrew, where a digit alone would go left of it (W7 and I1
// leave it a number in the right-to-left run), with an annotation or without one. With no right-to-left text, an
// isolate still orders a neutral at its end by its own direction: "X!" in a right-to-left ruby is "!X" (N1, N2), in a
// left-to-right paragraph or a right-to-left one, where without it the ruby's text would be one left-to-right run.
TEST(Ruby, RubyInBidirectionalTextIsAnIsolate) {
  Page p("<div id=a style='direction:rtl'>Y<ruby id=r><rb id=b1>X</rb><rb id=b2>XX</rb><rt id=t1>p</rt><rt id=t2>pp</rt>"
         "</ruby>Y</div><div id=b>Y<ruby id=r2>XX<rt id=t3>pp</rt></ruby>\xD7\x90</div>"
         "<div>\xD7\x90<ruby id=r4>1<rt>p</rt></ruby>Y</div><div>\xD7\x90<ruby id=r5>1</ruby>Y</div>"
         "<div>Y<ruby style='direction:rtl'><span id=x1>X</span>!<rt>p</rt></ruby>Y</div>"
         "<div style='direction:rtl'>Y<ruby><span id=x2>X</span>!<rt>p</rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(1200, 10, 60, 20));
  EXPECT_EQ(l.at(p.el("#b1")), R(1240, 10, 20, 20));
  EXPECT_EQ(l.at(p.el("#b2")), R(1200, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(1240, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(1200, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#r2")), R(20, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#t3")), R(20, 30, 40, 10));
  EXPECT_EQ(l.at(p.el("#r4")).x, px(20));
  EXPECT_EQ(l.at(p.el("#r5")).x, px(20));
  EXPECT_EQ(l.at(p.el("#x1")).x, px(40));
  EXPECT_EQ(l.at(p.el("#x2")).x, px(1240));
}

// White space is each box's own (CSS Text 3, 4.1.1 and 5.1), an annotation's and a base's included. The sheet's `nowrap`
// on rt (CSS Ruby 1, Appendix A.1) leaves the annotation over a base a forced break divides no soft wrap opportunity,
// so it stays whole over the first piece ("Breaking Within Bases"); both lines are 30px, the leading the annotation
// adds being on the base container ("Line Spacing"), which is on both. An annotation whose white space is preserved
// keeps its spaces: "p   p" is 50px, its column's width, hanging 5px over the Y before it (5.1). The space ending the
// first base is in a `nowrap` rb: no soft wrap opportunity, so the ruby is not broken there on a 60px line.
TEST(Ruby, AnAnnotationAndABaseHaveTheirOwnWhiteSpace) {
  Page p("<div id=a>Y<ruby>X<br>X<rt id=t>pp</rt></ruby>Y</div>"
         "<div id=b>Y<ruby id=r2>XX<rt id=t2 style='white-space-collapse:preserve'>p   p</rt></ruby>Y</div>"
         "<div id=c style='width:60px'><ruby id=r3><rb>X </rb><rb>X</rb><rt>p</rt><rt>p</rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 60));
  EXPECT_EQ(l.at(p.el("#t2")), R(15, 60, 50, 10));
  EXPECT_EQ(l.at(p.el("#r2")), R(15, 70, 50, 20));
  EXPECT_EQ(l.at(p.el("#r3")), R(0, 100, 60, 20));
}

// A base's own ruby-align (CSS Ruby 1, 4.3) spreads it in its column when its annotation is longer: under `start` the
// base's content is at the column's start, the object after its X at 40; under the sheet's `space-around` (no
// justification opportunity between a letter and an object) centered in the 80px column, which hangs 5px over the Y
// before it (5.1), the object at 55. An annotation's own ruby-align is not its base's.
TEST(Ruby, ABasesRubyAlignIsItsOwn) {
  Page p("<div id=a>Y<ruby><rb style='ruby-align:start'>X<span id=s class=o></span></rb><rt style='ruby-align:center'>"
         "pppppppp</rt></ruby></div><div id=b>Y<ruby><rb>X<span id=s2 class=o></span></rb><rt style='ruby-align:start'>"
         "pppppppp</rt></ruby></div>",
      std::string(kBase) + ".o{display:inline-block;width:20px;height:16px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#s")).x, px(40));
  EXPECT_EQ(l.at(p.el("#s2")).x, px(55));
}

// An atomic inline first in a base is laid out where the base fills its column, under any ruby-align: an annotation no
// longer than the base spreads nothing (CSS Ruby 1, 4.3), so the object stays at the column's start, and the X after it;
// and under `start` in a wider column (#s3), where nothing is spread either.
// Where an annotation is longer (Ruby.RefusalsNameTheirStep), layout-inline would leave the object behind its text.
TEST(Ruby, AnAtomicInlineFirstInAFullBaseIsLaidOut) {
  Page p("<div>Y<ruby><span id=s class=o></span><span id=x>X</span><rt>pppp</rt></ruby></div>"
         "<div>Y<ruby style='ruby-align:center'><span id=s2 class=o></span>XX<rt>pp</rt></ruby></div>"
         "<div>Y<ruby><rb style='ruby-align:start'><span id=s3 class=o></span><span id=x3>X</span></rb><rt>pppppppp</rt>"
         "</ruby></div>",
      std::string(kBase) + ".o{display:inline-block;width:20px;height:16px}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#s")).x, px(20));
  EXPECT_EQ(l.at(p.el("#x")).x, px(40));
  EXPECT_EQ(l.at(p.el("#s2")).x, px(20));
  EXPECT_EQ(l.at(p.el("#s3")).x, px(20));
  EXPECT_EQ(l.at(p.el("#x3")).x, px(40));
}

// `ruby-merge: merge` (CSS Ruby 1, 4.2) sets a level's annotations as one over their bases: "pppp" over "XX", 40px over
// 40px, the columns not widened; each annotation box is its own text's part of the track (t1 30px, t2 10px). Set apart
// (#b, the control), the first column is t1's 30px, hanging 5px over the Y before it (5.1). Annotations that differ only
// in what layout-inline does not set (a color, #c) merge, each drawn in its own.
TEST(Ruby, MergedAnnotationsShareOneTrack) {
  Page p("<div id=a>Y<ruby id=r style='ruby-merge:merge'><rb id=b1>X</rb><rb id=b2>X</rb><rt id=t1>ppp</rt><rt id=t2>p</rt>"
         "</ruby>Y</div><div id=b>Y<ruby><rb id=c1>X</rb><rb id=c2>X</rb><rt id=u1>ppp</rt><rt id=u2>p</rt></ruby>Y</div>"
         "<div>Y<ruby style='ruby-merge:merge'><rb>X</rb><rb>X</rb><rt id=v1 style='color:red'>ppp</rt><rt id=v2>p</rt></ruby>Y"
         "</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#r")), R(20, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#b1")), R(20, 10, 20, 20));
  EXPECT_EQ(l.at(p.el("#b2")), R(40, 10, 20, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(20, 0, 30, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(50, 0, 10, 10));
  EXPECT_EQ(l.at(p.el("#c1")), R(15, 40, 30, 20));
  EXPECT_EQ(l.at(p.el("#c2")), R(45, 40, 20, 20));
  EXPECT_EQ(l.at(p.el("#u1")), R(15, 30, 30, 10));
  EXPECT_EQ(l.at(p.el("#u2")), R(45, 30, 20, 10));
  EXPECT_EQ(l.at(p.el("#v1")), R(20, 60, 30, 10));
  EXPECT_EQ(l.at(p.el("#v2")), R(50, 60, 10, 10));
}

// A base is an inline box like any other (CSS Ruby 1, "Styling Ruby Boxes"), and its annotations stand on its content
// area: a base lowered 4px takes its annotation with it, the line growing to the
// annotation's top 6px over the root's; a 30px base's annotation stands on its 24px ascent, the line 40px.
TEST(Ruby, ABasesBoxPlacesItsAnnotation) {
  Page p("<div id=a>Y<ruby id=r><rb id=b style='vertical-align:-4px'>XX</rb><rt id=t>pp</rt></ruby>Y</div>"
         "<div id=c>Y<ruby id=r2><rb id=b2 style='font-size:30px'>X</rb><rt id=t2>pp</rt></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  EXPECT_EQ(l.at(p.el("#r")), R(20, 6, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(20, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 10));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 30, 1280, 40));
  EXPECT_EQ(l.at(p.el("#b2")), R(20, 40, 30, 30));
  EXPECT_EQ(l.at(p.el("#t2")), R(20, 30, 30, 10));
  EXPECT_EQ(l.at(p.el("#r2")), R(20, 48, 30, 20));
}

// Inline boxes in an annotation are laid out in it (CSS Ruby 1, "Styling Ruby Boxes": an annotation is an inline box,
// and what it holds is inline content), on its baseline and in its content area. Set from the column's start
// (`ruby-align: start`): "p" then the span's "pp" at 30px, 20px of 10px text in the annotation's 10px track; a span
// with 2px inline padding is 24px from 30px, its 1px and 3px block-axis padding outside its content area; an inline-block 6px square stands on the annotation's baseline, 8px down
// the track, so 2px from its top; a span's own line-height does not grow the track.
TEST(Ruby, InlineBoxesInAnAnnotation) {
  Page p("<div id=a>Y<ruby id=r>XXXX<rt id=t>p<span id=s>pp</span>p</rt></ruby>Y</div>"
         "<div id=b>Y<ruby>XXX<rt>p<span id=s2 style='padding:1px 2px 3px'>pp</span>p</rt></ruby>Y</div>"
         "<div id=c>Y<ruby>XXX<rt>p<span id=i style='display:inline-block;width:6px;height:6px'></span>p</rt></ruby>Y</div>"
         "<div id=d>Y<ruby>XX<rt>p<span id=h style='line-height:40px'>p</span></rt></ruby>Y</div>"
         "<div id=e>Y<ruby style='ruby-position:inter-character'>XX<rt>p<span id=v>p</span></rt></ruby>Y</div>"
         "<div id=f>Y<ruby>XXXXX<rt>p<span style='display:contents;white-space-collapse:preserve'>p  p</span><span id=q>p</span>"
         "</rt></ruby>Y</div>",
      std::string(kBase) + "rt{ruby-align:start}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 80, 10));
  EXPECT_EQ(l.at(p.el("#s")), R(30, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#s2")), R(30, 29, 24, 14));
  EXPECT_EQ(l.at(p.el("#i")), R(30, 62, 6, 6));
  // A box in an annotation stands in its content area, where line-height does not apply: the track stays 10px.
  EXPECT_EQ(l.at(p.el("#d")).h, px(30));
  EXPECT_EQ(l.at(p.el("#h")), R(30, 90, 10, 10));
  // In an inter-character annotation, a column beside its bases (60px), a span is down the column, its second glyph.
  EXPECT_EQ(l.at(p.el("#v")), R(60, 130, 10, 10));
  // Text of a display: contents element is in its own white space (in an anonymous box): its two spaces are kept, so
  // q is after "p", "p  p", at 70px.
  EXPECT_EQ(l.at(p.el("#q")), R(70, 140, 10, 10));
}

// The atomic inlines of a block are laid out in document order, an annotation's among them: here one in the base (j),
// one in the annotation (i) and one after the ruby (k), each where its own box is. j is 10px square on the base's
// baseline (26px: the 10px track, then 16px of ascent), from 40px; i 6px square on the annotation's (8px), from 30px;
// k 4px square on the line's, after the 30px column at 50px.
TEST(Ruby, AtomicInlinesInABaseAndItsAnnotationKeepTheirOrder) {
  Page p("<div id=a>Y<ruby id=r>X<span id=j style='display:inline-block;width:10px;height:10px'></span>"
         "<rt>p<span id=i style='display:inline-block;width:6px;height:6px'></span></rt></ruby>"
         "<span id=k style='display:inline-block;width:4px;height:4px'></span>Y</div>",
      std::string(kBase) + "rt{ruby-align:start}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(30));
  EXPECT_EQ(l.at(p.el("#j")), R(40, 16, 10, 10));
  EXPECT_EQ(l.at(p.el("#i")), R(30, 2, 6, 6));
  EXPECT_EQ(l.at(p.el("#k")), R(50, 22, 4, 4));
}

// A ruby in a base takes nothing from the ruby it is in: an atomic inline of each, in every order, is where it is with the
// base's text and no ruby round it.
TEST(Ruby, ARubyInABaseLeavesTheAtomicInlinesOfTheOneItIsIn) {
  const std::string box = "style='display:inline-block;width:4px;height:4px'></span>", i = "<span id=i " + box, j = "<span id=j " + box,
      k = "<span id=k " + box;
  const std::string base = "<span id=b style='display:ruby-base'>", inner = "<ruby>", note = "<rt>p" + i + "</rt>";
  struct Case {
    std::string before, base, after, rest = ""; // `rest` is in the base past the ruby there
  };
  const Case cases[] = {
      {note, "X" + j, ""}, // an annotation first is of an empty base before it
      {"", "X" + j, note},
      {base + "X</span>" + note, "X" + j, "<rt>q</rt>"},
      {"", j + "X", note + k},
      {"", "X", note, j},
      {"", "X<rt>q</rt>", note, j},
  };
  for (const Case & c : cases) {
    Laid l[2];
    Rect at[2][3];
    for (int nested = 0; nested < 2; nested++) {
      Page p("<div>Y<ruby>" + c.before + base + (nested ? inner : "") + c.base + (nested ? "</ruby>" : "") + c.rest + "</span>" + c.after + "</ruby>" +
                 (c.after.find("id=k") == std::string::npos ? k : "") + "Y</div>",
          kBase, false, true);
      Context cx(p, false);
      ASSERT_NO_FATAL_FAILURE(lay(l[nested], cx)) << c.before << c.base << c.after;
      EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
      at[nested][0] = l[nested].at(p.el("#i"));
      at[nested][1] = l[nested].at(p.el("#j"));
      at[nested][2] = l[nested].at(p.el("#k"));
      EXPECT_EQ(at[nested][0].w, px(4));
      EXPECT_EQ(at[nested][1].w, px(4));
    }
    for (int n = 0; n < 3 && c.base.find("<rt>") == std::string::npos; n++) { // (an annotation without its ruby is another base's)
      EXPECT_EQ(at[1][n], at[0][n]) << n << ": " << c.before << c.base << c.after;
    }
  }
}

// An empty inline box that ends the inline box before a ruby is in that box and before the ruby, whatever the ruby box beside
// it is: nothing moves.
TEST(Ruby, AnEmptyInlineBoxBeforeARubyIsBeforeIt) {
  const char * const empties[] = {"<b></b>", "<b></b><b><i></i></b>", "<i style='display:contents'><b></b></i>"};
  const char * const rubies[] = {"<ruby id=r>X</ruby>", "<ruby id=r>X<rt>p</rt></ruby>", "<span id=r style='display:ruby-base'>X</span>",
      "<span id=r style='display:ruby-text'>p</span>", "<ruby id=r><b></b>X<rt>p</rt></ruby>"};
  for (const char * ruby : rubies) {
    Rect want;
    for (int n = -1; n < 3; n++) {
      const std::string empty = n < 0 ? "" : empties[n];
      Page p("<div>Y<span id=s>X" + empty + "</span>" + ruby + "Y</div>", kBase, false, true);
      Context cx(p, false);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << empty << ruby;
      EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
      EXPECT_EQ(l.at(p.el("#s")).x, px(20)) << empty << ruby;
      EXPECT_EQ(l.at(p.el("#s")).w, px(20)) << empty << ruby;
      if (n < 0) {
        want = l.at(p.el("#r"));
      }
      EXPECT_EQ(l.at(p.el("#r")), want) << empty << ruby;
    }
  }
}

// The same in an annotation, before a nested ruby of an empty base and after it.
TEST(Ruby, AnEmptyInlineBoxBesideANestedRubyMovesNothing) {
  const char * const empties[] = {"<b></b>", "<b><i></i></b>", "<div class=k></div>"};
  Rect want;
  for (int n = -1; n < 6; n++) {
    const std::string empty = n < 0 ? "" : empties[n % 3];
    Page p("<div>Y<ruby>XX<rt id=t>p" + (n < 3 ? empty : "") + "<span id=s style='display:ruby-text'>q</span>" + (n < 3 ? "" : empty) + "</rt></ruby>Y</div>",
        std::string(kBase) + ".k{display:block ruby}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << n;
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    want = n < 0 ? l.at(p.el("#s")) : want;
    EXPECT_EQ(l.at(p.el("#s")), want) << n;
    EXPECT_EQ(l.at(p.el("#t")), R(20, 10, 40, 10)) << n;
  }
  EXPECT_EQ(want, R(40, 0, 10, 10));
}

// An annotation's margin box spans its column (CSS Ruby 1, 3.1.1): with 3px inline margins its box is 34px of the 40px
// column, from 23px; its 2px padding puts its text (from the start, `ruby-align: start`) at 25px. An annotation container
// shifted by vertical-align moves nothing: the annotations stand against their base (CSS Ruby 1, "Block-axis Interlinear
// Layout"), as unshifted.
TEST(Ruby, AnAnnotationsEdgesAreInItsColumn) {
  Page p("<div id=a>Y<ruby>XX<rt id=t style='padding:0 2px;margin:0 3px;ruby-align:start'><span id=s>pp</span></rt></ruby>Y"
         "</div><div id=b>Y<ruby><rb id=b2>XX</rb><rtc style='display:ruby-text-container;vertical-align:3px'><rt id=t2>pp</rt>"
         "</rtc></ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t")), R(23, 0, 34, 10));
  EXPECT_EQ(l.at(p.el("#s")), R(25, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#b")).h, px(30));
  EXPECT_EQ(l.at(p.el("#b2")), R(20, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#t2")), R(20, 30, 40, 10));
}

// Merged annotations (CSS Ruby 1, 4.2) hold inline boxes as any: "p" and the span's "pp" in t1, then t2's "p", 40px over
// the 40px column, the span from 30px.
TEST(Ruby, MergedAnnotationsHoldInlineBoxes) {
  Page p("<div id=a>Y<ruby style='ruby-merge:merge'><rb>X</rb><rb>X</rb><rt id=t1>p<span id=s1>pp</span></rt><rt id=t2>p</rt>"
         "</ruby>Y</div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t1")), R(20, 0, 30, 10));
  EXPECT_EQ(l.at(p.el("#s1")), R(30, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#t2")), R(50, 0, 10, 10));
}

// A nested ruby's bases are inline boxes in its annotation in their own styles: a span in a nested base is over its
// text (as Ruby.NestedRuby's base, 50px, 20px), and a base with 1px letter-spacing is 22px, the annotation's "p" after
// it at 72px. A ruby in a span in the annotation is nested in it as one directly in it.
TEST(Ruby, NestedRubyInItsOwnStyles) {
  Page p("<div id=a>Y<ruby>XXXX<rt>p<ruby><rb><span id=s>pp</span></rb><rt id=u>q</rt></ruby>p</rt></ruby>Y</div>"
         "<div id=b>Y<ruby>XXXX<rt>p<ruby><rb id=nb style='letter-spacing:1px'>pp</rb><rt>q</rt></ruby><span id=e>p</span></rt>"
         "</ruby>Y</div>"
         "<div id=c>Y<ruby>XXXX<rt>p<span id=w><ruby><rb id=wb>pp</rb><rt id=wu>q</rt></ruby></span></rt></ruby>Y</div>",
      std::string(kBase) + "rt rt{font-size:6px} rt{ruby-align:start}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#s")), R(30, 6, 20, 10));
  EXPECT_EQ(l.at(p.el("#u")), R(30, 0, 20, 6));
  EXPECT_EQ(l.at(p.el("#nb")), R(30, 42, 22, 10));
  EXPECT_EQ(l.at(p.el("#e")), R(52, 42, 10, 10));
  // A ruby in an inline box in the annotation is nested in it too.
  EXPECT_EQ(l.at(p.el("#c")).h, px(36));
  EXPECT_EQ(l.at(p.el("#w")), R(30, 78, 20, 10));
  EXPECT_EQ(l.at(p.el("#wb")), R(30, 78, 20, 10));
  EXPECT_EQ(l.at(p.el("#wu")), R(30, 72, 20, 6));
}
// An annotation's own vertical-align moves it off its annotation container's baseline (CSS Inline 3, 4.2; CSS Ruby 1,
// "Styling Ruby Boxes" leaves an annotation an inline box), the track growing to hold it, and its block-axis margin,
// border and padding are in its container's height ("Block-axis Interlinear Layout": the annotation container holds its
// annotations' margin boxes). A box in an annotation or in a nested ruby is set off its baseline the same way. The
// geometry: 20px Ahem, a 10px annotation (8px ascent, 2px descent) over a 40px base on a 20px line.
TEST(Ruby, VerticalAlignAndBlockEdgesInAnAnnotation) {
  struct Case {
    const char * body;
    Rect line, ruby, annotation, inner;
  };
  const Case cases[] = {
      {"<ruby id=r>XX<rt id=t><span id=s>pp</span></rt></ruby>", R(0, 0, 1280, 30), R(20, 10, 40, 20), R(20, 0, 40, 10),
          R(30, 0, 20, 10)},
      {"<ruby id=r>XX<rt id=t style='vertical-align:3px'><span id=s>pp</span></rt></ruby>", R(0, 0, 1280, 33),
          R(20, 13, 40, 20), R(20, 0, 40, 10), R(30, 0, 20, 10)},
      {"<ruby id=r>XX<rt id=t style='vertical-align:-3px'><span id=s>pp</span></rt></ruby>", R(0, 0, 1280, 33),
          R(20, 13, 40, 20), R(20, 3, 40, 10), R(30, 3, 20, 10)},
      {"<ruby id=r style='ruby-position:under'>XX<rt id=t style='vertical-align:3px'><span id=s>pp</span></rt></ruby>",
          R(0, 0, 1280, 33), R(20, 0, 40, 20), R(20, 20, 40, 10), R(30, 20, 20, 10)},
      {"<ruby id=r>XX<rt id=t style='margin:2px 0'><span id=s>pp</span></rt></ruby>", R(0, 0, 1280, 34), R(20, 14, 40, 20),
          R(20, 2, 40, 10), R(30, 2, 20, 10)},
      {"<ruby id=r>XX<rt id=t style='border-bottom:1px solid;padding-top:2px;margin-top:4px'><span id=s>pp</span></rt></ruby>",
          R(0, 0, 1280, 37), R(20, 17, 40, 20), R(20, 4, 40, 13), R(30, 6, 20, 10)},
      {"<ruby id=r>XX<rt id=t>p<span id=s style='vertical-align:2px'>p</span></rt></ruby>", R(0, 0, 1280, 32),
          R(20, 12, 40, 20), R(20, 2, 40, 10), R(40, 0, 10, 10)},
  };
  for (const Case & k : cases) {
    Page p(std::string("<div id=a>Y") + k.body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), k.line) << k.body;
    EXPECT_EQ(l.at(p.el("#r")), k.ruby) << k.body;
    EXPECT_EQ(l.at(p.el("#t")), k.annotation) << k.body;
    EXPECT_EQ(l.at(p.el("#s")), k.inner) << k.body;
  }
  // In a nested ruby: a box of its annotation, and its base, are set off their baselines too.
  for (const auto & [body, height] : {
           std::pair<const char *, int>{"<ruby>XX<rt>p<ruby>X<rt><span>p</span></rt></ruby></rt></ruby>", 40},
           {"<ruby>XX<rt>p<ruby>X<rt><span style='vertical-align:3px'>p</span></rt></ruby></rt></ruby>", 43},
           {"<ruby>XX<rt>p<ruby><rb style='vertical-align:3px'>X</rb><rt>q</rt></ruby></rt></ruby>", 43},
           // A box's edges in an annotation whose bounds take them (`line-fit-edge: text`): the track holds them.
           {"<ruby>XX<rt>p<span style='line-fit-edge:text;padding:3px 0'>p</span></rt></ruby>", 36},
           {"<ruby>XX<rt>p<span style='line-fit-edge:text;margin:3px 0'>p</span></rt></ruby>", 36}}) {
    Page p(std::string("<div id=a>Y") + body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, height)) << body;
  }
}

// Content that reaches past the content area of its ruby base or annotation: the annotation stands outside the taller
// content of its base, and an annotation's track grows to hold its taller content, as in Chromium. A base's own block
// margin, border and padding do not move its annotation or grow the line, as in both pinned browsers, where the text has
// the base container hold its bases' margin boxes.
TEST(Ruby, ContentPastABaseOrAnAnnotationGrowsTheirs) {
  struct Case {
    const char * body;
    Rect line, annotation, inner;
  };
  const Case cases[] = {
      {"<ruby>XX<rt id=t>p<span id=s style='font-size:20px'>p</span></rt></ruby>", R(0, 0, 1280, 40), R(20, 8, 40, 10),
          R(35, 0, 20, 20)},
      {"<ruby>XX<rt id=t>p<span id=s style='display:inline-block;width:4px;height:20px'></span></rt></ruby>",
          R(0, 0, 1280, 42), R(20, 12, 40, 10), R(43, 0, 4, 20)},
      {"<ruby>X<span id=s style='font-size:30px'>X</span><rt id=t>pp</rt></ruby>", R(0, 0, 1280, 40), R(20, 0, 50, 10),
          R(40, 10, 30, 30)},
      {"<ruby><rb id=s style='padding:3px 0'>X</rb><rt id=t>p</rt></ruby>", R(0, 0, 1280, 30), R(20, 0, 20, 10),
          R(20, 7, 20, 26)},
      {"<ruby><rb id=s style='margin:3px 0'>X</rb><rt id=t>p</rt></ruby>", R(0, 0, 1280, 30), R(20, 0, 20, 10),
          R(20, 10, 20, 20)},
      {"<ruby>X<span id=s style='display:inline-block;width:20px;height:30px'></span><rt id=t>pp</rt></ruby>",
          R(0, 0, 1280, 44), R(20, 0, 40, 10), R(40, 10, 20, 30)},
  };
  for (const Case & k : cases) {
    Page p(std::string("<div id=a>Y") + k.body + "Y</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#a")), k.line) << k.body;
    EXPECT_EQ(l.at(p.el("#t")), k.annotation) << k.body;
    EXPECT_EQ(l.at(p.el("#s")), k.inner) << k.body;
  }
}
// An atomic inline first in a ruby base that is spread in a wider column and starts its line is where its glyph is: the
// room before it (CSS Ruby 1, 4.3, `ruby-align`) comes before the object as before a letter. A 20px object under an
// 80px annotation: `start` leaves it at the column's start, `space-around` and `center` put it past the room before it.
TEST(Ruby, AnAtomicInlineFirstInASpreadBaseIsAtItsGlyph) {
  const std::pair<const char *, int> cases[] = {{"start", 0}, {"space-around", 30}, {"center", 30}};
  for (const auto & [align, x] : cases) {
    Page p(std::string("<div><ruby style='ruby-align:") + align +
               "'><span id=s style='display:inline-block;width:20px;height:16px'></span><rt>pppppppp</rt></ruby>Y</div>",
        kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << align << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#s")).x, x * 64) << align;
  }
  // With a letter after it, and not at its line's start: the object and the letter move together. The annotation hangs
  // 5px over each Y, so the column is 70px, from the ruby's 20.
  const std::pair<const char *, int> after[] = {{"start", 20}, {"center", 35}, {"space-around", 35}, {"space-between", 35}};
  for (const auto & [align, x] : after) {
    Page p(std::string("<div>Y<ruby style='ruby-align:") + align +
               "'><span id=s style='display:inline-block;width:20px;height:16px'></span><span id=x>X</span><rt>pppppppp</rt>"
               "</ruby>Y</div>",
        kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << align << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#s")).x, x * 64) << align;
    EXPECT_EQ(l.at(p.el("#x")).x, (x + 20) * 64) << align;
  }
}
// A base with no text in a nested ruby (CSS Ruby 1, 2.3.2's anonymous empty base, or one its annotation's white space
// processing removes) is an object of no advance in the annotation, as one of the paragraph is, its annotation over it.
TEST(Ruby, ANestedRubyOfAnEmptyBase) {
  struct Case {
    const char * body;
    const char * style;
    int x;
  };
  const Case cases[] = {
      {"<ruby>XX<rt id=t>p<span id=s style='display:ruby-text'>q</span></rt></ruby>", "", 40},
      {"<ruby>XX<rt id=t><span id=s style='display:ruby-text'>q</span></rt></ruby>", "", 35},
      // The empty base before the text it is in.
      {"<ruby>XX<rt id=t><span id=s style='display:ruby-text'>q</span>p</rt></ruby>", "", 30},
      {"<ruby>XX<rt id=t>p<ruby><rb>X</rb><rb>\n</rb><rt>q</rt><rt id=s>q</rt></ruby></rt></ruby>",
          "div,rt{white-space-collapse:preserve-breaks}", 45},
  };
  for (const Case & k : cases) {
    Page p(std::string("<div id=a>Y") + k.body + "Y</div>", std::string(kBase) + k.style, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    // The line grows by the nested annotation's track over the annotation's, over the base.
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 40)) << k.body;
    EXPECT_EQ(l.at(p.el("#t")), R(20, 10, 40, 10)) << k.body;
    EXPECT_EQ(l.at(p.el("#s")), R(k.x, 0, 10, 10)) << k.body;
  }
}
// An annotation's own text rules are its own, not the base paragraph's (CSS Text 3, 4: `tab-size` is the element's): a
// preserved tab in an `rt` of tab-size 2 goes to a stop every two of the block container's 20px spaces (not the
// paragraph's eight).
TEST(Ruby, AnAnnotationsTextRulesAreItsOwn) {
  const std::pair<const char *, int> cases[] = {{"tab-size:2", 50}, {"tab-size:4", 90}};
  for (const auto & [rule, width] : cases) {
    Page p(std::string("<div>Y<ruby>X<rt id=t style='white-space-collapse:preserve;") + rule + "'><span id=s>p\tp</span></rt></ruby>Y</div>",
        kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << rule << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#s")).w, width * 64) << rule;
  }
}

// An atomic inline in an inter-character annotation (CSS Ruby 1, 4.1: vertical-rl, "laid out exactly like inline
// blocks") is an object of its column: its margin box's height along it and width across it, centered across it, on the
// annotation's central baseline. The column after "XX" is at 60px, 10px wide with 10px text, centered on the base's
// 20px. A 4x6 box between two "p" makes it 26px, 3px over the line's top; its margins are its own physical sides (in a
// right-to-left block and annotation too); a 30px-wide box widens the column and the annotation's box, which is its
// column; a smaller font's inline-block is centered; vertical-align raises it across, toward the right.
TEST(Ruby, AnAtomicInlineInAnInterCharacterAnnotation) {
  struct Case {
    const char * body;
    Rect atom, annotation, after;
  };
  const std::string box = "<span id=i style='display:inline-block;width:4px;height:6px";
  const std::string open = "<div>Y<ruby id=r>XX<rt id=t>", close = "</rt></ruby><span id=y>Y</span></div>";
  const Case cases[] = {
      {"p@'></span>p", R(63, 10, 4, 6), R(60, 0, 10, 26), R(70, 3, 20, 20)},
      {"@;margin:1px 2px 3px 4px'></span>", R(64, 6, 4, 6), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      {"p<span id=i style='display:inline-block;width:30px;height:6px'></span>", R(60, 12, 30, 6), R(60, 0, 30, 20),
          R(90, 0, 20, 20)},
      {"p<span id=i style='display:inline-block;font-size:6px;line-height:1'>p</span>", R(62, 12, 6, 6), R(60, 0, 10, 20),
          R(70, 0, 20, 20)},
      {"@;vertical-align:2px'></span>p", R(65, 2, 4, 6), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      {"p@;writing-mode:vertical-lr;margin-left:1px'></span>", R(63.5, 12, 4, 6), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      {"<span id=i style='display:inline-block'>pp</span>", R(60, 0, 10, 20), R(60, 0, 10, 20), R(70, 0, 20, 20)},
  };
  for (const Case & k : cases) {
    std::string body = k.body;
    size_t at = body.find('@');
    if (at != std::string::npos) {
      body.replace(at, 1, box);
    }
    Page p(open + body + close, std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#i")), k.atom) << body;
    EXPECT_EQ(l.at(p.el("#t")), k.annotation) << body;
    EXPECT_EQ(l.at(p.el("#y")), k.after) << body;
  }
  // In a right-to-left block, the column is left of nothing and its margins are still its physical sides.
  for (const char * dir : {"<div dir=rtl>Y<ruby id=r>XX<rt id=t>", "<div dir=rtl>Y<ruby id=r>XX<rt id=t style='direction:rtl'>"}) {
    Page p(std::string(dir) + "p" + box + ";margin:1px 2px 3px 4px'></span>" + close,
        std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#i")), R(1254, 1, 4, 6)) << dir;
    EXPECT_EQ(l.at(p.el("#t")), R(1250, 0, 10, 20)) << dir;
  }
}

// An element directly in an inter-character annotation container keeps the container's writing mode (CSS Ruby 1, 4.1),
// the anonymous annotation box round it being vertical-rl; and an atomic inline in a ruby nested in the column, in its
// base or its annotation, is in the column too.
TEST(Ruby, AtomicInlinesInAnAnonymousAndANestedAnnotation) {
  const std::string box = "<span id=i style='display:inline-block;width:4px;height:6px'></span>";
  struct Case {
    std::string body;
    Rect atom;
  };
  const Case cases[] = {
      {"<rtc>" + box + "</rtc>", R(63, 7, 4, 6)},
      {"<rt>p<ruby>q<rt>" + box + "</rt></ruby></rt>", R(73, 12, 4, 6)},
      {"<rt><ruby>p" + box + "<rt>r</rt></ruby></rt>", R(63, 12, 4, 6)},
  };
  for (const Case & k : cases) {
    Page p("<div>Y<ruby>XX" + k.body + "</ruby>Y</div>", std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    EXPECT_EQ(l.at(p.el("#i")), k.atom) << k.body;
  }
}

// An inter-character annotation is as tall as its content wants, and never wraps: an atomic inline in it is at its
// max-content size whatever the block's height (a vertical one, "p p" in a 15px block) and whatever the block's width (a
// horizontal one, 27 characters in a 200px block), on the first line too; and the block's min-content and max-content
// widths hold the column as wide as it.
TEST(Ruby, AtomicInlinesInAnInterCharacterColumnAreSizedForTheColumn) {
  struct Case {
    const char * sheet;
    const char * body;
    Rect atom;
  };
  const Case cases[] = {
      {"", "<div style='height:15px'>Y<ruby>XX<rt><span id=i style='display:inline-block;white-space:normal'>p p</span></rt></ruby></div>",
          R(60, 0, 10, 30)},
      {"div::first-line{color:red}",
          "<div style='height:15px'>Y<ruby>XX<rt><span id=i style='display:inline-block;white-space:normal'>p p</span></rt></ruby></div>",
          R(60, 0, 10, 30)},
      {"",
          "<div style='width:200px'>Y<ruby>XX<rt><span id=i style='display:inline-block;writing-mode:horizontal-tb;"
          "white-space:normal'>pppppppppppppp pppppppppppp</span></rt></ruby></div>",
          R(60, 5, 270, 10)},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + "ruby{ruby-position:inter-character}" + k.sheet, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#i")), k.atom) << k.body;
  }
  const char * body = "XX<rt><span style='display:inline-block;width:30px;height:6px;margin:0 3px'></span></rt></ruby>Y</div>";
  Page p(std::string("<div id=m style='width:min-content'>Y<ruby>") + body + "<div id=x style='width:max-content'>Y<ruby>" + body,
      std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#m")).w, px(116));
  EXPECT_EQ(l.at(p.el("#x")).w, px(116));
  // A horizontal one is laid out at one width, so it asks no less of a block's min-content width than of its
  // max-content one: "pp pp" is 50px in both.
  const char * flat = "XX<rt><span style='display:inline-block;writing-mode:horizontal-tb;white-space:normal'>pp pp</span></rt></ruby></div>";
  Page q(std::string("<div id=m style='width:min-content'><ruby>") + flat + "<div id=x style='width:max-content'><ruby>" + flat,
      std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
  Context cq(q, false);
  Laid lq;
  ASSERT_NO_FATAL_FAILURE(lay(lq, cq));
  EXPECT_TRUE(cq.refused.features.empty()) << all(cq);
  EXPECT_EQ(lq.at(q.el("#m")).w, px(90));
  EXPECT_EQ(lq.at(q.el("#x")).w, px(90));
}

// The annotation and the boxes in it have their edges on their own sides in the column (markup computes its
// writing-mode vertical-rl): a span's padding-left is its block end, across it, past the column's 10px, and its
// padding-top its inline start, down it; the annotation's padding-top, margin-bottom and padding-right are in the
// column's length and width.
TEST(Ruby, EdgesInAnInterCharacterAnnotation) {
  struct Case {
    const char * body;
    Rect span, annotation, after;
  };
  const Case cases[] = {
      {"<rt id=t>p<span id=i style='padding-left:1px'>p</span></rt>", R(59, 10, 11, 10), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      // The annotation box's own left side, its column's block end: its text stands right of the padding, border or
      // margin, and its border box leaves the margin out.
      {"<rt id=t style='padding-left:3px'><span id=i>p</span></rt>", R(63, 5, 10, 10), R(60, 0, 13, 20), R(73, 0, 20, 20)},
      {"<rt id=t style='border-left:solid 2px'><span id=i>p</span></rt>", R(62, 5, 10, 10), R(60, 0, 12, 20), R(72, 0, 20, 20)},
      {"<rt id=t style='margin-left:4px'><span id=i>p</span></rt>", R(64, 5, 10, 10), R(64, 0, 10, 20), R(74, 0, 20, 20)},
      {"<rt id=t style='margin-left:-1px'><span id=i>p</span></rt>", R(59, 5, 10, 10), R(59, 0, 10, 20), R(69, 0, 20, 20)},
      {"<rt id=t style='margin-left:1px;padding-left:2px;padding-right:5px'><span id=i>p</span></rt>", R(63, 5, 10, 10),
          R(61, 0, 17, 20), R(78, 0, 20, 20)},
      {"<rt id=t>p<span id=i style='padding-top:1px'>p</span></rt>", R(60, 10, 10, 11), R(60, 0, 10, 21), R(70, 0.5, 20, 20)},
      {"<rt id=t style='margin-right:2px;padding-right:3px;padding-top:1px;margin-bottom:2px'><span id=i>p</span></rt>",
          R(60, 0, 0, 0), R(60, 0, 13, 18), R(75, 0, 20, 20)},
      {"<rt id=t style='border-top:solid 2px;padding-bottom:3px;border-right:solid 1px'><span id=i>pp</span></rt>",
          R(60, 0, 0, 0), R(60, 0, 11, 25), R(71, 2.5, 20, 20)},
      {"<rtc><em id=i style='padding:1px 2px 3px 4px;margin-top:5px'>p</em></rtc>", R(56, 5.5, 16, 14), R(0, 0, 0, 0),
          R(70, 0, 20, 20)},
  };
  for (const Case & k : cases) {
    Page p(std::string("<div>Y<ruby>XX") + k.body + "</ruby><span id=y>Y</span></div>",
        std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << all(cx);
    if (k.span.w) {
      EXPECT_EQ(l.at(p.el("#i")), k.span) << k.body;
    }
    if (k.annotation.w) {
      EXPECT_EQ(l.at(p.el("#t")), k.annotation) << k.body;
    }
    EXPECT_EQ(l.at(p.el("#y")), k.after) << k.body;
  }
}

// A ruby base box that holds no text (`<rb></rb>`), beside others: it has its column, as an anonymous empty base has.
TEST(Ruby, AnEmptyBaseBoxBesideOthers) {
  for (const char * merge : {"separate", "merge"}) {
    Page p("<div>Y<ruby><rb>XX</rb><rb id=e style='padding:0 3px;border:solid 1px'></rb><rt>p</rt><rt id=t>qqqq</rt></ruby>"
           "<ruby><rb id=f></rb><rb>X</rb><rt id=u>pp</rt><rt>r</rt></ruby>Y</div>",
        std::string(kBase) + "ruby{ruby-merge:" + merge + "}", false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#t")).w, px(40)) << merge;
    EXPECT_GT(l.at(p.el("#e")).h, 0) << merge;
    EXPECT_EQ(l.at(p.el("#u")).w, px(20)) << merge;
  }
}

// A forced break inside a base of a merged annotation whose text can wrap divides only that base's own text (CSS Ruby 1,
// "Breaking Within Bases"): each later sibling's goes to the line its base is on, however long it is.
TEST(Ruby, AWrappableMergedAnnotationDividedByAForcedBreakStaysWithItsBases) {
  Page p("<div id=a><ruby style='ruby-merge:merge'><rb>XXXXXXXX<br>XXXXXXXX</rb><rb id=b>X</rb><rt id=t style='white-space:normal'>"
         "p p p p p</rt><rt id=u style='white-space:normal'>q q q q q q q q q q q q q q q q q q q q</rt></ruby></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  EXPECT_EQ(l.at(p.el("#t")), R(0, 0, 95, 40));
  EXPECT_EQ(l.at(p.el("#u")), R(50, 30, 390, 10));
  EXPECT_EQ(l.at(p.el("#b")), R(290, 40, 150, 20));
}

// A nested ruby in an annotation that is divided with its base stands where its text goes, on either of the lines: the
// annotation "p p p p p p" is divided "p p p" and "p p p", 160px of base each, and a nested "p" is on the line its
// letter is on, its "r" over it. In a merged annotation the divided sibling's text follows "qqqq" in the track, and a
// merged nested ruby's second annotation follows its first.
TEST(Ruby, ANestedRubyInADividedAnnotation) {
  struct Case {
    const char * body;
    const char * id;
    Rect nested, text;
  };
  const char * const wrap = "<ruby><rb>XXXXXXXX<br>XXXXXXXX</rb><rt style='white-space:normal'>";
  const std::string merged = "<ruby style='ruby-merge:merge'><rb>X</rb><rb>XXXXXXXX<br>XXXXXXXX</rb><rt>qqqq</rt>"
                             "<rt style='white-space:normal'>";
  const std::string nested = "<ruby id=n>p<rt id=m>r</rt></ruby>";
  const Case cases[] = {
      {"first", "#n", R(55, 10, 10, 10), R(55, 0, 10, 10)},
      {"second", "#n", R(75, 50, 10, 10), R(75, 40, 10, 10)},
      {"merged, first", "#n", R(85, 10, 10, 10), R(85, 0, 10, 10)},
      {"merged, second", "#n", R(75, 50, 10, 10), R(75, 40, 10, 10)},
  };
  const std::string bodies[] = {
      wrap + nested + " p p p p p</rt></ruby>",
      wrap + std::string("p p p p ") + nested + " p</rt></ruby>",
      merged + nested + " p p p p p</rt></ruby>",
      merged + "p p p p " + nested + " p</rt></ruby>",
  };
  for (size_t i = 0; i < 4; i++) {
    Page p("<div id=a>" + bodies[i] + "</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cases[i].body << ": " << all(cx);
    EXPECT_EQ(l.rects[p.el("#n")], std::vector<Rect>{cases[i].nested}) << cases[i].body;
    EXPECT_EQ(l.rects[p.el("#m")], std::vector<Rect>{cases[i].text}) << cases[i].body;
  }
}

// A merged nested ruby's second annotation holds a ruby of its own: its boxes are found after the first one's text in
// the track, "qqq".
TEST(Ruby, ARubyNestedInALaterMergedNestedAnnotation) {
  Page p("<div id=a><ruby>XXXXXXXX<rt>p p <ruby style='ruby-merge:merge'><rb>p</rb><rb>p</rb><rt>qqq</rt>"
         "<rt><ruby id=n>s<rt id=m>t</rt></ruby></rt></ruby></rt></ruby></div>",
      kBase, false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
  // "p p " and a 40px column for "qqq" and "s", centered over 160px: the column from 80px, "s" after "qqq".
  EXPECT_EQ(l.rects[p.el("#n")], std::vector<Rect>{R(110, 10, 10, 10)});
  EXPECT_EQ(l.rects[p.el("#m")], std::vector<Rect>{R(110, 0, 10, 10)});
}

// CSS Ruby 1, "Hiding Annotations": a base and an annotation that hold a picture each have no text that is the same. White space
// around them is none; where atomic inlines hold text, that is what is compared.
TEST(Ruby, AnAtomicInlineOverAnotherIsNotHidden) {
  const std::string sheet = std::string(kBase) + ".m,.a{display:inline-block;vertical-align:top;width:20px;height:20px} .a{width:10px;height:10px}";
  for (const char * k : {"", " "}) {
    Page p("<div id=a><ruby>" + std::string(k) + "<span class=m id=m></span>" + k + "<rt id=t>" + k + "<span class=a id=k></span>" + k + "</rt></ruby></div>", sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    ASSERT_EQ(l.rects.count(p.el("#k")), 1u) << "[" << k << "]";
    EXPECT_EQ(l.at(p.el("#k")).w, 640) << "[" << k << "]";
    EXPECT_LT(l.at(p.el("#k")).y, l.at(p.el("#m")).y) << "[" << k << "]";
  }
  for (const char * text : {"X", "p"}) {
    Page p("<div id=a><ruby><span class=m>X</span><rt id=t><span class=a>" + std::string(text) + "</span></rt></ruby></div>", sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.rects.count(p.el("#t")) != 0, std::string(text) != "X") << text;
  }
  for (const char * text : {"X", "p"}) { // beside a picture that has none
    Page p("<div id=a><ruby><span class=m></span>X<rt id=t>" + std::string(text) + "</rt></ruby></div>", sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.rects.count(p.el("#t")) != 0, std::string(text) != "X") << text;
  }
}

// CSS Ruby 1, "Hiding Annotations": an annotation is hidden where it "has the exact same text content as its base". The text of
// an annotation nested in either is content of it, whether it is seen or not; what has no box is not.
TEST(Ruby, TheTextOfANestedAnnotationIsContentOfWhatItIsIn) {
  struct Row {
    const char * base, * annotation;
    bool shown;
  } rows[] = {
      {"XXX", "XXX", false},
      {"<ruby>XXX<rt>pp</rt></ruby>", "XXX", true},
      {"<ruby>XX<rt>X</rt></ruby>", "XXX", false},
      {"<ruby>XX<rt>X</rt></ruby>", "XX", true},
      {"<ruby>XXX<rt></rt></ruby>", "XXX", false},
      {"<ruby>XXX<rt> </rt></ruby>", "XXX", true},
      {"<ruby>XXX<rt style='visibility:collapse'>pp</rt></ruby>", "XXX", true},
      {"<ruby>XXX<rt style='visibility:hidden'>pp</rt></ruby>", "XXX", true},
      {"<ruby>XXX<rt style='display:none'>pp</rt></ruby>", "XXX", false},
      {"<ruby>XXX<rt>XXX</rt></ruby>", "XXX", true},
      {"<ruby>XXX<rt>p<b>p</b></rt></ruby>", "XXX", true},
      {"XXX", "<ruby>XXX<rt>pp</rt></ruby>", true},
      {"<ruby>XXX<rt>pp</rt></ruby>", "<ruby>XXX<rt>pp</rt></ruby>", false},
      {"<ruby>XXX<rt>pp</rt></ruby>", "<ruby>XXX<rt>pq</rt></ruby>", true},
      {"XX<span style='visibility:hidden'>X</span>", "XXX", false},
      {"XXX<span style='visibility:hidden'>X</span>", "XXX", true},
      {"XXX<span style='display:none'>X</span>", "XXX", false},
  };
  for (const Row & row : rows) {
    Page p((std::string("<p id=p><ruby id=r>") + row.base + "<rt id=t>" + row.annotation + "</rt></ruby></p>").c_str(),
        "body{margin:0;font:20px/60px Ahem}rt{font-size:10px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.rects.count(p.el("#t")) != 0, row.shown) << row.base << " / " << row.annotation;
  }
}

// An annotation that is not divided (it does not wrap, or its base is on one line) keeps the boxes of a ruby nested in
// it where the text is.
TEST(Ruby, ANestedRubyInAnAnnotationThatIsNotDivided) {
  struct Case {
    const char * body;
    Rect nested, text;
  };
  const Case cases[] = {
      {"<ruby style='ruby-merge:merge'><rb>XXXXXXXX<br></rb><rb>X</rb><rt>pp</rt><rt style='white-space:normal'>p "
       "<ruby id=n>p<rt id=m>r</rt></ruby> p</rt></ruby>",
          R(20, 50, 10, 10), R(20, 40, 10, 10)},
      {"<ruby><rb>XXXXXXXX</rb><br></ruby><ruby style='ruby-merge:merge'><rb>X</rb><rb>X</rb><rt>pp</rt>"
       "<rt style='white-space:normal'>p <ruby id=n>p<rt id=m>r</rt></ruby> p</rt></ruby>",
          R(40, 30, 10, 10), R(40, 20, 10, 10)},
      // One that does not wrap is whole on its base's first piece, whatever divides the base.
      {"<ruby><rb>XXXXXXXX<br>XXXXXXXX</rb><rt>p p <ruby id=n>p<rt id=m>r</rt></ruby> p</rt></ruby>", R(85, 10, 10, 10),
          R(85, 0, 10, 10)},
  };
  for (const Case & k : cases) {
    Page p(std::string("<div>") + k.body + "</div>", kBase, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#n")), k.nested) << k.body;
    EXPECT_EQ(l.at(p.el("#m")), k.text) << k.body;
  }
}

// An inter-character annotation is laid out "exactly like inline blocks" (CSS Ruby 1): a percentage or a stretch in it is
// of the annotation box. Its column's height is found with them cyclic (CSS Sizing 3, 5.2.1: a margin or padding of 0, a
// size its initial value), as long as its content or its base's 20px, and they resolve against that height, which it
// keeps: content then longer overflows it and content then shorter starts at its top. A percentage of its width, which
// is its content's, is an initial value.
TEST(Ruby, PercentagesInAnInterCharacterColumnResolveAgainstIt) {
  struct Case {
    const char * body;
    Rect in, annotation, after;
  };
  const std::string box = "<rt id=t><span id=i style='display:inline-block;width:4px;";
  const Case cases[] = {
      // Padding in text shorter than the base, then longer than it: 2px and 4px, the column staying 20px and 40px.
      {"<rt id=t>p<span id=i style='padding-top:10%'>p</span>", R(60, 10, 10, 12), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      {"<rt id=t>ppp<span id=i style='padding-top:10%'>p</span>", R(60, 30, 10, 14), R(60, 0, 10, 40), R(70, 10, 20, 20)},
      // Of the content box, inside the annotation's own padding.
      {"<rt id=t style='padding-top:2px'>pp<span id=i style='padding-top:10%'>p</span>", R(60, 22, 10, 13), R(60, 0, 10, 32),
          R(70, 6, 20, 20)},
      // A box of a ruby nested in the column.
      {"<rt id=t>pp<ruby><rb id=i style='padding-top:10%'>p</rb><rt>q</rt></ruby>", R(60, 20, 10, 13), R(60, 0, 10, 30),
          R(80, 5, 20, 20)},
      // An atomic inline's height, centred with the content under the base's height.
      {"<rt id=t><span id=i style='display:inline-block;width:4px;height:50%'></span>", R(63, 5, 4, 10), R(60, 0, 10, 20),
          R(70, 0, 20, 20)},
      {"<rt id=t>p<span id=i style='display:inline-block;width:4px;height:50%'></span>", R(63, 10, 4, 10), R(60, 0, 10, 20),
          R(70, 0, 20, 20)},
      {"<rtc><span id=i style='display:inline-block;width:4px;height:50%'></span></rtc>", R(63, 5, 4, 10), R(0, 0, 0, 0),
          R(70, 0, 20, 20)},
      // Content that the percentage makes shorter than the column it was found in: the column stays 40px.
      {"<rt id=t><span id=i style='display:inline-block;height:50%'>pppp</span>", R(60, 0, 10, 20), R(60, 0, 10, 40),
          R(70, 10, 20, 20)},
      {"@;height:stretch'></span>", R(63, 0, 4, 20), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      {"@;max-height:calc(1px + 20%)'>pp</span>", R(66, 7.5, 4, 5), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      // The width is the column's content's: a percentage of it is an initial value.
      {"<rt id=t><span id=i style='display:inline-block;width:50%;height:6px'></span>", R(65, 7, 0, 6), R(60, 0, 10, 20),
          R(70, 0, 20, 20)},
      {"<rt id=t><span id=i style='display:inline-block;width:fit-content(50%);height:6px;min-width:1%'></span>",
          R(65, 7, 0, 6), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      // A margin or padding across the column is of its height too, and widens it.
      {"@;height:6px;margin-top:10%;padding-right:50%'></span>", R(60, 8, 14, 6), R(60, 0, 14, 20), R(74, 0, 20, 20)},
      // A horizontal one in the column.
      {"<rt id=t><span id=i style='display:inline-block;writing-mode:horizontal-tb;width:4px;height:50%;padding-top:10%'></span>",
          R(63, 4, 4, 12), R(60, 0, 10, 20), R(70, 0, 20, 20)},
      {"<rt id=t><span id=i style='display:inline-block;writing-mode:horizontal-tb;height:50%;white-space:normal'>pp</span>",
          R(60, 5, 20, 10), R(60, 0, 20, 20), R(80, 0, 20, 20)},
      {"<rt id=t><span id=i style='display:inline-block;writing-mode:vertical-lr;width:4px;height:50%'></span>", R(63, 5, 4, 10),
          R(60, 0, 10, 20), R(70, 0, 20, 20)},
      // Each column by itself: the second's atomic inline, as tall as its column, overflows it under its text.
      {"<rt id=t>p<span id=i style='padding-top:10%'>p</span></rt><rt>pp<span style='display:inline-block;width:4px;height:100%'></span>",
          R(60, 10, 10, 12), R(60, 0, 10, 20), R(80, 0, 20, 20)},
  };
  for (const Case & k : cases) {
    std::string body = k.body;
    if (body[0] == '@') {
      body.replace(0, 1, box);
    }
    // The same at the block's own width and at its min-content and max-content widths, which hold the column.
    for (const char * width : {"", "width:min-content", "width:max-content"}) {
      Page p(std::string("<div id=m style='") + width + "'>Y<ruby>XX" + body + "</ruby><span id=y>Y</span></div>",
          std::string(kBase) + "ruby{ruby-position:inter-character}", false, true);
      Context cx(p, false);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << all(cx);
      EXPECT_EQ(l.at(p.el("#i")), k.in) << body << width;
      if (k.annotation.w) {
        EXPECT_EQ(l.at(p.el("#t")), k.annotation) << body << width;
      }
      EXPECT_EQ(l.at(p.el("#y")), k.after) << body << width;
      if (*width) {
        EXPECT_EQ(l.at(p.el("#m")).w, k.after.x + k.after.w) << body << width;
      }
    }
  }
}

// The column's height is its line's: the first line's, whose base is in its style there, or a later line's.
TEST(Ruby, PercentagesInAnInterCharacterColumnOnItsLine) {
  struct Case {
    const char * open;
    const char * sheet;
    Rect atom, annotation;
  };
  const Case cases[] = {
      {"<div>", "div::first-line{font-size:30px}", R(93, 7.5, 4, 15), R(90, 0, 10, 30)},
      {"<div style='width:200px'>YYYYYYYYY<br>", "", R(63, 25, 4, 10), R(60, 20, 10, 20)},
      {"<div>", "div{line-clamp:1}", R(63, 5, 4, 10), R(60, 0, 10, 20)},
  };
  for (const Case & k : cases) {
    Page p(std::string(k.open) + "Y<ruby>XX<rt id=t><span id=i style='display:inline-block;width:4px;height:50%'></span></rt></ruby>Y</div>",
        std::string(kBase) + "ruby{ruby-position:inter-character}" + k.sheet, false, true);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx);
    EXPECT_EQ(l.at(p.el("#i")), k.atom) << k.open << k.sheet;
    EXPECT_EQ(l.at(p.el("#t")), k.annotation) << k.open << k.sheet;
  }
}

// A merged ruby nested in an annotation that a forced break divides keeps each annotation over its own base on the piece
// it goes to (CSS Ruby 1, 4.2, "Breaking Within Bases"): "rrrr" and "s" share one 50px track over a 50px container,
// whose two 10px bases are widened to 25px each, wrappable or not. Under `separate` the first base is widened to "rrrr".
TEST(Ruby, AMergedRubyNestedInADividedAnnotationIsMerged) {
  struct Case {
    const char * merge;
    const char * head;
    double y;
    double second; // where the second base begins
    double first;  // the first one's width
  };
  const char * const wrap = "<ruby><rb>XXXXXXXX<br>XXXXXXXX</rb><rt style='white-space:normal'>p p p p ";
  const char * const whole = "<ruby><rb>XXXXXXXX<br>XXXXXXXX</rb><rt>p ";
  const Case cases[] = {
      {"merge", wrap, 50, 80, 25},
      {"merge", whole, 10, 80, 25},
      {"auto", wrap, 50, 80, 25},
      {"auto", whole, 10, 80, 25},
      {"separate", wrap, 50, 95, 40},
      {"separate", whole, 10, 95, 40},
  };
  for (const Case & k : cases) {
    Page p(std::string("<div id=a>") + k.head + "<ruby id=n style='ruby-merge:" + k.merge +
               "'><rb id=b>p</rb><rb id=c>p</rb><rt id=m>rrrr</rt><rt id=s>s</rt></ruby> p</rt></ruby></div>",
        kBase, false, true);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.rects[p.el("#b")], std::vector<Rect>{R(55, k.y, k.first, 10)}) << k.merge << " " << k.head;
    EXPECT_EQ(l.rects[p.el("#c")], std::vector<Rect>{R(k.second, k.y, k.second == 95 ? 10 : 25, 10)}) << k.merge << " " << k.head;
    EXPECT_EQ(l.rects[p.el("#m")], std::vector<Rect>{R(55, k.y - 10, 40, 10)}) << k.merge << " " << k.head;
    EXPECT_EQ(l.rects[p.el("#s")], std::vector<Rect>{R(95, k.y - 10, 10, 10)}) << k.merge << " " << k.head;
  }
}

// An annotation's edges past its paragraph's grid range are a limit, as any other length there is.
TEST(Ruby, AnAnnotationWithEdgesPastTheGridIsClamped) {
  for (const char * d : {"padding-top:1e9px", "margin-top:-1e7%", "border-bottom:1e9px solid"}) {
    for (const char * first : {"", "div::first-line{color:red}"}) {
      SCOPED_TRACE(std::string(d) + " " + first);
      Page p(std::string("<div><ruby>X<rt style='") + d + "'>X</rt></ruby></div>", std::string(kBase) + first);
      Context c(p, false);
      GLAY_Environment env = viewport();
      GLAY_LayoutResult * res = nullptr;
      GLAY_Error e{};
      ASSERT_EQ(glay_context_layout(c.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
      EXPECT_TRUE(glay_layout_result_clamped(res));
      glay_layout_result_unref(res);
    }
  }
}

// A ::before or ::after made an annotation is one with its text in it, as an element is: it takes its column and is
// painted there.
TEST(Ruby, AGeneratedAnnotationHoldsItsText) {
  Page own("<div>Y<ruby id=r><rb>X</rb><rtc id=c><rt>pppp</rt></rtc></ruby>Y</div>",
      std::string(kBase) + "rtc::after{content:'pppp';display:ruby-text}", false, true);
  Page written("<div>Y<ruby id=r><rb>X</rb><rtc id=c><rt>pppp</rt><rt>pppp</rt></rtc></ruby>Y</div>", kBase, false, true);
  Context a(own, false), b(written, false);
  Laid x, y;
  ASSERT_NO_FATAL_FAILURE(lay(x, a));
  ASSERT_NO_FATAL_FAILURE(lay(y, b));
  EXPECT_EQ(x.at(own.el("#r")), y.at(written.el("#r")));
  EXPECT_EQ(x.at(own.el("#c")), y.at(written.el("#c")));
}

// An anonymous empty annotation beside white space between bases (CSS Ruby 1, 2.3.2) asks no room across the line, in
// whatever font its container is.
TEST(Ruby, TheAnonymousEmptyAnnotationOfAColumnOfWhiteSpaceAsksNoHeight) {
  Page none("<div><ruby><rb>X</rb> <rb>X</rb><rt>p</rt><rt>p</rt></ruby></div><div id=a>Y</div>", kBase, false, true);
  Page spaced("<div><ruby><rb>X</rb> <rb>X</rb><rt>p</rt> <rt>p</rt></ruby></div><div id=a>Y</div>", kBase, false, true);
  Context a(none, false), b(spaced, false);
  Laid x, y;
  ASSERT_NO_FATAL_FAILURE(lay(x, a));
  ASSERT_NO_FATAL_FAILURE(lay(y, b));
  EXPECT_EQ(x.at(none.el("#a")), y.at(spaced.el("#a")));
}

// White space that is all an annotation holds, between two others of its level, is in the middle of the level's one line
// (CSS Ruby 1, "Interlinear Ruby Layout") and is kept: over an empty base it makes a column as wide as itself, 10px of
// the rt's font.
TEST(Ruby, AnAnnotationOfWhiteSpaceInItsLevelKeepsItsSpace) {
  Page p("<div><ruby><rb>X</rb><rb></rb><rb>X</rb><rt>p</rt><rt><span> </span></rt><rt id=t>p</rt></ruby><span id=z>Y</span></div>", kBase,
      false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#t")), R(30, 0, 20, 10));
  EXPECT_EQ(l.at(p.el("#z")), R(50, 10, 20, 20));
}

// An annotation whose text is an atomic inline alone does not repeat an empty base's text: it is shown, also where a
// collapsed segment break comes before it.
TEST(Ruby, AnAtomicInlineAloneAfterASegmentBreakIsShown) {
  Page p("<div><rt>\n<b id=b>XX</b></rt></div>", std::string(kPlain) + " b{display:inline-block}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")).w, px(20));
}

// An empty box at the end of a box of an annotation stays in it where the annotation is divided over lines.
TEST(Ruby, AnEmptyBoxEndingABoxOfADividedAnnotationLaysOut) {
  Page p("<ul style=display:ruby>XX XX<rt><q><span></span></q><div>\nXXXXXXXXXXXXXXXXXXXXXXXX</div></rt></ul>",
      std::string(kBase) + " body{width:200px;quotes:'X' 'XX'} ul{margin:0;padding:0} span::after{content:close-quote}", false, true);
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
}
