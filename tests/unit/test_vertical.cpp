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

// Inline formatting contexts in vertical writing modes (step 3.3g; CSS Writing Modes 4, 3 and 5; CSS Inline 3, 3.1):
// columns stacked from the right or the left, text orientation, the central baseline, atomic inlines across the
// columns' axis, and the refusals of what layout-inline's columns cannot make.

#include "test_helpers.h"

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

// Every case: 20px Ahem (16px ascent, 4px descent) on 20px lines, in a column 100px long.
const char * const kBase = "body{font:20px/20px Ahem} .v{height:100px}";

} // namespace

// vertical-rl: the first column at the right, the text running down it; an auto block size (the width) is the
// columns'. vertical-lr mirrors the stacking, not the text.
TEST(Columns, StackFromTheRightOrTheLeft) {
  for (int lr = 0; lr < 2; lr++) {
    Page p("<div class=v id=a>XX <span id=s>XXX</span></div>",
        std::string(kBase) + (lr ? ".v{writing-mode:vertical-lr}" : ".v{writing-mode:vertical-rl}"));
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    const void * a = p.el("#a");
    EXPECT_EQ(l.at(a), R(0, 0, 40, 100)) << lr;
    ASSERT_EQ(l.lines[a].size(), 2u) << lr;
    EXPECT_EQ(l.lines[a][0], R(lr ? 0 : 20, 0, 20, 100)) << lr;
    EXPECT_EQ(l.lines[a][1], R(lr ? 20 : 0, 0, 20, 100)) << lr;
    EXPECT_EQ(l.at(p.el("#s")), R(lr ? 20 : 0, 0, 20, 60)) << lr;
    EXPECT_TRUE(cx.refused.features.empty());
  }
}

// The inline start: the top in a column, the bottom under `direction: rtl` and in sideways-lr (whose lines read upward),
// the top again in sideways-lr under rtl; and `text-orientation: upright` makes the used direction ltr whatever
// `direction` says (CSS Writing Modes 4, 5.1). Ahem's X is a strong left-to-right letter, so under rtl the three of
// them are one left-to-right run set against the line's start: at the bottom, 40 to 100, the span first (down from 40);
// in sideways-lr under rtl, at the top, 0 to 60, read upward, so the span is its lower two (20 to 60).
TEST(Columns, TheInlineStartSide) {
  struct Case {
    const char * sheet;
    double y; // where #s, the first two characters of the column, starts
  } cases[] = {
      {".v{writing-mode:vertical-rl}", 0},
      {".v{writing-mode:vertical-rl;direction:rtl}", 40},
      {".v{writing-mode:vertical-lr;direction:rtl}", 40},
      {".v{writing-mode:vertical-rl;direction:rtl;text-orientation:upright}", 0},
      {".v{writing-mode:sideways-rl}", 0},
      {".v{writing-mode:sideways-lr}", 60},
      {".v{writing-mode:sideways-lr;direction:rtl}", 20},
  };
  for (const Case & k : cases) {
    Page p("<div class=v id=a><span id=s>XX</span>X</div>", std::string(kBase) + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")), R(0, k.y, 20, 40)) << k.sheet;
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet;
  }
}

// An inline box's start edge is on its inline-start side: below its content in sideways-lr, whose lines read upward
// (CSS Writing Modes 4, 2.1 and 3.1): after X (80 to 100), 7px of padding (73 to 80), its two letters (33 to 73) and
// 3px (30 to 33).
TEST(Columns, EdgesInSidewaysLr) {
  Page p("<div class=v id=a>X<span id=s>XX</span></div>",
      std::string(kBase) + ".v{writing-mode:sideways-lr} #s{padding-inline:7px 3px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 30, 20, 50));
  EXPECT_TRUE(cx.refused.features.empty());
}

// text-align along the column: center, and end under either direction.
TEST(Columns, TextAlign) {
  Page p("<div class=v id=a>X<span id=s>X</span></div><div class=v id=b>X<span id=t>X</span></div>"
         "<div class=v id=c>X<span id=u>X</span></div>",
      std::string(kBase) + ".v{writing-mode:vertical-rl} #a{text-align:center} #b{text-align:end} #c{text-align:end;direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).y, px(50));
  EXPECT_EQ(l.at(p.el("#t")).y - l.at(p.el("#b")).y, px(80));
  EXPECT_EQ(l.at(p.el("#u")).y - l.at(p.el("#c")).y, px(20)); // rtl: the end is the top, the run of two read down from it
}

// A column is as thick as its line height, the text on its central axis; an inline box is its content area (Ahem's
// ascent and descent, 20px) about that axis, its block-axis padding and border outside it, the block-start side the
// right in vertical-rl and the left in vertical-lr; its inline-axis edges take room along the column.
TEST(Columns, InlineBoxesAboutTheCentralAxis) {
  for (int lr = 0; lr < 2; lr++) {
    Page p("<div class=v id=a>X<span id=s>XX</span>X</div><div class=v id=b>X<span id=t>X</span></div>",
        std::string(kBase) + (lr ? ".v{writing-mode:vertical-lr}" : ".v{writing-mode:vertical-rl}") +
            " #s{padding-inline:7px 3px;padding-block:2px 5px;border:1px solid;margin-inline:4px 6px} #b{line-height:40px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    const void * a = p.el("#a");
    EXPECT_EQ(l.at(a).w, px(20)) << lr;
    // Along the column: after X (20px) and its 4px margin, 1 + 7 + 40 + 3 + 1 long.
    // Across it: the content area [0, 20] from the block-start edge, 2px of padding and 1px of border before it, 5px
    // and 1px after it. In vertical-rl the block start is the right edge (x 20), so the box runs from 20 - 26 to 23.
    EXPECT_EQ(l.at(p.el("#s")), lr ? R(-3, 24, 29, 52) : R(-6, 24, 29, 52)) << lr;
    // A 40px line: the 20px content area 10px in from either side.
    EXPECT_EQ(l.at(p.el("#b")).w, px(40)) << lr;
    EXPECT_EQ(l.at(p.el("#t")), R(10, 120, 20, 20)) << lr;
    EXPECT_TRUE(cx.refused.features.empty()) << lr;
  }
}

// An inline box broken across columns measures as the union of its fragments.
TEST(Columns, AnInlineBoxAcrossColumns) {
  Page p("<div class=v id=a>XX <span id=s>XXX XXXX</span></div>", std::string(kBase) + ".v{writing-mode:vertical-rl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).w, px(60));
  EXPECT_EQ(l.rects[p.el("#s")].size(), 2u);
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 40, 80));
}

// The line fragments' baselines are the dominant baseline: central (the column's axis, 10px from the block-start
// edge) under mixed and upright; alphabetic in the sideways modes and under text-orientation: sideways, half of Ahem's
// ascent less its descent, 6px, from the axis on the line-under side: toward the block end, but in vertical-lr, whose
// line-under side is its block-start side.
TEST(Columns, TheDominantBaseline) {
  struct Case {
    const char * sheet;
    double baseline;
  } cases[] = {
      {".v{writing-mode:vertical-rl}", 10},
      {".v{writing-mode:vertical-lr}", 10},
      {".v{writing-mode:vertical-rl;text-orientation:upright}", 10},
      {".v{writing-mode:vertical-rl;text-orientation:sideways}", 16},
      {".v{writing-mode:vertical-lr;text-orientation:sideways}", 4},
      {".v{writing-mode:sideways-rl}", 16},
      {".v{writing-mode:sideways-lr}", 16},
  };
  for (const Case & k : cases) {
    Page p("<div class=v id=a>XX XXX</div>", std::string(kBase) + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    GLAY_Baselines bl = l.baselines[p.el("#a")];
    ASSERT_TRUE(bl.has_first) << k.sheet;
    EXPECT_EQ(glay_unit_to_raw(bl.first), px(k.baseline)) << k.sheet;
    EXPECT_EQ(glay_unit_to_raw(bl.last), px(20 + k.baseline)) << k.sheet;
  }
}

// A horizontal inline-block in a column is aligned by its central baseline, the middle of its margin box, on the
// column's axis, and thickens the column it is wider than (CSS Inline 3, 4.1 and 3.1).
TEST(Atomic, AnOrthogonalInlineBlockIsCentered) {
  Page p("<div class=v id=a>X<span id=b class=h></span></div><div class=v id=c>X<span id=d class=h></span></div>",
      std::string(kBase) +
          ".v{writing-mode:vertical-rl} .h{display:inline-block;writing-mode:horizontal-tb}"
          " #b{width:10px;height:12px} #d{width:36px;height:8px;margin:2px 3px 4px 5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // A 20px column, the 10px box 5px in from either side, after X.
  EXPECT_EQ(l.at(p.el("#b")), R(5, 20, 10, 12));
  // A 44px column (5 + 36 + 3); the box's right margin (the block start) 3px from the right.
  EXPECT_EQ(l.at(p.el("#c")).w, px(44));
  EXPECT_EQ(l.at(p.el("#d")), R(5, 100 + 20 + 2, 36, 8));
  EXPECT_TRUE(cx.refused.features.empty());
}

// text-orientation: upright on an inline box treats its characters as strong left-to-right (CSS Writing Modes 4,
// 5.1), so its Hebrew reads down the column apart from the Hebrew before it; under mixed the three are one
// right-to-left run, read from the bottom.
TEST(Text, UprightIsLeftToRight) {
  for (int up = 0; up < 2; up++) {
    Page p("<div class=v id=a><span id=p>\u05d0</span><span id=s>\u05d1\u05d2</span></div>",
        std::string(kBase) + ".v{writing-mode:vertical-rl}" + (up ? " #s{text-orientation:upright}" : ""));
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#p")), R(0, up ? 0 : 40, 20, 20)) << up;
    EXPECT_EQ(l.at(p.el("#s")), R(0, up ? 20 : 0, 20, 40)) << up;
  }
}

// text-combine-upright: all sets its text in one em of the column.
TEST(Text, CombineUpright) {
  Page p("<div class=v id=a>X<span id=c>12</span><span id=d>X</span></div>",
      std::string(kBase) + ".v{writing-mode:vertical-rl} #c{text-combine-upright:all}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#d")).y, px(40));
}

// text-combine-upright: digits 2 composes each run of at most two ASCII digits into one em; a longer run is set as
// it is, a digit an em. No pinned browser supports `digits`, so this is worked from the text (CSS Writing Modes 4, 9.1).
TEST(Text, CombineDigits) {
  Page p("<div class=v id=a>X<span id=c>12</span>X<span id=d>123</span><span id=e>X</span></div>",
      std::string(kBase) + ".v{writing-mode:vertical-rl;height:200px;text-combine-upright:digits 2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#d")), R(0, 60, 20, 60));
  EXPECT_EQ(l.at(p.el("#e")).y, px(120));
  EXPECT_TRUE(cx.refused.features.empty());
}

// A vertical block's min-content and max-content block... its inline size, its height: the longest word, and the
// whole text on one column.
TEST(Intrinsic, AVerticalBlocksHeight) {
  Page p("<div id=a>XX XXX X</div><div id=b>XX XXX X</div><div id=c><div id=d>XX XXX</div></div>",
      std::string(kBase) +
          "#a,#b{writing-mode:vertical-rl} #a{height:max-content} #b{height:min-content}"
          " #c{writing-mode:vertical-lr;height:200px} #d{height:min-content}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 20, 160));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 160, 60, 60));
  EXPECT_EQ(l.at(p.el("#d")), R(0, 220, 40, 60));
  EXPECT_TRUE(cx.refused.features.empty());
}

// A vertical inline-block in a horizontal line lays its own text in columns; it has no baseline in the line's axis,
// so it sits on its bottom margin edge (the synthesized alphabetic baseline).
TEST(Atomic, AVerticalInlineBlockInARow) {
  Page p("<div id=a>X<span id=b>XX <span id=s>X</span></span></div>",
      std::string(kBase) + "#b{display:inline-block;writing-mode:vertical-rl;height:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(20, 0, 40, 40));
  EXPECT_EQ(l.at(p.el("#s")), R(20, 0, 20, 20));
}

// Every box of a column is measured about its own dominant baseline and aligned by its parent's (CSS Inline 3, 3.1 and
// 4): a 40px Ahem box on 20px lines in a central column is its content area, 20px on each side of its central baseline,
// on the column's axis (10px from either edge), and the column stays 20px thick (each inline box is 10px about the
// axis). In a sideways column the 40px box's alphabetic baseline is on the root's: its inline box reaches 22px toward
// the glyphs' tops (32px of ascent less 10px of half-leading), the root's 16px, so the column is 26px thick, its
// baseline 4px from the feet side, and the box's content area runs 32px toward the tops from it and 8px away.
TEST(Columns, ABoxOfAnotherFontAboutItsOwnBaseline) {
  struct Case {
    const char * sheet;
    double width, x, y, baseline; // the column's thickness, the box's left and top, the block's first baseline
  } cases[] = {
      {".v{writing-mode:vertical-rl}", 20, -10, 20, 10},
      {".v{writing-mode:vertical-lr}", 20, -10, 20, 10},
      {".v{writing-mode:sideways-rl}", 26, -4, 20, 22},
      {".v{writing-mode:sideways-lr}", 26, -10, 40, 22}, // tops to the left; read upward, the box above the first X
  };
  for (const Case & k : cases) {
    Page p("<div class=v id=a>X<span id=s style='font-size:40px'>X</span></div>", std::string(kBase) + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(k.width)) << k.sheet;
    EXPECT_EQ(l.at(p.el("#s")), R(k.x, k.y, 40, 40)) << k.sheet;
    GLAY_Baselines bl = l.baselines[p.el("#a")];
    ASSERT_TRUE(bl.has_first) << k.sheet;
    EXPECT_EQ(glay_unit_to_raw(bl.first), px(k.baseline)) << k.sheet;
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet;
  }
}

// An atomic inline in a column is where layout-inline put it: shifted by its own vertical-align (5px toward the
// line-over side, the right), and inside a shifted box with it, whose inline box then reaches 15px right of the axis
// and the column grows to 25px (axis 10px from its left). In a sideways column a horizontal box, which has no
// baseline in the column's axis, has its alphabetic baseline at its line-under margin edge (CSS Inline 3, A.3): it
// stands on the baseline (4px from the left) toward the glyphs' tops.
TEST(Atomic, InAColumnWhereLayoutInlinePutIt) {
  const std::string h = " .h{display:inline-block;writing-mode:horizontal-tb;width:10px;height:12px}";
  {
    Page p("<div class=v id=a>X<span id=b class=h></span></div>",
        std::string(kBase) + ".v{writing-mode:vertical-rl} #b{vertical-align:5px}" + h);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(20));
    EXPECT_EQ(l.at(p.el("#b")), R(10, 20, 10, 12));
    EXPECT_TRUE(cx.refused.features.empty());
  }
  {
    Page p("<div class=v id=a>X<span id=s>X<span id=b class=h></span></span></div>",
        std::string(kBase) + ".v{writing-mode:vertical-rl} #s{vertical-align:5px}" + h);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(25));
    EXPECT_EQ(l.at(p.el("#s")), R(5, 20, 20, 32));
    EXPECT_EQ(l.at(p.el("#b")), R(10, 40, 10, 12));
    EXPECT_TRUE(cx.refused.features.empty());
  }
  {
    Page p("<div class=v id=a>X<span id=b class=h></span></div>", std::string(kBase) + ".v{writing-mode:sideways-rl}" + h);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(20));
    EXPECT_EQ(l.at(p.el("#b")), R(4, 20, 10, 12));
    EXPECT_TRUE(cx.refused.features.empty());
  }
}

// An inline-block of two 20px columns is aligned by its last baseline set (`baseline-source: auto`, CSS Inline 3,
// 4.2.1), its last column's, whose central baseline is that column's axis, 30px from its block-start edge (CSS Align 3,
// 9.1): it reaches 30px toward the block start and 10px toward the block end. In a 60px column (30px each side of the
// axis) of vertical-rl the block start is the right, the line-over side: its right edge is 30px right of the axis at
// 30px, and it spans 20 to 60. In vertical-lr the block start is the left, the line-under side: its left edge is 30px
// left of the axis, at 0.
TEST(Atomic, ItsBlockStartFacesItsColumnsBlockStart) {
  for (const char * wm : {"vertical-rl", "vertical-lr"}) {
    Page p("<div class=v id=a>X<span id=b>X<br>X</span></div>",
        std::string(kBase) + ".v{line-height:60px;writing-mode:" + wm + "} #b{display:inline-block;line-height:20px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(60)) << wm;
    EXPECT_EQ(l.at(p.el("#b")), R(std::string(wm) == "vertical-rl" ? 20 : 0, 20, 40, 20)) << wm;
    EXPECT_TRUE(cx.refused.features.empty()) << wm;
  }
}

// dominant-baseline: alphabetic in a column of mixed text puts the line's baseline on the alphabetic one (16px of
// ascent to the right, 4px of descent to the left), but the block's exported baseline is still its central one, which
// a parent aligns it by: 6px right of the alphabetic one in Ahem, 10px from the block-start (right) edge.
TEST(Columns, AnotherDominantBaselineKeepsTheCentralExport) {
  Page p("<div class=v id=a>XX XXX</div>", std::string(kBase) + ".v{writing-mode:vertical-rl;dominant-baseline:alphabetic}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  GLAY_Baselines bl = l.baselines[p.el("#a")];
  ASSERT_TRUE(bl.has_first);
  EXPECT_EQ(glay_unit_to_raw(bl.first), px(10));
  EXPECT_EQ(glay_unit_to_raw(bl.last), px(30));
  EXPECT_TRUE(cx.refused.features.empty());
}

// text-box-trim in a column (CSS Inline 3, 6.1): 40px lines of 20px Ahem trim 10px from the first column's block-start
// side and the last's block-end side, whichever side the block starts on.
TEST(Columns, TextBoxTrim) {
  for (const char * wm : {"vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr"}) {
    Page p("<div class=v id=a>XX XXX</div>",
        std::string(kBase) + ".v{writing-mode:" + wm + ";line-height:40px;text-box-trim:trim-both}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).w, px(80 - 20)) << wm;
    EXPECT_TRUE(cx.refused.features.empty()) << wm;
  }
}

// text-box-trim on an inline box in a column: its block-start is line-over but in `vertical-lr`, whose block-start side is
// the line-under one. Ahem's cap height is its ascent, so only a trimmed under side loses its 4px of descent.
TEST(Columns, TextBoxTrimOnAnInlineBox) {
  const struct {
    const char * sheet;
    double width;
  } cases[] = {
      {"writing-mode:vertical-rl}#s{text-box:trim-start cap alphabetic", 20},
      {"writing-mode:vertical-rl}#s{text-box:trim-end cap alphabetic", 16},
      {"writing-mode:vertical-lr;text-orientation:sideways}#s{text-box:trim-start cap alphabetic", 16},
      {"writing-mode:vertical-lr;text-orientation:sideways}#s{text-box:trim-end cap alphabetic", 20},
      {"writing-mode:sideways-lr}#s{text-box:trim-start cap alphabetic", 20},
  };
  for (const auto & k : cases) {
    Page p("<div class=v id=a><span id=s>XX</span></div>", std::string(kBase) + ".v{" + k.sheet + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")).w, px(k.width)) << k.sheet;
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet;
  }
}

// text-fit in a column scales along it: "XX" (40px) in a 100px column grows by 2.5 to fill it, and the column of a
// normal line height (Ahem's 1em) with it, to 50px.
TEST(Columns, TextFit) {
  Page p("<div class=v id=a>XX</div>",
      std::string(kBase) + ".v{writing-mode:vertical-rl;height:100px;line-height:normal;text-fit:grow per-line-all}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).w, px(50));
  EXPECT_TRUE(cx.refused.features.empty());
}

// An inline box of nothing but the white space collapsed at a soft wrap has one fragment, in a column as in a row: none on
// the line where only the space of it is.
TEST(Columns, ABoxOfCollapsedSpaceAtAWrap) {
  for (const char * mode : {"horizontal-tb", "vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr"}) {
    SCOPED_TRACE(mode);
    Page p("<div>XX <b> </b> XX</div>", std::string("body{font:20px/20px Ahem} div{width:50px;height:50px;writing-mode:") + mode + "}");
    Context cx(p);
    Laid out;
    lay(out, cx);
    EXPECT_EQ(out.rects[p.el("b")].size(), 1u);
    EXPECT_EQ(out.lines[p.el("div")].size(), 2u);
  }
}

// A ::first-line that changes the line height of vertical text changes its first column only (CSS Pseudo 4, 2.3).
TEST(Columns, FirstLineLineHeight) {
  Page p("<div class=v id=a>XX XX</div>",
      std::string(kBase) + ".v{writing-mode:vertical-rl;height:40px} .v::first-line{line-height:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const void * a = p.el("#a");
  ASSERT_EQ(l.lines[a].size(), 2u);
  EXPECT_EQ(l.at(a).w, px(60));
  EXPECT_EQ(l.lines[a][0], R(20, 0, 40, 40));
  EXPECT_EQ(l.lines[a][1], R(0, 0, 20, 40));
  EXPECT_TRUE(cx.refused.features.empty());
}

// What is refused of columns, by name: an initial letter (its geometry is built for rows), and an atomic inline aligned
// by a baseline of its content that layout does not keep; everything else a row takes, a column takes.
TEST(Refusals, WhatAColumnCannotHold) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature;
  } cases[] = {
      {"<div class=v>X<span>X</span></div>", ".v{writing-mode:vertical-rl}", nullptr},
      {"<div class=v>X<span style='font-size:30px'>X</span></div>", ".v{writing-mode:vertical-rl}", nullptr},
      {"<div class=v>X<span style='line-height:30px'>X</span></div>", ".v{writing-mode:vertical-rl}", nullptr},
      {"<div class=v>X<span style='vertical-align:5px'>X</span></div>", ".v{writing-mode:vertical-rl}", nullptr},
      {"<div class=v>X</div>", ".v{writing-mode:vertical-rl;dominant-baseline:alphabetic}", nullptr},
      {"<div class=v>X</div>", ".v{writing-mode:vertical-rl;text-box-trim:trim-both}", nullptr},
      {"<div class=v>X</div>", ".v{writing-mode:vertical-rl;text-fit:grow}", nullptr},
      // A vertical inline-block with a line has its line's baseline set, whichever of them it is aligned by.
      {"<div class=v>X<span class=i>Y</span></div>", ".v{writing-mode:vertical-rl} .i{display:inline-block}", nullptr},
      {"<div class=v>X<span class=i>Y</span></div>", ".v{writing-mode:vertical-rl;dominant-baseline:alphabetic} .i{display:inline-block}",
          nullptr},
      {"<div class=v>X<span class=i>Y</span></div>", ".v{writing-mode:sideways-rl} .i{display:inline-block;writing-mode:horizontal-tb}",
          nullptr},
      {"<div class=v>X<span class=i>Y</span></div>",
          ".v{writing-mode:vertical-rl;text-orientation:sideways} .i{display:inline-block;writing-mode:horizontal-tb}", nullptr},
      {"<div class=v>X<span class=i>Y</span></div>",
          ".v{writing-mode:vertical-rl} .i{display:inline-block;writing-mode:horizontal-tb;vertical-align:top}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-rl} .v::first-line{font-size:30px}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-rl} .v::first-line{letter-spacing:5px}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-rl} .v::first-line{font-size-adjust:0.4}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-rl} .v::first-line{font-variation-settings:'wght' 700}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-rl} .v::first-line{font-kerning:none}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-rl} .v::first-letter{initial-letter:2}", nullptr},
      {"<div class=v>XX XX</div>", ".v{writing-mode:vertical-lr} .v::first-letter{initial-letter:2}", nullptr},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + k.sheet);
    Context cx(p, false);
    {
      Laid discarded;
      ASSERT_NO_FATAL_FAILURE(lay(discarded, cx));
    }
    if (k.feature) {
      ASSERT_FALSE(cx.refused.features.empty()) << k.body << k.sheet;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.body << k.sheet;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.body << k.sheet << ": " << cx.refused.features[0];
    }
  }
}

// The line height quirks in a column (the Quirks Mode Standard §3.3 and §3.4, in quirks and limited-quirks mode alike;
// CSS Writing Modes 4, 3): a column has no strut, so one holding only a 10px-wide atomic inline is 10px thick, where
// no-quirks mode's is the block's 20px line height; text keeps its line height; and an empty inline box adds nothing
// unless it has inline-axis border or padding, which in a vertical writing mode is its top or bottom one (§3.3 names the
// box's vertical writing mode): its left padding is block-axis there and does not keep the quirk off.
TEST(Columns, TheLineHeightQuirks) {
  struct Case {
    const char * body;
    double quirks_w, standard_w; // #a's width, its one column's thickness
  } cases[] = {
      {"<div class=v id=a>X</div>", 20, 20},
      {"<div class=v id=a><span class=h></span></div>", 10, 20},
      {"<div class=v id=a><span class=h></span><span></span></div>", 10, 20},
      {"<div class=v id=a><span class=h></span><span style='padding-top:1px'></span></div>", 20, 20},
      {"<div class=v id=a><span class=h></span><span style='padding-left:1px'></span></div>", 10, 20},
  };
  for (const char * mode : {"vertical-rl", "vertical-lr"}) {
    const std::string sheet = std::string(kBase) + ".v{writing-mode:" + mode +
                              "} .h{display:inline-block;writing-mode:horizontal-tb;width:10px;height:10px}";
    for (const Case & k : cases) {
      for (GLAY_DocumentMode dm : {GLAY_DOCUMENT_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS, GLAY_DOCUMENT_NO_QUIRKS}) {
        Page p(k.body, sheet, dm == GLAY_DOCUMENT_QUIRKS);
        Context cx(p, true, dm);
        Laid l;
        ASSERT_NO_FATAL_FAILURE(lay(l, cx));
        EXPECT_EQ(l.at(p.el("#a")).w, px(dm == GLAY_DOCUMENT_NO_QUIRKS ? k.standard_w : k.quirks_w)) << k.body << " " << mode << " " << dm;
      }
    }
  }
}

// A writing-mode edit lays the content out again in columns, as a layout from scratch does, and back.
TEST(Cache, AWritingModeEditEqualsScratch) {
  Page live("<div id=a>XX <span id=s>XXX</span> X</div><div id=b>Y</div>",
      std::string(kBase) + "#a{height:100px;width:100px} .v{writing-mode:vertical-rl} .l{writing-mode:vertical-lr;direction:rtl}"
                           " .w{writing-mode:sideways-lr}");
  Context inc(live);
  {
    Laid discarded;
    ASSERT_NO_FATAL_FAILURE(lay(discarded, inc));
  }
  for (const char * cls : {"v", "l", "w", "", "v"}) {
    GMARK_Tree_Node * n = live.el("#a");
    ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
    live.sync();
    GLAY_Change ch{n, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
    Laid got;
    ASSERT_NO_FATAL_FAILURE(lay(got, inc));
    Context scratch(live);
    Laid want;
    ASSERT_NO_FATAL_FAILURE(lay(want, scratch));
    for (const char * sel : {"#a", "#s", "#b"}) {
      EXPECT_EQ(got.at(live.el(sel)), want.at(live.el(sel))) << cls << " " << sel;
    }
    EXPECT_EQ(got.lines[live.el("#a")], want.lines[live.el("#a")]) << cls;
    EXPECT_TRUE(scratch.refused.features.empty()) << cls;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
