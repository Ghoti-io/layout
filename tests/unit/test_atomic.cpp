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

// Atomic inlines (design.md §12, step 3.3b): an inline-block is laid out as a block formatting context root, sized
// shrink-to-fit (CSS 2 §10.3.9), and set in its parent's line as one unbreakable object whose baseline is its last line
// box's, or its bottom margin edge when it has none or is a scroll container (§10.8.1; CSS Align 3, 9.1). Text is set in
// Ahem (ascent 0.8em, descent 0.2em, no line gap; every glyph a 1em square), so every expected length is worked by hand
// from the section it names.

#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

// Every fragment's physical border box in the initial containing block, by node, and each box's baselines.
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
  // A box's first or last baseline, from the top of its border box, in 1/64 px (-1: none).
  int32_t baseline(const void * n, bool last = false) const {
    auto it = baselines.find(n);
    if (it == baselines.end() || !(last ? it->second.has_last : it->second.has_first)) {
      return -1;
    }
    return glay_unit_to_raw(last ? it->second.last : it->second.first);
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
    } else if (glay_box_node(b)) {
      if (glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        out.rects[glay_box_node(b)].push_back(r);
        out.baselines[glay_box_node(b)] = glay_fragment_baselines(k);
      }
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

// The page's body: every case styles it 20px/1 Ahem, and .ib is an inline-block.
const std::string kBase = "body{font:20px/1 Ahem} .ib{display:inline-block}";

} // namespace

// ---- the box and its place in the line ----

// A fixed-size inline-block is a box of its own, after the text before it, its last line's baseline on the line's
// (§10.8.1): two lines inside, so its baseline is 20 + 16px below its top, and the line's baseline is 36px down.
TEST(Atomic, ItsBaselineIsItsLastLines) {
  Page p("<div id=a>X<span class=ib id=b>YY YY</span>X</div><div id=c>X<span class=ib id=d>YY YY</span>X</div>",
      kBase + "#b,#d{width:40px} #d{baseline-source:first}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(20, 0, 40, 40));
  ASSERT_EQ(l.lines[p.el("#b")].size(), 2u); // its own lines, inside it
  EXPECT_EQ(l.baseline(p.el("#a")), px(36));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  // baseline-source: first (CSS Inline 3, 4.1): its first line's, 16px down, is on the strut's.
  EXPECT_EQ(l.baseline(p.el("#c")), px(16));
  EXPECT_EQ(l.at(p.el("#d")), R(20, 40, 40, 40));
  EXPECT_EQ(l.at(p.el("#c")).h, px(40));
}

// With no line box, or `overflow` other than visible, its baseline is its bottom margin edge (§10.8.1); `overflow:
// clip` makes no scroll container (CSS Overflow 3, 3), so its last line's still counts.
// Its baseline set is its line's (CSS Align 3, 9.1: generated from the dominant baseline and the face of that line's
// root inline box; CSS Inline 3, 3.3), and it is aligned by its baseline of its parent's dominant kind, or of the kind
// alignment-baseline names, on its parent's (4.2.2). 20px Ahem (no BASE table: the central baseline 6px above the
// alphabetic one at 20px, 12px at 40px). A 40px inline-block of one 40px line has its alphabetic baseline 32px down and
// its central one 20px down. On central baselines (#a) or aligned by its central one (#c), its middle is on the root's
// central baseline: 20px above it and 20px below, the root's content area 10px each way, so the line is 40px, the root's
// text 10px down and the block's alphabetic baseline 26px down. On alphabetic ones (#e) its top is 32px above the
// baseline, the root's 16px: the text 16px down, the baseline 32px. A scroll container's every baseline is its
// block-end margin edge (#g): on central ones its bottom is on the root's central baseline, so the line's top is 40px
// above that, the root's text 30px down and the line 50px. One with no line (#i) has them synthesized from its margin
// box (Appendix A.3): its central one is its middle, and so it is where its alignment names that one on alphabetic
// baselines (#n): 20px above the root's central baseline, which is 6px above its alphabetic one, so the line's top is
// 26px above that, the root's text 10px down. One whose line is in a block inside it (#k) has that line's set, as #a
// has, and so does one aligned by its first set (#p, `baseline-source: first`).
TEST(Atomic, ItsBaselineSetIsItsLines) {
  Page p("<div id=a><span id=x>X</span><span class=ib id=b>Y</span></div>"
         "<div id=c><span id=y>X</span><span class=ib id=d>Y</span></div>"
         "<div id=e><span id=z>X</span><span class=ib id=f>Y</span></div>"
         "<div id=g><span id=w>X</span><span class=ib id=h>Y</span></div>"
         "<div id=i><span id=v>X</span><span class=ib id=j></span></div>"
         "<div id=k><span id=u>X</span><span class=ib id=m><div>Y</div></span></div>"
         "<div id=n><span id=t>X</span><span class=ib id=o></span></div>"
         "<div id=p><span id=r>X</span><span class=ib id=q>Y</span></div>",
      kBase + ".ib{font-size:40px;line-height:40px} #a,#g,#i,#k,#p{dominant-baseline:central} #q{baseline-source:first} #d{alignment-baseline:central}"
              " #h{overflow:hidden} #j,#o{height:40px;width:10px} #o{alignment-baseline:central}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  for (const char * k : {"#a", "#c"}) {
    const char * x = k[1] == 'a' ? "#x" : "#y";
    const char * ib = k[1] == 'a' ? "#b" : "#d";
    int32_t y = l.at(p.el(k)).y;
    EXPECT_EQ(l.at(p.el(k)).h, px(40)) << k;
    EXPECT_EQ(l.at(p.el(x)).y - y, px(10)) << k;
    EXPECT_EQ(l.at(p.el(ib)).y - y, 0) << k;
    EXPECT_EQ(l.baseline(p.el(k)), px(26)) << k;
  }
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#z")).y - l.at(p.el("#e")).y, px(16));
  EXPECT_EQ(l.baseline(p.el("#e")), px(32));
  EXPECT_EQ(l.at(p.el("#g")).h, px(50));
  EXPECT_EQ(l.at(p.el("#w")).y - l.at(p.el("#g")).y, px(30));
  EXPECT_EQ(l.at(p.el("#h")).y - l.at(p.el("#g")).y, 0);
  EXPECT_EQ(l.at(p.el("#i")).h, px(40));
  EXPECT_EQ(l.at(p.el("#v")).y - l.at(p.el("#i")).y, px(10));
  EXPECT_EQ(l.at(p.el("#k")).h, px(40));
  EXPECT_EQ(l.at(p.el("#u")).y - l.at(p.el("#k")).y, px(10));
  EXPECT_EQ(l.at(p.el("#m")).y - l.at(p.el("#k")).y, 0);
  EXPECT_EQ(l.at(p.el("#n")).h, px(40));
  EXPECT_EQ(l.at(p.el("#t")).y - l.at(p.el("#n")).y, px(10));
  EXPECT_EQ(l.at(p.el("#o")).y - l.at(p.el("#n")).y, 0);
  EXPECT_EQ(l.at(p.el("#p")).h, px(40));
  EXPECT_EQ(l.at(p.el("#r")).y - l.at(p.el("#p")).y, px(10));
  EXPECT_EQ(l.at(p.el("#q")).y - l.at(p.el("#p")).y, 0);
}

TEST(Atomic, NoLineOrOverflowPutsTheBaselineAtTheBottomMarginEdge) {
  Page p("<div id=a>X<span class=ib id=b></span></div><div id=c>X<span class=ib id=d>YY YY</span></div>"
         "<div id=e>X<span class=ib id=f>YY YY</span></div>",
      kBase + "#b{width:30px;height:20px;margin-bottom:3px} #d,#f{width:40px;margin-bottom:5px} #d{overflow:hidden}"
              " #f{overflow:clip}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.baseline(p.el("#a")), px(23));
  EXPECT_EQ(l.at(p.el("#b")), R(20, 0, 30, 20));
  EXPECT_EQ(l.baseline(p.el("#c")), px(45));
  EXPECT_EQ(l.at(p.el("#d")).y, l.at(p.el("#c")).y);
  EXPECT_EQ(l.baseline(p.el("#e")), px(36));
}

// The block-end margin edge of a scroll container is the baseline of an inline-block around it under `baseline-source: auto`
// alone. Under `last` it is that of the last line in the scroll container, and one without a line gives none. Both move with
// the content of a box that aligns it.
TEST(Atomic, AScrollContainerInItGivesItsMarginEdgeToAutoAlone) {
  Page p("<div id=a>X<span class=ib><div class=s>X</div></span></div>"
         "<div id=b>X<span class='ib l'><div class=s>X</div></span></div>"
         "<div id=c>X<span class='ib h'><div class=s>X</div></span></div>"
         "<div id=d>X<span class='ib h l'><div class=s>X</div></span></div>"
         "<div id=e>X<span class='ib l'>X<div class=s></div></span></div>"
         "<div id=f>X<span class=ib>X<div class=s></div></span></div>",
      kBase + ".s{overflow:hidden;margin-bottom:5px} .h{height:60px;align-content:end} .l{baseline-source:last}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.baseline(p.el("#a")), px(25));
  EXPECT_EQ(l.baseline(p.el("#b")), px(16));
  EXPECT_EQ(l.baseline(p.el("#c")), px(60));
  EXPECT_EQ(l.baseline(p.el("#d")), px(51));
  EXPECT_EQ(l.baseline(p.el("#e")), px(16));
  EXPECT_EQ(l.baseline(p.el("#f")), px(25));
}

// Shrink-to-fit (§10.3.9): min(max(min-content, available), max-content), the available width the containing block's
// less the margins; a percentage of the containing block's width.
TEST(Atomic, ItsAutomaticWidthIsShrinkToFit) {
  Page p("<div id=a><span class=ib id=b>XX XX XX XX</span></div><div id=c><span class=ib id=d>XX</span></div>"
         "<div id=e><span class=ib id=f>XXXXXXX XX</span></div><div id=g><span class=ib id=h></span></div>",
      kBase + "#a,#c,#e,#g{width:100px} #b{padding:0 5px;margin-left:10px} #h{width:50%;height:1px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(10, 0, 90, 80)); // fills the 90px left beside its margin: 80px of text a line
  EXPECT_EQ(l.at(p.el("#d")).w, px(40));          // its max-content width
  EXPECT_EQ(l.at(p.el("#f")).w, px(140));         // its min-content width, wider than the room
  EXPECT_EQ(l.at(p.el("#h")).w, px(50));
}

// The paragraph's grid has a width of 2803/64 px as 43.8 px. Its place is the exact one, from either end of the line.
TEST(Atomic, AnOddWidthMovesNothingOnTheLine) {
  for (const char * mode : {"horizontal-tb", "vertical-rl", "vertical-lr"}) {
    for (bool rtl : {false, true}) {
      Page p("<div id=w><i id=a></i><i id=b></i><i id=c></i></div>",
          std::string("html,body{margin:0;padding:0}#w{font:25px/1 Ahem;inline-size:300px;writing-mode:") + mode + (rtl ? ";direction:rtl" : "") +
              "}i{display:inline-block;block-size:9px}#a{inline-size:43.796875px}#b{inline-size:33.328125px}#c{inline-size:11.703125px}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      const bool row = mode[0] == 'h';
      int32_t at = 0;
      for (const auto & [id, width] : {std::pair("#a", 2803), std::pair("#b", 2133), std::pair("#c", 749)}) {
        const Rect r = l.at(p.el(id));
        EXPECT_EQ(row ? r.x : r.y, rtl ? 300 * 64 - at - width : at) << mode << rtl << id;
        EXPECT_EQ(row ? r.w : r.h, width);
        at += width;
      }
    }
  }
}

// However many stand on a line, their places are the exact sums; and the line holds them in a room of just their length and not
// in one 1/64 px shorter.
TEST(Atomic, ARowIsAsLongAsItsBoxes) {
  for (const char * mode : {"horizontal-tb", "vertical-rl", "vertical-lr"}) {
    for (bool rtl : {false, true}) {
      for (const auto & [count, width] : {std::pair(3, 2133), std::pair(7, 2128), std::pair(12, 2133), std::pair(100, 449)}) {
        const int32_t all = count * width;
        for (int32_t room : {-1, all, all - 1}) {
          SCOPED_TRACE(::testing::Message() << mode << (rtl ? " rtl " : " ") << count << " of " << width << " in " << room);
          std::string body = "<div id=w>", css = "html,body{margin:0;padding:0}i{display:inline-block;block-size:5px;inline-size:";
          for (int i = 0; i < count; i++) body += "<i id=i" + std::to_string(i) + "></i>";
          css += std::to_string(width / 64.0) + "px}#w{position:absolute;top:0;left:0;font:16px/1 Ahem;writing-mode:";
          css += std::string(mode) + (rtl ? ";direction:rtl" : "");
          if (room >= 0) css += ";inline-size:" + std::to_string(room / 64.0) + "px";
          Page p(body + "</div>", css + "}");
          Context cx(p);
          Laid l;
          ASSERT_NO_FATAL_FAILURE(lay(l, cx));
          const bool row = mode[0] == 'h';
          const Rect w = l.at(p.el("#w"));
          const int32_t length = room < 0 ? all : room;
          EXPECT_EQ(row ? w.w : w.h, length);
          for (int i = 0; i < count; i++) {
            const Rect r = l.at(p.el(("#i" + std::to_string(i)).c_str()));
            const int32_t at = room == all - 1 && i == count - 1 ? 0 : i * width;
            EXPECT_EQ(row ? r.x : r.y, rtl ? length - at - width : at) << i;
          }
        }
      }
    }
  }
}

// So is an inline box around one: 7.296875px of padding is 7.3 px on the paragraph's grid, and both browsers have it exact.
TEST(Atomic, AnInlineBoxAroundItIsAsLongAsItsParts) {
  for (const char * mode : {"horizontal-tb", "vertical-rl"}) {
    for (bool rtl : {false, true}) {
      Page p("<div id=w><span id=s><i id=a></i></span></div>",
          std::string("html,body{margin:0;padding:0}#w{font:25px/1 Ahem;inline-size:300px;writing-mode:") + mode + (rtl ? ";direction:rtl" : "") +
              "}#s{padding-inline:7.296875px}i{display:inline-block;block-size:9px;inline-size:11.703125px}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      const bool row = mode[0] == 'h';
      const Rect s = l.at(p.el("#s")), i = l.at(p.el("#a"));
      EXPECT_EQ(row ? s.w : s.h, 1683) << mode << rtl;
      EXPECT_EQ(row ? s.x : s.y, rtl ? 300 * 64 - 1683 : 0) << mode << rtl;
      EXPECT_EQ(row ? i.x : i.y, rtl ? 300 * 64 - 467 - 749 : 467) << mode << rtl;
    }
  }
}

// It is one unbreakable object in its parent's paragraph, with a break opportunity before and after it (CSS Text 3,
// 5.1), and its margin box is what takes room; negative margins pull what follows back.
TEST(Atomic, ItIsOneUnbreakableItemOfItsMarginBox) {
  Page p("<div id=a>XX<span class=ib id=b></span>XX</div>"
         "<div id=c>X<span class=ib id=d></span>X<span class=ib id=e></span><span id=f>X</span></div>",
      kBase + "#a{width:60px} #b{width:40px;height:10px} #d{width:20px;height:10px;margin:0 7px 0 -10px}"
              " #e{width:10px;height:10px;margin-right:-30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // XX, then the 40px box alone, then XX: the box is on the second line, its bottom (its baseline) on the strut's.
  ASSERT_EQ(l.lines[p.el("#a")].size(), 3u);
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20 + 16 - 10, 40, 10));
  // The box starts 10px into the X before it and takes 20 - 10 + 7 = 17px; the second X is at 37.
  EXPECT_EQ(l.at(p.el("#d")).x, px(10));
  // #e at 57 is 10px wide and its margin box -20px: #f is 20px back from where #e starts.
  EXPECT_EQ(l.at(p.el("#e")).x, px(57));
  EXPECT_EQ(l.at(p.el("#f")).x, px(37));
}

// A negative margin can put the baseline outside the border box, or make the margin box's height negative: the
// baseline of an empty box is still its bottom margin edge, the margin box's top plus its (negative) height.
TEST(Atomic, ANegativeMarginMovesTheBaseline) {
  Page p("<div id=a>X<span class=ib id=b></span></div><div id=c>X<span class=ib id=d></span></div>",
      kBase + "#b{width:10px;height:20px;margin-top:-30px} #d{width:10px;height:20px;margin-bottom:-25px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // #b's margin box is -10px tall and ends at its border box's bottom, which is on the line's baseline, 16px down.
  EXPECT_EQ(l.at(p.el("#b")).y, px(16 - 20));
  // #d's ends 25px above its border box's bottom: that is on the baseline, so the border box reaches 9px below it.
  EXPECT_EQ(l.at(p.el("#d")).y - l.at(p.el("#c")).y, px(16 + 25 - 20));
}

// vertical-align: top and bottom put the margin box's top or bottom at the line box's (CSS Inline 3, 4.2), for an
// inline-block and for an inline box's text; the line grows to hold them.
TEST(Atomic, TopAndBottomAlignToTheLineBox) {
  Page p("<div id=a>X<span class=ib id=b></span><span class=ib id=c></span></div>"
         "<div id=d>X<span id=e>X</span><span id=f>X</span></div>",
      kBase + "#b{width:10px;height:40px;vertical-align:top} #c{width:10px;height:10px;vertical-align:bottom}"
              " #e{vertical-align:top;line-height:50px} #f{vertical-align:bottom;font-size:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#b")).y, 0);
  EXPECT_EQ(l.at(p.el("#c")).y, px(30));
  // A 50px line-height at the top: its content area is 15px down; the 10px text's at the bottom: 10px up from 50.
  int32_t d = l.at(p.el("#d")).y;
  EXPECT_EQ(l.at(p.el("#d")).h, px(50));
  EXPECT_EQ(l.at(p.el("#e")).y - d, px(15));
  EXPECT_EQ(l.at(p.el("#f")).y - d, px(40));
}

// Its own vertical-align length, and a percentage of its own line-height, raise it from the parent's baseline.
TEST(Atomic, ALengthRaisesIt) {
  Page p("<div id=a>X<span class=ib id=b></span></div><div id=c>X<span class=ib id=d></span></div>",
      kBase + "#b,#d{width:10px;height:10px} #b{vertical-align:10px} #d{vertical-align:50%;line-height:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")).y, 0); // its bottom 10px above the baseline, which is 20px down
  EXPECT_EQ(l.baseline(p.el("#a")), px(20));
  EXPECT_EQ(l.at(p.el("#d")).y - l.at(p.el("#c")).y, 0);
  EXPECT_EQ(l.baseline(p.el("#c")), px(30));
}

// The intrinsic sizes of its container: the box is one item of its min-content contribution in the min-content size,
// and of its max-content one in the max-content size (CSS Sizing 3, 5.1).
TEST(Atomic, ItsContributionsAreTheContainers) {
  Page p("<div id=a>X<span class=ib id=b>YY YYY</span>X</div><div id=c>X<span class=ib id=d>YY YYY</span>X</div>"
         "<div id=e>X<span class=ib id=f></span></div>",
      kBase + "#a{width:min-content} #c{width:max-content} #b,#d{margin-left:5px} #f{width:50%;height:1px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).w, px(5 + 60));                // its own min-content width and its margin
  EXPECT_EQ(l.at(p.el("#b")).w, px(60));
  EXPECT_EQ(l.at(p.el("#c")).w, px(20 + 5 + 120 + 20));     // on one line with the text
  EXPECT_EQ(l.at(p.el("#f")).w, px(640));                    // 50% of the 1280px body: e is not measured
}

// An inline box whose writing mode is not its parent's is an inline-block (CSS Writing Modes 4, 2.1), here an
// orthogonal flow: its height is its own inline size, and its baseline the bottom of its margin box (4.3).
TEST(Atomic, AnOrthogonalInlineIsAnInlineBlock) {
  Page p("<div id=a>X<span id=b><div id=c></div></span></div>",
      kBase + "#b{writing-mode:vertical-rl;height:40px} #c{width:15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(20, 0, 15, 40));
  EXPECT_EQ(l.baseline(p.el("#a")), px(40));
}

// Inside an inline box, it is part of its content: the box's edges go around it, and the box's own fragment is its
// content area, which the taller inline-block sticks out of.
TEST(Atomic, InAnInlineBox) {
  Page p("<div id=a>X<span id=s>X<span class=ib id=b></span>X</span>X</div>",
      kBase + "#s{padding:0 5px;border-left:3px solid} #b{width:30px;height:30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(20 + 8 + 20, 0, 30, 30));
  EXPECT_EQ(l.at(p.el("#s")), R(20, 30 - 16, 8 + 20 + 30 + 20 + 5, 20));
}

// An inline box whose only content is an inline-block: its edges are drawn either side of it, and its fragment is its
// content area on the baseline the inline-block's bottom sits on.
TEST(Atomic, AloneInAnInlineBox) {
  Page p("<div id=a>X<span id=s><span class=ib id=b></span></span>X</div>",
      kBase + "#s{padding:0 5px;margin-left:2px} #b{width:30px;height:30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(20 + 2 + 5, 0, 30, 30));
  EXPECT_EQ(l.at(p.el("#s")), R(20 + 2, 30 - 16, 5 + 30 + 5, 20));
}

// In a right-to-left paragraph its inline-start margin is its right one.
TEST(Atomic, RightToLeft) {
  Page p("<div id=a dir=rtl>X<span class=ib id=b></span>X</div>", kBase + "#a{width:200px} #b{width:30px;height:5px;margin:0 7px 0 5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")).x, px(200 - 20 - 7 - 30));
}

// An inline-block ::before is an atomic inline too, its content its own text.
TEST(Atomic, APseudoElement) {
  Page p("<div id=a><span id=s>X</span></div>", kBase + "#a::before{content:'YY';display:inline-block;padding-left:5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).x, px(45));
}

// ---- refusals ----

TEST(Atomic, WhatIsRefusedIsNamed) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature; // the first refusal, "feature (step)"
  } cases[] = {
      {"<div>X<span class=ib>Y</span></div>", "", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{display:inline flow-root}", nullptr},
      {"<div>X<span class=ib>Y</span></div>", ".ib{vertical-align:center}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{vertical-align:center}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{vertical-align:top}", nullptr},
      // An inline-block is aligned by its baseline of the kind its alignment names (Atomic.ItsBaselineSetIsItsLines).
      {"<div>X<span class=ib>Y</span></div>", ".ib{alignment-baseline:central}", nullptr},
      {"<div>X<span class=ib></span></div>", ".ib{alignment-baseline:central;height:9px}", nullptr},
      {"<div id=a>X<span class=ib>Y</span></div>", "#a{dominant-baseline:hanging}", nullptr},
      {"<div id=a>X<span class=ib>Y</span></div>", "#a{dominant-baseline:hanging} .ib{alignment-baseline:alphabetic}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{alignment-baseline:ideographic}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{alignment-baseline:mathematical}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{alignment-baseline:hanging}", nullptr},
      {"<div id=a>X</div>", "#a{dominant-baseline:central}", nullptr},
      {"<div id=a>X</div>", "#a{dominant-baseline:ideographic}", nullptr},
      {"<div id=a>X</div>", "#a{dominant-baseline:alphabetic}", nullptr},
      {"<div>X<span class=ib>Y</span></div>", ".ib{baseline-source:last}", nullptr},
      {"<div>X<span class=ib>Y</span></div>", ".ib{overflow:hidden}", nullptr},
      {"<div>X<span class=ib>Y</span></div>", ".ib{overflow:clip}", nullptr},
      // Scroll containers are built (test_overflow.cpp has what is refused of them).
      {"<div>X<span class=ib>Y</span></div>", ".ib{overflow-y:scroll}", nullptr},
      {"<div>X<span class=ib>Y</span></div>", ".ib{overflow:hidden scroll}", nullptr},
      {"<div id=a>X</div>", "#a{overflow-x:hidden}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{overflow:hidden}", nullptr}, // it does not apply to an inline box
      // In a shifted inline box, or one of another font, it is set against that box (layout-inline's tree); only an
      // alignment to an edge or middle there is refused, whose box could not be found on a line of it alone.
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{vertical-align:5px}", nullptr},
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{font-size:30px}", nullptr},
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{vertical-align:5px} .ib{vertical-align:-3px}", nullptr},
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{vertical-align:super} .ib{vertical-align:20%}", nullptr},
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{font-size:30px} .ib{vertical-align:top}", nullptr},
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{vertical-align:5px} .ib{vertical-align:top}", nullptr},
      {"<div>X<span id=s>Y<span class=ib>Z</span></span></div>", "#s{vertical-align:top} .ib{vertical-align:middle}", nullptr},
      {"<div>X<span id=a>Y</span></div>", "#a{display:inline-flex}", nullptr}, // built in 6.3
      {"<div>X<span id=a>Y</span></div>", "#a{display:inline-grid}", nullptr}, // built in 6.10
      {"<div>X<span id=a>Y</span></div>", "#a{display:inline-table}", "layout of a table that is not a block in flow (7.T6)"},
  };
  for (const Case & k : cases) {
    Page p(k.body, kBase + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    if (k.feature) {
      ASSERT_FALSE(cx.refused.features.empty()) << k.body << k.sheet;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.body << k.sheet;
      EXPECT_TRUE(cx.refused.once()) << k.body << k.sheet;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.body << k.sheet << ": " << cx.refused.features[0];
    }
  }
}

// A refusal is one of its node, pseudo-element and feature, reported once at each layout however many sites find it: an
// inline-block's `text-autospace: punctuation` is found by box generation and again by the inline layout that aligns it, and
// an inline box's by box generation and by the layout of each line it is on. A hundred of them are a hundred, and a
// second layout, its result cached, reports them again.
TEST(Atomic, ARefusalFoundAtTwoSitesIsReportedOnce) {
  for (const char * sheet : {".ib{text-autospace:punctuation}"}) {
    Page p("<div style='width:20px'>X <span class=ib id=a>Y</span> X <span id=b>Z Z Z</span></div>",
        kBase + sheet + " #b{text-autospace:punctuation}");
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(cx.refused.features.size(), 2u) << sheet;
    EXPECT_TRUE(cx.refused.once()) << sheet;
  }
  {
    // The element and its ::before refused for the same feature: two refusals.
    Page p("<div>X <span class=ib id=a>Y</span></div>",
        kBase + "#a,#a::before{text-autospace:punctuation} #a::before{content:'Z';display:inline-block}");
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(cx.refused.features.size(), 2u);
    EXPECT_TRUE(cx.refused.once());
  }
  std::string many;
  for (int i = 0; i < 100; i++) {
    many += "X <span class=ib>Y</span> ";
  }
  Page p("<div style='width:20px'>" + many + "</div>", kBase + ".ib{text-autospace:punctuation}");
  Context cx(p, false);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  }
  EXPECT_EQ(cx.refused.features.size(), 100u);
  EXPECT_TRUE(cx.refused.once());
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(cx.refused.features.size(), 200u);
}

// ---- the cache ----

// Its own width, its child's text and its vertical-align, changed and reported: the incremental layout is the one from
// scratch.
TEST(Atomic, EditsEqualScratch) {
  Page live("<div id=a>XX <span class=ib id=b>YY YY</span> ZZ</div><div id=c>Q</div>",
      kBase + "#a{width:100px} .w{width:70px} .v{vertical-align:top} .n{vertical-align:-4px;margin-bottom:6px}");
  Context inc(live, false);
  {
    Laid discarded;
    ASSERT_NO_FATAL_FAILURE(lay(discarded, inc));
  }
  struct Edit {
    const char * selector;
    const char * cls;  // nullptr: a text edit of the selector's first child
    const char * text;
  } edits[] = {
      {"#b", "ib w", nullptr}, {"#b", nullptr, "Y"}, {"#b", "ib v", nullptr}, {"#b", nullptr, "YYYY YYYY YYYY"},
      {"#b", "ib n", nullptr}, {"#b", "ib", nullptr}, {"#b", "", nullptr}, {"#b", "ib w v", nullptr},
  };
  for (const Edit & ed : edits) {
    GMARK_Tree_Node * n = live.el(ed.selector);
    GLAY_Change ch{};
    if (ed.cls) {
      ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", ed.cls, std::strlen(ed.cls)), GMARK_TREE_OK);
      ch = GLAY_Change{n, GLAY_CHANGE_STYLE};
    } else {
      GMARK_Tree_Node * t = gmark_tree_node_first_child(n);
      ASSERT_EQ(gmark_tree_node_set_data(t, ed.text, std::strlen(ed.text)), GMARK_TREE_OK);
      ch = GLAY_Change{t, GLAY_CHANGE_TEXT};
    }
    live.sync();
    ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
    Laid got;
    ASSERT_NO_FATAL_FAILURE(lay(got, inc));
    Context scratch(live, false);
    Laid want;
    ASSERT_NO_FATAL_FAILURE(lay(want, scratch));
    for (const char * sel : {"#a", "#b", "#c"}) {
      EXPECT_EQ(got.at(live.el(sel)), want.at(live.el(sel))) << ed.selector << " " << (ed.cls ? ed.cls : ed.text) << " " << sel;
    }
    EXPECT_EQ(got.lines[live.el("#a")], want.lines[live.el("#a")]);
    EXPECT_EQ(got.lines[live.el("#b")], want.lines[live.el("#b")]);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
