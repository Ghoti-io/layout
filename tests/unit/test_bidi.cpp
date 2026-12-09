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

// unicode-bidi in inline formatting contexts (step 3.3g; CSS Writing Modes 4, 2.2 to 2.4; CSS 2 §8.6, §9.10): embeddings,
// overrides, isolates and plaintext on inline boxes and on block containers, an inline box split by reordering, and
// what layout-inline's one control per span cannot carry, refused by name. Text is set in Ahem, whose letters are a
// 1em square and which has no Hebrew: a Hebrew letter is its .notdef glyph, also 1em, and its bidi class is still R.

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

// Every case: 20px Ahem on 20px lines, in a 200px block.
const char * const kBase = "body{font:20px/20px Ahem} div{width:200px}";

} // namespace

// An embedding opens a level round the box's content (UAX #9, X2 and X3): in a right-to-left one, "ab", Hebrew, "cd"
// read as one right-to-left level-1 run holding two level-2 ones, so cd comes first from the left; without it, the
// letters stay in logical order.
TEST(Inline, EmbedReorders) {
  for (int embed = 0; embed < 2; embed++) {
    Page p("<div><span id=e><span id=p>ab</span>א<span id=q>cd</span></span></div>",
        std::string(kBase) + (embed ? "#e{unicode-bidi:embed;direction:rtl}" : "#e{direction:rtl}"));
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#p")), R(embed ? 60 : 0, 0, 40, 20)) << embed;
    EXPECT_EQ(l.at(p.el("#q")), R(embed ? 0 : 60, 0, 40, 20)) << embed;
    EXPECT_EQ(l.at(p.el("#e")), R(0, 0, 100, 20)) << embed;
    EXPECT_EQ(l.rects[p.el("#e")].size(), 1u) << embed;
    EXPECT_TRUE(cx.refused.features.empty()) << embed;
  }
}

// An override sets every character in its direction (X4, X5): "abcd" right to left reads dcba.
TEST(Inline, OverrideReversesLetters) {
  Page p("<div><span id=o><span id=p>ab</span><span id=q>cd</span></span>x</div>",
      std::string(kBase) + "#o{unicode-bidi:bidi-override;direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#q")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#p")), R(40, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#o")), R(0, 0, 80, 20));
  EXPECT_TRUE(cx.refused.features.empty());
}

// An isolate is one neutral to the text round it (X5a, W1): in a right-to-left paragraph "אב ab 12" (160px,
// set from the right at 40), "ab" and "12" are one left-to-right run without it (European numbers after a Latin letter
// are Latin, W7), and with it the digits stand alone after the isolate, read from the right.
TEST(Inline, IsolateKeepsItsContentApart) {
  for (int iso = 0; iso < 2; iso++) {
    Page p("<div id=a><span id=p>אב</span> <span id=s>ab</span> <span id=n>12</span></div>",
        std::string(kBase) + "#a{direction:rtl}" + (iso ? " #s{unicode-bidi:isolate;direction:ltr}" : ""));
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#p")), R(160, 0, 40, 20)) << iso;
    EXPECT_EQ(l.at(p.el("#s")), R(iso ? 100 : 40, 0, 40, 20)) << iso;
    EXPECT_EQ(l.at(p.el("#n")), R(iso ? 40 : 100, 0, 40, 20)) << iso;
    EXPECT_TRUE(cx.refused.features.empty()) << iso;
  }
}

// An isolate's content is one stretch of its line, whatever reorders inside it: a left-to-right isolate of "ab" and
// Hebrew in a right-to-left paragraph is one fragment, 100px, set from the right.
TEST(Inline, AnIsolateIsOneFragment) {
  Page p("<div id=a><span id=u>ab גד</span></div>", std::string(kBase) + "#a{direction:rtl} #u{unicode-bidi:isolate;direction:ltr}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.rects[p.el("#u")].size(), 1u);
  EXPECT_EQ(l.at(p.el("#u")), R(100, 0, 100, 20));
}

// Reordering can split an inline box apart on its line (CSS 2 §9.10): "a א" in a span before another Hebrew letter,
// in a left-to-right paragraph, puts the outside letter between the span's two pieces (the right-to-left run reads
// בא from the left), so the span is two fragments.
TEST(Inline, ReorderingSplitsABox) {
  Page p("<div><span id=s>a א</span>ב</div>", kBase);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const void * s = p.el("#s");
  ASSERT_EQ(l.rects[s].size(), 2u);
  std::vector<Rect> got = l.rects[s];
  std::sort(got.begin(), got.end(), [](const Rect & x, const Rect & y) { return x.x < y.x; });
  EXPECT_EQ(got[0], R(0, 0, 40, 20));
  EXPECT_EQ(got[1], R(60, 0, 20, 20));
  EXPECT_TRUE(cx.refused.features.empty());
}

// A box's edges are on the sides its own direction names (CSS 2 §8.6, CSS Writing Modes 4, 2.4.5.2), whichever way its
// text reads and whatever its paragraph's direction: its start edge (a right-to-left box's right padding, 3px; a
// left-to-right box's left padding, 7px) is on that side of its content, which the span inside it shows; broken over
// two lines, a right-to-left box's start edge ends its first line and its end edge (its left padding) begins its last,
// in a left-to-right paragraph.
TEST(Inline, EdgesAreOnTheSidesTheBoxsDirectionNames) {
  Page p("<div id=a>a<span class=e id=s dir=rtl><span id=s1>bc</span></span></div>"
         "<div id=b dir=rtl>א<span class=e id=t><span id=t1>ab</span></span></div>"
         "<div id=c style='width:60px'><span class=e id=u dir=rtl><span id=u1>ab cd</span></span></div>",
      std::string(kBase) + ".e{padding:0 3px 0 7px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#s")), R(20, 0, 50, 20));
  EXPECT_EQ(l.at(p.el("#s1")), R(27, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(130, 20, 50, 20));
  EXPECT_EQ(l.at(p.el("#t1")), R(137, 20, 40, 20));
  const void * u = p.el("#u");
  const void * u1 = p.el("#u1");
  ASSERT_EQ(l.rects[u].size(), 2u);
  EXPECT_EQ(l.rects[u][0], R(0, 40, 43, 20));
  EXPECT_EQ(l.rects[u][1], R(0, 60, 47, 20));
  ASSERT_EQ(l.rects[u1].size(), 2u);
  EXPECT_EQ(l.rects[u1][0], R(0, 40, 40, 20));
  EXPECT_EQ(l.rects[u1][1], R(7, 60, 40, 20));
}

// A plaintext block's paragraph takes its direction from its first strong character (CSS Writing Modes 4, 2.2; UAX #9,
// P2 and P3, "rather than by the direction property"), and with none is left to right (P3); its lines align by it.
TEST(Block, PlaintextFindsItsDirection) {
  Page p("<div class=p id=a>אב <span id=s>ab</span></div><div class=p id=b>ab <span id=t>cd</span></div>"
         "<div class=p id=c>12 <span id=u>34</span></div><div class=p id=d>‏<span id=w>ab</span></div>",
      std::string(kBase) + ".p{unicode-bidi:plaintext;direction:rtl} #a{direction:ltr}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // Right to left, 100px from the right: the Hebrew at 160, the Latin at 100.
  EXPECT_EQ(l.at(p.el("#s")), R(100, 0, 40, 20));
  // Left to right, though the block is rtl: from the left.
  EXPECT_EQ(l.at(p.el("#t")), R(60, 20, 40, 20));
  // No strong character: left to right though the block is rtl, so from the left, 12 then 34.
  EXPECT_EQ(l.at(p.el("#u")), R(60, 40, 40, 20));
  // A right-to-left mark first: rtl, the Latin set at the right (the mark has no advance).
  EXPECT_EQ(l.at(p.el("#w")).x + l.at(p.el("#w")).w, px(200));
  EXPECT_TRUE(cx.refused.features.empty());
}

// bidi-override on a block container overrides all of its inline content in its direction (CSS Writing Modes 4, 2.2).
TEST(Block, OverrideReversesAllOfIt) {
  Page p("<div id=a><span id=p>ab</span> <span id=q>cd</span>e</div>", std::string(kBase) + "#a{unicode-bidi:bidi-override;direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#q")), R(100, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#p")), R(160, 0, 40, 20));
  EXPECT_TRUE(cx.refused.features.empty());
}

// What one control per span cannot carry, and the edges of a box bidi reordering may split, refused by name.
TEST(Refusals, WhatOneControlASpanCannotCarry) {
  const char * edges = "margin, border or padding on an inline box that bidi reordering may split (CSS Writing Modes 4, "
                       "2.4.5.1 counts it split even where its parts end up side by side; layout-inline joins parts that "
                       "nothing lies between) (1b)";
  const char * clone = "box-decoration-break: clone on an inline box with margin, border or padding that bidi reordering "
                       "may split (each fragment takes its edges; layout-inline repeats them on each line, not on each "
                       "piece of one) (1b)";
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature;
  } cases[] = {
      {"<div>a<span class=i>b</span></div>", ".i{unicode-bidi:isolate}", nullptr},
      {"<div>a<span class=i>b<b>c</b></span></div>", ".i{unicode-bidi:isolate}",
          "unicode-bidi: isolate, isolate-override or plaintext on an inline box whose content is more than one text run (1b)"},
      {"<div>a<span class=i>b<b>c</b></span></div>", ".i{unicode-bidi:embed}", nullptr},
      {"<div>a<span class=i>b<b class=i>c</b></span></div>", ".i{unicode-bidi:embed}",
          "unicode-bidi other than normal on an inline box in another that has one (1b)"},
      {"<div>a<span class=i>b<br>c</span></div>", ".i{unicode-bidi:embed}",
          "unicode-bidi other than normal on an inline box that holds a forced line break (1b)"},
      {"<div class=i>a<br>b</div>", ".i{unicode-bidi:plaintext}",
          "unicode-bidi: plaintext on a block container whose inline content has a forced line break (1b)"},
      {"<div class=o>a<span class=i>b</span></div>", ".o{unicode-bidi:bidi-override} .i{unicode-bidi:embed}",
          "unicode-bidi other than normal on an inline box in a block container of bidi-override, isolate-override or plaintext (1b)"},
      {"<div class=o style='white-space:pre'>a\nb</div>", ".o{unicode-bidi:isolate-override}",
          "unicode-bidi: bidi-override or isolate-override on a block container whose text keeps a segment break (1b)"},
      // The segment break is kept by the white space of the box its text is in, not the block container's.
      {"<div class=o>a<span style='white-space:pre'>\nb</span></div>", ".o{unicode-bidi:isolate-override}",
          "unicode-bidi: bidi-override or isolate-override on a block container whose text keeps a segment break (1b)"},
      {"<div class=o style='white-space:pre'>a<span style='white-space:normal'>\nb</span></div>", ".o{unicode-bidi:isolate-override}",
          nullptr},
      // Edges on a box whose text is at one level, whichever way it reads and whatever the box's direction: one piece.
      {"<div>a<span class=e>bc</span></div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div dir=rtl>א<span class=e>בג</span></div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div dir=rtl>א<span class=e>12</span></div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div dir=rtl>א<span class=e>ab</span></div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div>a<span class=e>אב</span></div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div>a<span class=e dir=rtl>bc</span></div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div>a<span class=e>bc</span></div>", ".e{padding:0 3px 0 7px;unicode-bidi:bidi-override;direction:rtl}", nullptr},
      {"<div>a<span class=e>!</span>b</div>", ".e{padding:0 3px 0 7px}", nullptr},
      {"<div>א<span class=e>!</span>ב</div>", ".e{padding:0 3px 0 7px}", nullptr},
      // Text that may be at the embedding's level and above it: the box may be split.
      {"<div>a<span class=e>bא</span></div>", ".e{padding:0 3px 0 7px}", edges},
      {"<div>a<span class=e>b א</span>ב</div>", ".e{padding:0 3px 0 7px}", edges},
      {"<div>a<span class=e>אב </span>ג</div>", ".e{padding:0 3px 0 7px}", edges},
      {"<div dir=rtl>א<span class=e>a 1</span></div>", ".e{padding:0 3px 0 7px}", edges},
      {"<div>a<span class=e>b א</span>ב</div>", ".e{padding:0 3px 0 7px;box-decoration-break:clone}", clone},
      // Its own isolate keeps it together, and so does an override round it, and its own embedding two levels above
      // the paragraph's where nothing else in the paragraph embeds.
      {"<div>a<span class=e>b א</span>ב</div>", ".e{padding:0 3px 0 7px;unicode-bidi:embed}", nullptr},
      {"<div>a<span class=e>b א</span>1</div>", ".e{padding:0 3px 0 7px;unicode-bidi:isolate;direction:rtl}", nullptr},
      // Its own embedding one level above the paragraph's, where a number after it is above it too (U+0661 at 2,
      // with the box's b, round its א at 1), or beside another embedding: it may be split.
      {"<div>a<span class=e>b א</span>\xD9\xA1</div>", ".e{padding:0 3px 0 7px;unicode-bidi:embed;direction:rtl}", edges},
      {"<div>a<span class=e>b א</span><span class=i>ב</span></div>",
          ".e{padding:0 3px 0 7px;unicode-bidi:embed} .i{unicode-bidi:embed}", edges},
      {"<div class=o>a<span class=e>b א</span>ב</div>", ".o{unicode-bidi:bidi-override} .e{padding:0 3px 0 7px}", nullptr},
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

// A unicode-bidi or direction edit lays the paragraph out again as a layout from scratch does.
TEST(Cache, ABidiEditEqualsScratch) {
  Page live("<div id=a>אב <span id=s>ab</span> <span id=n>12</span></div>",
      std::string(kBase) + ".r{direction:rtl} .i{unicode-bidi:isolate;direction:ltr} .o{unicode-bidi:bidi-override;direction:rtl}"
                           " .p{unicode-bidi:plaintext}");
  Context inc(live);
  {
    Laid discarded;
    ASSERT_NO_FATAL_FAILURE(lay(discarded, inc));
  }
  struct Edit {
    const char * sel;
    const char * cls;
  } edits[] = {{"#a", "r"}, {"#s", "i"}, {"#s", "o"}, {"#s", ""}, {"#a", "p"}, {"#a", "o"}, {"#a", ""}};
  for (const Edit & ed : edits) {
    GMARK_Tree_Node * n = live.el(ed.sel);
    ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", ed.cls, std::strlen(ed.cls)), GMARK_TREE_OK);
    live.sync();
    GLAY_Change ch{n, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
    Laid got;
    ASSERT_NO_FATAL_FAILURE(lay(got, inc));
    Context scratch(live);
    Laid want;
    ASSERT_NO_FATAL_FAILURE(lay(want, scratch));
    for (const char * sel : {"#a", "#s", "#n"}) {
      EXPECT_EQ(got.rects[live.el(sel)], want.rects[live.el(sel)]) << ed.sel << "." << ed.cls << " " << sel;
    }
    EXPECT_TRUE(scratch.refused.features.empty()) << ed.cls;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
