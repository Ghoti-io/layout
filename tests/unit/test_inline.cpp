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

// Inline formatting contexts (design.md §12): box generation for inline content (CSS 2 §9.2.1.1, §9.2.2.1), line
// boxes through layout-inline (§9.4.2, §10.8), inline boxes' fragments, and what is refused. Text is set in Ahem
// (ascent 0.8em, descent 0.2em, no line gap; every glyph a 1em square), so every expected length is worked by hand
// from the section it names.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {

// Every fragment's physical border box in the initial containing block, by node (an inline box has one a line), and
// the line fragments (no box) of each laid-out box, in order.
struct Laid {
  std::map<const void *, std::vector<Rect>> rects;
  std::map<const void *, std::vector<Rect>> lines;               // by the node of the box the lines are in
  std::map<const void *, std::vector<const GLAY_Fragment *>> line_fragments;
  std::map<const void *, GLAY_Baselines> baselines;
  std::map<const void *, std::vector<bool>> clamped;      // each fragment's flag, by node; a line's under its owner's node
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), lines(std::move(o.lines)), line_fragments(std::move(o.line_fragments)),
      baselines(std::move(o.baselines)), clamped(std::move(o.clamped)), result(o.result) {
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
      out.line_fragments[owner].push_back(k);
      out.clamped[owner].push_back(glay_fragment_clamped(k));
    } else if (glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.rects[glay_box_node(b)].push_back(r);
      out.clamped[glay_box_node(b)].push_back(glay_fragment_clamped(k));
      out.baselines[glay_box_node(b)] = glay_fragment_baselines(k);
      next = glay_box_node(b);
    }
    collect(k, r.x, r.y, next, out);
  }
}

void lay(Laid & out, Context & cx, const GLAY_Environment & env = viewport(), GLAY_Result want = GLAY_OK, GLAY_Error * err = nullptr) {
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(cx.c, &env, &out.result, &e);
  ASSERT_EQ(r, want) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (err) {
    *err = e;
  }
  if (r == GLAY_OK) {
    collect(glay_layout_result_fragment(out.result), 0, 0, nullptr, out);
  }
}

// The page's body: every case styles it 20px/1 Ahem.
const char * const kBase = "body{font:20px/1 Ahem}";

// The boxes a node generated, in tree order.
std::vector<const GLAY_Box *> boxes_of(const GLAY_Box * root, const void * node) {
  std::vector<const GLAY_Box *> out;
  std::vector<const GLAY_Box *> stack{root};
  while (!stack.empty()) {
    const GLAY_Box * b = stack.back();
    stack.pop_back();
    if (glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.push_back(b);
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

const GLAY_Box * icb_box(const Laid & l) {
  return glay_fragment_box(glay_layout_result_fragment(l.result));
}

} // namespace

// ---- lines (CSS 2 §9.4.2, §10.6.3, §10.8.1) ----

// Each line is a fragment with no box, a child of its block container's fragment, as wide as the content box; the
// container's auto height is the lines', and its baselines are the first and the last line's.
TEST(Lines, TextMakesLineFragmentsAndTheHeight) {
  Page p("<div id=a>XX XX XX</div><div id=b></div>", std::string(kBase) + "#a{width:60px;padding:3px} #b{height:1px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const void * a = p.el("#a");
  ASSERT_EQ(l.lines[a].size(), 3u);
  for (size_t i = 0; i < 3; i++) {
    EXPECT_EQ(l.lines[a][i], R(3, 3 + 20.0 * double(i), 60, 20)) << i;
  }
  EXPECT_EQ(l.at(a), R(0, 0, 66, 66));
  EXPECT_EQ(l.at(p.el("#b")).y, px(66));
  // Baselines: the line's top plus Ahem's ascent, 16px, from the border box's top.
  GLAY_Baselines bl = l.baselines[a];
  ASSERT_TRUE(bl.has_first);
  ASSERT_TRUE(bl.has_last);
  EXPECT_EQ(glay_unit_to_raw(bl.first), px(3 + 16));
  EXPECT_EQ(glay_unit_to_raw(bl.last), px(3 + 40 + 16));
}

// A browser rounds the half-leading that centers the font in a line to whole device pixels: a 13px font in a 30px line has 8.5px
// of it above the text at a ratio of 2 and 8px at 1. Ahem's ascent and descent (0.8em and 0.2em, 10.4px and 2.6px) are on
// whole device pixels too, 10px and 3px or 10.5px and 2.5px, so the baseline stands 18px and 19px down the line.
TEST(Lines, TheHalfLeadingIsRoundedToDevicePixelsAtTheEnvironmentsRatio) {
  struct Row { double ratio; double baseline; };
  for (const Row & row : {Row{1.0, 18}, Row{2.0, 19}, Row{4.0, 19}}) {
    const AtRatio at(row.ratio);
    Page p("<div id=a>XXX</div>", "body{font:13px/30px Ahem}");
    Context cx(p);
    GLAY_Environment env = viewport();
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
    GLAY_Baselines bl = l.baselines[p.el("#a")];
    ASSERT_TRUE(bl.has_first);
    EXPECT_EQ(glay_unit_to_css_px(bl.first, row.ratio), row.baseline) << row.ratio;
    EXPECT_EQ(l.at(p.el("#a")).h, px(30) * row.ratio) << row.ratio;
  }
}

// A font's ascent, descent and line gap are each at the nearest whole device pixel (design.md §12, "Font metrics on device
// pixels"), in a line of normal height, an inline box, a baseline and what is aligned by them.
TEST(Lines, AscentAndDescentAreOnDevicePixelsAtTheEnvironmentsRatio) {
  struct Row { double ratio, ascent, descent; };
  for (const Row & row : {Row{1.0, 10, 3}, Row{2.0, 10, 2.5}, Row{1.25, 10.4, 2.4}}) { // Ahem at 12.5px: 10px and 2.5px
    const AtRatio at(row.ratio);
    Page p("<div id=a><span id=s>X</span></div><div id=b>X<span id=t></span></div>"
           "<div id=f><div id=g>X</div><div id=h></div></div>",
        "body{font:12.5px/normal Ahem} #t{display:inline-block;width:5px;height:4px;vertical-align:text-bottom}"
        "#f{display:flex;align-items:baseline} #h{width:5px;height:20px}");
    Context cx(p);
    GLAY_Environment env = viewport();
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, env));
    const double line = row.ascent + row.descent, unit = 64.0 * row.ratio;
    EXPECT_NEAR(l.at(p.el("#a")).h / unit, line, 0.02) << row.ratio;
    EXPECT_NEAR(l.at(p.el("#s")).h / unit, line, 0.02) << row.ratio;
    EXPECT_NEAR(glay_unit_to_css_px(l.baselines[p.el("#a")].first, row.ratio), row.ascent, 0.02) << row.ratio;
    EXPECT_NEAR((l.at(p.el("#t")).y - l.at(p.el("#b")).y) / unit, line - 4, 0.02) << row.ratio;
    EXPECT_NEAR((l.at(p.el("#g")).y - l.at(p.el("#f")).y) / unit, 20 - row.ascent, 0.02) << row.ratio;
  }
}

// Zoom multiplies the font size before its metrics go to whole pixels, and a line height below the font's leaves a negative
// half over the text, the whole pixel at or below it.
TEST(Lines, MetricsAreRoundedAfterZoomAndANegativeHalfLeadingDownward) {
  Page p("<div id=a><span id=s>X</span></div><div id=b><span id=t>X</span></div>",
      "body{font:12.5px/normal Ahem} #a{zoom:2} #b{line-height:12px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(25)); // 20px and 5px, not twice 10px and 3px
  EXPECT_EQ(l.at(p.el("#b")).h, px(12));
  EXPECT_EQ(l.at(p.el("#t")).y - l.at(p.el("#b")).y, px(-1));
  EXPECT_EQ(l.at(p.el("#t")).h, px(13));
}

// The glyph data stays reachable from a line's fragment (for painting, through an internal accessor until step 5).
TEST(Lines, TheGlyphDataIsReachableFromALine) {
  Page p("<div id=a>XX YY</div>", std::string(kBase) + "#a{width:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const auto & lf = l.line_fragments[p.el("#a")];
  ASSERT_EQ(lf.size(), 2u);
  const char * text = nullptr;
  size_t length = 0;
  const GLAYINLINE_Line * second = glay__inline_fragment_line(lf[1], &text, &length);
  ASSERT_NE(second, nullptr);
  ASSERT_EQ(length, 5u);
  EXPECT_EQ(std::string(text, length), "XX YY");
  size_t glyphs = 0;
  for (size_t i = 0; i < second->run_count; i++) {
    EXPECT_EQ(second->runs[i].face, glay_test_ahem());
    EXPECT_GE(second->runs[i].start, 3u); // the second line holds YY
    glyphs += second->runs[i].glyph_count;
  }
  EXPECT_EQ(glyphs, 2u);
  // A fragment with a box has none.
  EXPECT_EQ(glay__inline_fragment_line(glay_layout_result_fragment(l.result), nullptr, nullptr), nullptr);
}

// The strut (§10.8.1): the line starts from the block's font and line height, so smaller text on the baseline makes
// no shorter line; a taller line-height on an inline box makes it taller by its half-leading on each side.
TEST(Lines, TheStrutAndLineHeight) {
  Page p("<div id=a><span id=s>XX</span></div><div id=b>X<span id=t>X</span></div><div id=c><span id=u>X</span></div>",
      std::string(kBase) + "#s{font-size:10px} #t{line-height:50px} #c{line-height:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // The 10px box sits on the 16px baseline: its content area is 8px up and 2px down.
  EXPECT_EQ(l.at(p.el("#a")).h, px(20));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 16 - 8, 20, 10));
  // 50px line-height: 15px of half-leading each side of a 20px content area, so the line is 50px and the box's content
  // area is 15px down it.
  EXPECT_EQ(l.at(p.el("#b")).h, px(50));
  EXPECT_EQ(l.at(p.el("#t")), R(20, 20 + 15, 20, 20));
  // The block's own 40px line-height: the strut's half-leading is 10px.
  EXPECT_EQ(l.at(p.el("#c")).h, px(40));
  EXPECT_EQ(l.at(p.el("#u")).y, px(70 + 10));
}

// An inline box with no content but an edge is not phantom: its layout bounds are its content area and the half-leading
// of its own line-height, as a box with text's are (§10.8.1).
TEST(Lines, AnEmptyInlineBoxHasItsLineHeight) {
  Page p("<div id=a><span id=s></span></div>", std::string(kBase) + "#s{padding-left:1px;line-height:60px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(60));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 1, 20));
}

// vertical-align lengths and percentages (of the box's own line-height) raise or lower the box, and the line grows.
TEST(Lines, VerticalAlignShifts) {
  Page p("<div id=a>X<span id=s>X</span></div><div id=b>X<span id=t>X</span></div><div id=c>X<span id=u>X</span></div>"
         "<div id=d>X<span id=v>X</span></div>",
      std::string(kBase) + "#s{vertical-align:10px} #t{vertical-align:-25%;line-height:40px} #u{vertical-align:sub}"
                           " #v{font-size:10px;vertical-align:super}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(16 + 10 + 4));
  EXPECT_EQ(l.at(p.el("#s")).y, 0);
  // -25% of 40px lowers by 10px: the box's 10px of half-leading below its 4px descent reaches 24px under the baseline,
  // and its top (26px above its own baseline) 16px above the line's, the strut's.
  EXPECT_EQ(l.at(p.el("#b")).h, px(16 + 24));
  // sub lowers by a fifth of the parent's font-size and 1px, 5px (design.md §12).
  EXPECT_EQ(l.at(p.el("#c")).h, px(16 + 5 + 4));
  EXPECT_EQ(l.at(p.el("#u")).y, l.at(p.el("#c")).y + px(5));
  // super raises by a third of the parent's (20px, not its own 10px) and 1px, down to 1/64 px: 7.65625px.
  EXPECT_EQ(l.at(p.el("#v")).y, l.at(p.el("#d")).y + px(16) - 490 - px(8));
}

// `vertical-align: super` and `sub` move by a third and a fifth of the parent's used size and one px of the device, which
// neither the ratio nor `zoom` makes more of, the size to the nearest 1/64 px and the share down to one: what Chromium 159 gives, in 1/64 device px.
TEST(Lines, SuperAndSubMoveByAShareOfTheSizeAndADevicePx) {
  static const struct {
    double ratio;
    const char * parent;
    int32_t up, down;
  } cases[] = {
      {1, "font-size:10px", 277, 192},
      {1.5, "font-size:10px", 384, 256},
      {2, "font-size:10px", 490, 320},
      {1.5, "font-size:13.3px", 489, 319},
      {1, "font-size:20px;zoom:2", 917, 576},
      {1.5, "font-size:16px;zoom:1.5", 832, 524},
      {1, "font-size:0", 64, 64},
      {1, "font-size:13.3px;zoom:0.5", 206, 149}, // 6.65px is 426/64: 205 of the size as it is
  };
  for (const auto & c : cases) {
    const AtRatio at(c.ratio);
    Page p("<div><b id=a>X</b><b id=u style='vertical-align:super'>X</b><b id=d style='vertical-align:sub'>X</b></div>",
        "body{font:10px/1 Ahem}b{font-size:10px}div{" + std::string(c.parent) + "}", false, true);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).y - l.at(p.el("#u")).y, c.up) << c.ratio << " " << c.parent;
    EXPECT_EQ(l.at(p.el("#d")).y - l.at(p.el("#a")).y, c.down) << c.ratio << " " << c.parent;
  }
}

// CSS Display 3, 2.5: a `display: contents` element generates no box, but what is in it inherits from it, its text
// included (CSS Cascade 4, 3), so its text is set in its style: its white space is its own (CSS Text 3, 4.1.1), a line
// breaks between two characters as their nearest common ancestor's text-wrap-mode allows (5.1), and its letter spacing
// is the text's (8.2); its line height is not (ADisplayContentsElementHasNoStrut). In 20px Ahem, #m's Q is where the
// text before it ends: `pre` keeps two spaces (100px); `nowrap` keeps "Y Z" on one 60px line, a line breaking after X's
// space and after Z's (Q on the third line; wrapping, "X Y" and "Z Q"); `pre-line` breaks at the newline (Q 20px into
// the next line, also in a paragraph with a br); a contents element of `normal` in a `pre` one collapses its own spaces
// and keeps none of its parent's (200px); `letter-spacing` is the element's own (5px after Y and after Z, 70px).
TEST(Lines, ADisplayContentsElementsTextIsSetInItsStyle) {
  struct Case {
    const char * body;
    Rect m;
  } cases[] = {
      {"<div>X<span class=c style='white-space:pre'>Y  Z</span><span id=m>Q</span></div>", R(100, 0, 20, 20)},
      {"<div style='width:60px'>X <span class=c style='white-space:nowrap'>Y Z</span> <span id=m>Q</span></div>",
          R(0, 40, 20, 20)},
      {"<div style='width:60px'>X <span class=c>Y Z</span> <span id=m>Q</span></div>", R(40, 20, 20, 20)},
      {"<div>X<span class=c style='white-space:pre-line'>Y\nZ</span><span id=m>Q</span></div>", R(20, 20, 20, 20)},
      // So it does in a paragraph with a forced break, whose collapsing text has its segment breaks made spaces.
      {"<div>X<br><span class=c style='white-space:pre-line'>Y\nZ</span><span id=m>Q</span></div>", R(20, 40, 20, 20)},
      {"<div>X<span class=c style='white-space:pre'>Y  <span class=c style='white-space:normal'>Z  W</span>  V</span>"
       "<span id=m>Q</span></div>",
          R(200, 0, 20, 20)},
      {"<div>X<span class=c style='white-space:pre'><span class=c style='white-space:pre'>Y  Z</span></span>"
       "<span id=m>Q</span></div>",
          R(100, 0, 20, 20)},
      {"<div>X<span class=c style='letter-spacing:5px'>YZ</span><span id=m>Q</span></div>", R(70, 0, 20, 20)},
      {"<div>X<span class=c style='white-space:pre;letter-spacing:5px'>Y Z</span><span id=m>Q</span></div>",
          R(95, 0, 20, 20)},
      // Y and Z are each in a box that wraps, but their nearest common ancestor does not: no break between them, under
      // `break-all` as everywhere else, and one between Z and Q.
      {"<div style='width:20px;word-break:break-all'><span class=c style='white-space:nowrap'><b style='white-space:normal'>Y"
       "</b><b style='white-space:normal'>Z</b></span><span id=m>Q</span></div>",
          R(0, 20, 20, 20)},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + ".c{display:contents}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body;
    EXPECT_EQ(l.at(p.el("#m")), k.m) << k.body;
  }
}

// CSS Inline 3, 4.2, `baseline-shift: center`: the middle of a box, or of an atomic inline, on the middle of its line
// box; on a ruby box the line-relative values are ignored (CSS Ruby 1).
TEST(Lines, VerticalAlignCenterCentersInTheLineBox) {
  // A 100px line made by `#t`: a 20px box's content at 40, a 10px inline-block at 45.
  Page p("<div id=d><span id=t>x</span><span id=c>y</span><b id=a></b></div>",
      std::string(kBase) + "#t{line-height:100px} #c{vertical-align:center} b{display:inline-block;width:10px;height:10px;"
                           "vertical-align:center}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#d")).h, px(100));
  EXPECT_EQ(l.at(p.el("#c")).y, px(40));
  EXPECT_EQ(l.at(p.el("#a")).y, px(45));
}

// Line heights in a `display: contents` element (CSS Display 3, 2.5): what it holds is directly in the box it is in,
// whose layout bounds are its own (CSS Inline 3, 4.6), so neither the element's text nor its br makes a line of the
// element's 80px (20px lines; the br ends one, Y is on the next, 40px), whatever its white space, nor does a multiple
// of 4 (the box's is 1); a 20px box in it makes a 20px line, and the element has no strut or shift of its own: in a box
// raised 10px it is raised with it, once (16px of the strut's ascent and 10px more above the baseline, 30px). Where the
// box's line height is `normal` its layout bounds enclose every glyph directly in it, 40px Ahem's too (32px above the
// baseline, 8px below). Where it is not `normal` the box's bounds are its own font's alone (ignoring glyphs from other
// fonts), and text of another font in it adds nothing (each line box below is the box's strut): on 80px lines of 20px
// Ahem (46px above the baseline, 34px below), 40px Ahem (32px and 8px) or 10px Ahem; on lines of 2 (40px: 26px and
// 14px) or 20px (16px and 4px), 40px Ahem; on a 20px box's 30px lines (21px and 9px), 10px Ahem. Under the line height
// quirks and on lines shorter than that difference too (below).
TEST(Lines, ADisplayContentsElementHasNoStrut) {
  struct Case {
    const char * body;
    int h;
  } cases[] = {
      {"<div id=a>X<span class=c style='line-height:80px'>Y</span></div>", 20},
      {"<div id=a>X<span class=c style='line-height:4'>Y</span></div>", 20},
      {"<div id=a>X<span class=c style='line-height:80px'><br></span>Y</div>", 40},
      {"<div id=a>X<span class=c style='line-height:80px'><b style='line-height:20px'>Y</b></span></div>", 20},
      {"<div id=a>X<span class=c style='white-space:pre;line-height:80px'><b style='line-height:20px'>Y</b></span></div>", 20},
      {"<div id=a>X<span class=c style='white-space:pre;line-height:80px'><b style='line-height:20px'>Y</b> </span></div>", 20},
      {"<div id=a>X<span class=c><span class=c style='line-height:80px'>Y</span></span></div>", 20},
      {"<div id=a>X<span style='line-height:30px'><span class=c style='line-height:80px'>Y</span></span></div>", 30},
      {"<div id=a>X<span style='vertical-align:10px'><span class=c style='white-space:pre'>Y</span></span></div>", 30},
      {"<div id=a style='line-height:normal'>X<span class=c style='font-size:40px'>Y</span></div>", 40},
      {"<div id=a style='font:20px/80px Ahem'>X<span class=c style='white-space:pre;font-size:40px'>Y Y</span></div>", 80},
      {"<div id=a style='font:20px/2 Ahem'>X<span class=c style='white-space:pre;font-size:40px'>Y Y</span></div>", 40},
      {"<div id=a style='font:20px/80px Ahem'>X<span class=c style='white-space:pre;font-size:10px'>Y Y</span></div>", 80},
      {"<div id=a>X<span class=c style='font-size:40px'>Y</span></div>", 20},
      {"<div id=a>X<span style='line-height:30px'><span class=c style='font-size:10px'>Y</span></span></div>", 30},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + "#a{line-height:20px} .c{display:contents}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body;
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.h)) << k.body;
  }
  // Under the line height quirks, where a box counts only through text of its own, a contents element's text counts the
  // box's bounds as the box's own text does, the root inline box's included; and on a line shorter than the difference
  // between the two fonts it takes no more than the box's line height.
  const struct {
    const char * body;
    GLAY_DocumentMode mode;
    int h;
  } quirks[] = {
      {"<div id=a style='font:20px/80px Ahem'>X<span class=c style='font-size:40px'>Y</span></div>", GLAY_DOCUMENT_QUIRKS, 80},
      {"<div id=a style='font:20px/80px Ahem'>X<span class=c style='font-size:40px'>Y</span></div>", GLAY_DOCUMENT_LIMITED_QUIRKS, 80},
      {"<div id=a style='font:20px/80px Ahem;padding-left:1px'>X<span class=c style='font-size:40px'>Y</span></div>",
          GLAY_DOCUMENT_QUIRKS, 80},
      {"<div id=a style='font:20px/80px Ahem'><span class=c style='font-size:40px'>Y</span></div>", GLAY_DOCUMENT_QUIRKS, 80},
      {"<div id=a style='font:20px/30px Ahem'><span style='line-height:50px'><span class=c style='font-size:40px'>Y</span></span></div>",
          GLAY_DOCUMENT_QUIRKS, 50},
      {"<div id=a style='font:20px/10px Ahem'>X<span class=c style='font-size:40px'>Y</span></div>", GLAY_DOCUMENT_NO_QUIRKS, 10},
  };
  for (const auto & k : quirks) {
    Page p(k.body, std::string(kBase) + ".c{display:contents}");
    Context cx(p, false, k.mode);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body;
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.h)) << k.body;
  }
}

// CSS Inline 3, 4: `vertical-align` is an alignment and a shift, and both apply, the shift after the alignment. A 10px
// Ahem box with no leading: text-top puts its top at the parent's content area's top, and 5px more raises it above
// the strut, so the line grows by 5px and the parent's text moves down; text-bottom puts its bottom at the parent's
// content area's bottom, and -10% of its own 10px line height lowers it 1px below.
TEST(Lines, AnAlignmentAndAShiftBothApply) {
  Page p("<div id=a><span id=p>X</span><span id=s>X</span></div><div id=b><span id=q>X</span><span id=t>X</span></div>"
         "<div id=c><span id=r>X</span><span id=u>X</span></div>",
      std::string(kBase) + "#s,#t,#u{font-size:10px} #s{vertical-align:text-top 5px} #t{vertical-align:text-bottom -10%}"
                           " #u{vertical-align:text-top}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  int32_t a = l.at(p.el("#a")).y, b = l.at(p.el("#b")).y, c = l.at(p.el("#c")).y;
  EXPECT_EQ(l.at(p.el("#a")).h, px(25));
  EXPECT_EQ(l.at(p.el("#s")).y, a);
  EXPECT_EQ(l.at(p.el("#p")).y, a + px(5));
  EXPECT_EQ(l.at(p.el("#b")).h, px(21));
  EXPECT_EQ(l.at(p.el("#t")).y, b + px(11));
  EXPECT_EQ(l.at(p.el("#q")).y, b);
  // The alignment alone: no growth.
  EXPECT_EQ(l.at(p.el("#c")).h, px(20));
  EXPECT_EQ(l.at(p.el("#u")).y, c);
}

// CSS 2 §9.4.2: a line holding only collapsed white space and inline boxes with no margin, border or padding is
// zero tall and not there for margin collapsing; an inline box on it is an empty rectangle at its top. Padding on an
// empty inline box makes the line count.
TEST(Lines, PhantomLinesAreZeroHeight) {
  Page p("<div id=q></div><div id=a> <span id=s></span> </div><div id=b></div><div id=c><span id=e></span></div>",
      std::string(kBase) + "#q{height:1px;margin-bottom:10px} #a{margin:20px 0} #s{line-height:60px} #b{height:1px}"
                           " #e{padding-left:1px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // #s has no edges, so its line is phantom although layout-inline gives the line #s's 60px: the line is zero tall.
  EXPECT_EQ(l.at(p.el("#a")), R(0, 21, 1280, 0));
  ASSERT_EQ(l.lines[p.el("#a")].size(), 1u);
  EXPECT_EQ(l.lines[p.el("#a")][0].h, 0);
  EXPECT_EQ(l.at(p.el("#s")), R(0, 21, 0, 0));
  EXPECT_EQ(l.at(p.el("#b")).y, px(21));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 22, 1280, 20));
  EXPECT_EQ(l.at(p.el("#e")), R(0, 22, 1, 20));
}

// ---- box generation (CSS 2 §9.2.1.1, §9.2.2.1) ----

// A block container with both block-level and inline-level content wraps each inline run in an anonymous block box,
// which has its own lines; one with inline content only holds its lines itself.
TEST(Boxes, MixedContentGetsAnonymousBlocks) {
  Page p("<div id=a>XX<div id=b>X</div>XXX</div><div id=c>X<span>Y</span></div>",
      std::string(kBase) + "#a{width:200px} #b{margin-top:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const GLAY_Box * a = boxes_of(icb_box(l), p.el("#a"))[0];
  std::vector<bool> anonymous;
  for (const GLAY_Box * k = glay_box_first_child(a); k; k = glay_box_next_sibling(k)) {
    anonymous.push_back(glay_box_anonymous(k));
  }
  EXPECT_EQ(anonymous, (std::vector<bool>{true, false, true}));
  EXPECT_EQ(l.at(p.el("#a")).h, px(20 + 10 + 20 + 20));
  EXPECT_EQ(l.at(p.el("#b")).y, px(30));
  const GLAY_Box * c = boxes_of(icb_box(l), p.el("#c"))[0];
  for (const GLAY_Box * k = glay_box_first_child(c); k; k = glay_box_next_sibling(k)) {
    EXPECT_FALSE(glay_box_anonymous(k));
  }
  EXPECT_EQ(l.lines[p.el("#c")].size(), 1u);
}

// A block inside an inline box splits it (§9.2.1.1): two boxes for the one element, before and after the block, each
// in its own anonymous block; the start edge is drawn on the first part and the end edge on the last.
TEST(Boxes, ABlockInAnInlineBoxSplitsIt) {
  Page p("<div id=a><span id=s>XX<div id=b>X</div>XXX</span></div>", std::string(kBase) + "#a{width:200px} #s{padding:0 5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  auto parts = boxes_of(icb_box(l), p.el("#s"));
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_TRUE(glay_box_anonymous(glay_box_parent(parts[0])));
  EXPECT_TRUE(glay_box_anonymous(glay_box_parent(parts[1])));
  ASSERT_EQ(l.rects[p.el("#s")].size(), 2u);
  EXPECT_EQ(l.rects[p.el("#s")][0], R(0, 0, 5 + 40, 20));
  EXPECT_EQ(l.rects[p.el("#s")][1], R(0, 40, 60 + 5, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 200, 20));
}

// White space that collapses between block boxes generates nothing, and neither does it at the start of a block
// container before any inline content.
TEST(Boxes, WhiteSpaceBetweenBlocksMakesNoBox) {
  Page p("<div id=a>\n  <div id=b></div>\n  <div id=c></div>\n</div><div id=d>  <span id=s>X</span></div>",
      std::string(kBase) + "#b,#c{height:7px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  const GLAY_Box * a = boxes_of(icb_box(l), p.el("#a"))[0];
  size_t kids = 0;
  for (const GLAY_Box * k = glay_box_first_child(a); k; k = glay_box_next_sibling(k)) {
    EXPECT_FALSE(glay_box_anonymous(k));
    kids++;
  }
  EXPECT_EQ(kids, 2u);
  EXPECT_EQ(l.at(p.el("#a")).h, px(14));
  EXPECT_EQ(l.at(p.el("#s")).x, 0);
}

// An inline ::before and ::after are inline boxes; a contents one's text joins the line.
TEST(Boxes, InlinePseudoElementsAreSpans) {
  Page p("<div id=a>X</div><div id=b>X</div>",
      std::string(kBase) + "#a::before{content:'AB';padding-left:3px} #a::after{content:'C'}"
                           " #b::before{content:'DE';display:contents}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.lines[p.el("#a")].size(), 1u);
  const GLAYINLINE_Line * line = glay__inline_fragment_line(l.line_fragments[p.el("#a")][0], nullptr, nullptr);
  ASSERT_NE(line, nullptr);
  EXPECT_DOUBLE_EQ(line->extent, 3 + 4 * 20.0);
  const GLAYINLINE_Line * second = glay__inline_fragment_line(l.line_fragments[p.el("#b")][0], nullptr, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_DOUBLE_EQ(second->extent, 3 * 20.0);
}

// ---- inline box edges (CSS 2 §10.3.1, CSS Break 3 5.4) ----

TEST(Edges, InlineAxisEdgesTakeRoomAndBlockAxisOnesDoNot) {
  Page p("<div id=a><span id=s>XX</span><span id=t>X</span></div><div id=b>X<span id=u>X</span></div>",
      std::string(kBase) + "#s{margin-left:2px;border-left:3px solid;padding:0 5px;margin-right:7px}"
                           " #u{padding:4px 0;border-top:3px solid}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(2, 0, 3 + 5 + 40 + 5, 20));
  EXPECT_EQ(l.at(p.el("#t")).x, px(2 + 53 + 7));
  // Vertical padding and border extend the box's rectangle and leave the line alone.
  EXPECT_EQ(l.at(p.el("#b")).h, px(20));
  EXPECT_EQ(l.at(p.el("#u")), R(20, 20 - 4 - 3, 20, 20 + 8 + 3));
}

// slice: the start edge on the first fragment and the end edge on the last; clone: both on every fragment.
TEST(Edges, BoxDecorationBreak) {
  Page p("<div id=a><span id=s>XX XX XX</span></div><div id=b><span id=t>XX XX XX</span></div>",
      std::string(kBase) + "div{width:120px} span{padding:0 10px} #t{box-decoration-break:clone}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  ASSERT_EQ(l.rects[p.el("#s")].size(), 2u);
  EXPECT_EQ(l.rects[p.el("#s")][0], R(0, 0, 10 + 100, 20));
  EXPECT_EQ(l.rects[p.el("#s")][1], R(0, 20, 40 + 10, 20));
  ASSERT_EQ(l.rects[p.el("#t")].size(), 2u);
  EXPECT_EQ(l.rects[p.el("#t")][0], R(0, 40, 120, 20));
  EXPECT_EQ(l.rects[p.el("#t")][1], R(0, 60, 60, 20));
}

// An edge layout gives layout-inline is a whole 1/64 px, and layout-inline holds every length on its paragraph's own
// grid (1/100 px for Ahem at 20px), so it gives the edge back rounded to that grid. The two must be compared within the
// grid's resolution: 5% of 1196px is 59.8px, 59.796875 as a length, and layout-inline gives back 59.8. The span is
// laid out (not GLAY_ERR_INTERNAL), and its geometry is the edge's within 1/64 px.
TEST(Edges, AnEdgeOffLayoutInlinesGridIsTakenOnIt) {
  Page p("<div id=a><span id=s>X</span><span id=b></span></div>",
      std::string(kBase) + "body{margin:0} #s{padding-left:5%} #b{display:inline-block;width:10px;height:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx, viewport(1196, 800)));
  ASSERT_NE(l.result, nullptr);
  int32_t pad = 3827; // 59.796875 px: 5% of 1196px truncated to 1/64 (design.md §2, rule 1)
  Rect s = l.at(p.el("#s")), b = l.at(p.el("#b"));
  EXPECT_EQ(s.x, 0);
  EXPECT_LE(std::abs(s.w - (pad + px(20))), 1) << s;
  EXPECT_LE(std::abs(b.x - (pad + px(20))), 1) << b;
  EXPECT_EQ(b.w, px(10));
}

// The same over percentages 1% to 20% at a few viewport widths, on both sides of the span and with a border beside the
// padding, so that edges summed from several lengths are compared too. Every layout succeeds, and every edge is within
// 1/64 px of its length.
TEST(Edges, PercentageEdgesAtSeveralWidthsAreLaidOut) {
  const int widths[] = {1196, 1000, 1234, 1366, 777, 1913};
  size_t laid = 0;
  for (int w : widths) {
    for (int pct = 1; pct <= 20; pct++) {
      std::string sheet = std::string(kBase) + "body{margin:0} #s{padding:0 " + std::to_string(pct) + "% 0 " + std::to_string(pct) +
          "%} #t{border-left:1px solid;padding-left:" + std::to_string(pct) +
          "%} #b{display:inline-block;width:10px;height:10px}";
      Page p("<div id=a><span id=t><span id=s>X</span></span><span id=b></span></div>", sheet);
      Context cx(p);
      GLAY_Error e{};
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx, viewport(w, 800), GLAY_OK, &e));
      ASSERT_NE(l.result, nullptr) << pct << "% at " << w << "px: " << (e.message ? e.message : "");
      // The length: pct% of w in 1/64 px, truncated (rule 1), in integers so that no double rounds it.
      int32_t pad = int32_t(int64_t(pct) * w * 64 / 100);
      Rect t = l.at(p.el("#t")), s = l.at(p.el("#s")), b = l.at(p.el("#b"));
      EXPECT_EQ(t.x, 0) << pct << "% at " << w;
      EXPECT_LE(std::abs(s.x - (px(1) + pad)), 1) << pct << "% at " << w << ": " << s;
      EXPECT_LE(std::abs(s.w - (pad + px(20) + pad)), 1) << pct << "% at " << w << ": " << s;
      EXPECT_LE(std::abs(t.w - (px(1) + pad + pad + px(20) + pad)), 1) << pct << "% at " << w << ": " << t;
      EXPECT_LE(std::abs(b.x - (px(1) + 3 * pad + px(20))), 1) << pct << "% at " << w << ": " << b;
      laid++;
    }
  }
  EXPECT_EQ(laid, 120u);
}

// ---- the paragraph's properties (CSS Text 3) ----

TEST(Paragraph, AlignIndentDirectionAndWhiteSpace) {
  Page p("<div id=a><span id=s>XX</span></div><div id=b><span id=t>XX</span></div><div id=c><span id=u>XX</span></div>"
         "<div id=d><span id=v>X</span></div><div id=e><span id=w>X</span>  <span id=x>X</span>\nX</div>"
         "<div id=f>   <span id=y>X</span>    <span id=z>X</span>   </div>",
      std::string(kBase) + "#a,#b,#c{width:100px} #a{text-align:center} #b{text-align:right} #c{direction:rtl}"
                           " #d{width:200px;text-indent:10%} #e{white-space:pre}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).x, px(30));
  EXPECT_EQ(l.at(p.el("#t")).x, px(60));
  EXPECT_EQ(l.at(p.el("#u")).x, px(60));
  EXPECT_EQ(l.at(p.el("#v")).x, px(20));
  EXPECT_EQ(l.at(p.el("#x")).x, px(60));
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#y")).x, 0);
  EXPECT_EQ(l.at(p.el("#z")).x, px(40));
}

// CSS Text 3, 8.1: "only lines that are the first formatted line of an element are affected", so an anonymous block box's
// first line is only where that box comes first. An anonymous flex item is not in a block container, and is indented.
TEST(Paragraph, AnAnonymousBlockAfterABlockIsNotIndented) {
  auto starts = [](const std::string & indent) {
    Page p("<div id=a><span id=s>X</span> XXXX <span id=t>X</span><div>X</div><span id=u>X</span> XXXX <span id=v>X</span></div>",
        std::string(kBase) + "#a{width:120px;text-indent:" + indent + "}");
    Context cx(p);
    Laid l;
    lay(l, cx);
    std::vector<int32_t> x;
    for (const char * id : {"#s", "#t", "#u", "#v"}) {
      x.push_back(l.at(p.el(id)).x);
    }
    return x;
  };
  using X = std::vector<int32_t>;
  // Each part is two lines: X XXXX (120px, or X alone under an indent, then XXXX X), so t and v follow their XXXX.
  EXPECT_EQ(starts("20px"), (X{px(20), px(100), 0, 0}));
  EXPECT_EQ(starts("20px each-line"), (X{px(20), px(100), px(20), px(100)}));
  EXPECT_EQ(starts("20px hanging"), (X{0, px(20), px(20), px(20)}));
  Page p("<div id=a><div></div>XX XX</div><div id=b><div></div>XX XX</div>",
      std::string(kBase) + "#a,#b{width:100px;text-indent:20px} #a{display:flex;flex-direction:column}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40)) << "XX XX does not fit beside the indent";
  EXPECT_EQ(l.at(p.el("#b")).h, px(20));
}

// CSS Text 4, `white-space-collapse` and `text-wrap-mode`: each of the six collapse values goes with either wrap mode.
// discard drops every space, tab and segment break, and with them the break opportunities they made; preserve-spaces
// keeps every space and makes a segment break one, and its spaces at a line's end hang as preserve's do; nowrap keeps
// a paragraph on one line but for its forced breaks.
TEST(Paragraph, EveryWhiteSpaceCollapseWithEitherWrapMode) {
  Page p("<div id=a><span id=s>X</span>  <span id=t>X</span>\n<span id=u>X</span></div>"
         "<div id=b>XX XX</div>"
         "<div id=c><span>X</span>  <span id=v>X</span>\n<span id=w>X</span></div>"
         "<div id=d>XX   <span id=x>XX</span></div>"
         "<div id=e>XX XX\nXX</div><div id=f>XX XX\nXX</div>"
         "<div id=g>XX XX XX</div><div id=h>XX XX XX</div>",
      std::string(kBase) + "#a,#b{white-space-collapse:discard} #b{width:60px}"
                           " #c,#d{white-space-collapse:preserve-spaces} #d{width:60px}"
                           " #e,#f{white-space-collapse:preserve-breaks;width:60px} #f{text-wrap-mode:nowrap}"
                           " #g,#h{white-space:break-spaces;width:60px} #h{text-wrap-mode:nowrap}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  // discard: the three X are adjacent, on one line.
  EXPECT_EQ(l.at(p.el("#t")).x, px(20));
  EXPECT_EQ(l.at(p.el("#u")).x, px(40));
  EXPECT_EQ(l.lines[p.el("#a")].size(), 1u);
  // ...and XXXX has no break opportunity left, so it overflows its 60px on one line.
  EXPECT_EQ(l.lines[p.el("#b")].size(), 1u);
  // preserve-spaces: both spaces are kept and the segment break is a space.
  EXPECT_EQ(l.at(p.el("#v")).x, px(20 + 40));
  EXPECT_EQ(l.at(p.el("#w")).x, px(20 + 40 + 20 + 20));
  EXPECT_EQ(l.lines[p.el("#c")].size(), 1u);
  // preserve-spaces at a line's end: the three spaces after XX hang, and the next XX starts the second line.
  ASSERT_EQ(l.lines[p.el("#d")].size(), 2u);
  EXPECT_EQ(l.at(p.el("#x")).x, 0);
  EXPECT_EQ(l.at(p.el("#x")).y, l.at(p.el("#d")).y + px(20));
  // preserve-breaks: wrapping makes three lines in 60px, nowrap two (the segment break still forces one).
  EXPECT_EQ(l.lines[p.el("#e")].size(), 3u);
  EXPECT_EQ(l.lines[p.el("#f")].size(), 2u);
  // break-spaces: wrapping breaks after each space; nowrap keeps one line.
  EXPECT_EQ(l.lines[p.el("#g")].size(), 3u);
  EXPECT_EQ(l.lines[p.el("#h")].size(), 1u);
}

// CSS Text 4: a `letter-spacing` or `word-spacing` percentage is of the used font size, alone or in a calculation, and
// an inherited one is of each box's own size. Each line's extent equals the one the same spacing as a length gives.
TEST(Paragraph, SpacingPercentagesAreOfTheFontSize) {
  Page p("<div id=a>XX X</div><div id=b>XX X</div><div id=c>XX X</div><div id=d>XX X</div>"
         "<div id=e><div id=f>XX X</div></div><div id=g>XX X</div>",
      std::string(kBase) + " #a{letter-spacing:10%;word-spacing:calc(2px + 10%)} #b{letter-spacing:2px;word-spacing:4px}"
                           " #c{} #d{letter-spacing:calc(1px + 5%)} #e{letter-spacing:10%} #f{font-size:40px}"
                           " #g{font-size:40px;letter-spacing:4px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  auto extent = [&](const char * sel) {
    const auto & lf = l.line_fragments[p.el(sel)];
    EXPECT_EQ(lf.size(), 1u) << sel;
    const GLAYINLINE_Line * line = lf.empty() ? nullptr : glay__inline_fragment_line(lf[0], nullptr, nullptr);
    EXPECT_NE(line, nullptr) << sel;
    return line ? line->extent : -1.0;
  };
  // 10% of 20px is 2px a letter, and 2px + 10% is 4px a word separator.
  EXPECT_DOUBLE_EQ(extent("#a"), extent("#b"));
  EXPECT_GT(extent("#a"), extent("#c"));
  EXPECT_DOUBLE_EQ(extent("#d"), extent("#b") - 4); // 1px + 5% is 2px a letter, and no word spacing
  // 10% inherited by a 40px box is 4px.
  EXPECT_DOUBLE_EQ(extent("#f"), extent("#g"));
}

// CSS Text 4, `text-align-all`: `match-parent` takes the parent's value, `start` and `end` read against the parent's
// direction, so an ltr child of an rtl `start` aligns right; `start` inherited aligns left.
TEST(Paragraph, MatchParentUsesTheParentsDirection) {
  Page p("<div id=a><div id=b><span id=s>X</span></div><div id=c><span id=t>X</span></div></div>",
      std::string(kBase) + " #a{direction:rtl;text-align:start;width:100px} #b,#c{direction:ltr} #b{text-align:match-parent}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")).x, px(80));
  EXPECT_EQ(l.at(p.el("#t")).x, 0);
}

// ---- font-size: 0 ----

// CSS 2 §10.8 with CSS Inline 3 §5.3: text at font-size 0 has a content area of no height and takes no room, so with
// line-height: normal (Ahem's line gap is 0) or a multiple its line is 0 tall, and with a length the whole length is
// leading, half above and half below; a span at 0 among 20px text takes no room and sits on the baseline. A percentage
// spacing is 0 too, and a length of spacing still adds.
TEST(FontSizeZero, TextAtSizeZero) {
  Page p("<div id=a>XX XX</div><div id=b>XX</div><div id=c>XX<span id=s>YY</span>XX</div><div id=d>XX</div>"
         "<div id=e>XX</div><div id=f>XX</div><div id=g><span id=t>X</span></div><div id=h><span id=u>X</span></div>",
      std::string(kBase) + " #a{font-size:0;line-height:normal} #b{font-size:0;line-height:30px} #s{font-size:0}"
                           " #d{font-size:0} #e{font-size:0;letter-spacing:10%;word-spacing:50%} #f{font-size:0;letter-spacing:3px}"
                           " #g,#h{font-size:0;line-height:normal} #t,#u{font-size:20px} #t{vertical-align:sub}"
                           " #u{vertical-align:super}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  auto extent = [&](const char * sel) {
    const auto & lf = l.line_fragments[p.el(sel)];
    EXPECT_EQ(lf.size(), 1u) << sel;
    const GLAYINLINE_Line * line = lf.empty() ? nullptr : glay__inline_fragment_line(lf[0], nullptr, nullptr);
    EXPECT_NE(line, nullptr) << sel;
    return line ? line->extent : -1.0;
  };
  // normal: the line is the content area, 0 tall; so is the block.
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 0));
  // A 30px line-height is all leading: the line is 30px.
  EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 1280, 30));
  // The span at 0 takes no room and its content area is the point at the baseline, 16px down the 20px line.
  EXPECT_EQ(l.at(p.el("#c")), R(0, 30, 1280, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(40, 30 + 16, 0, 0));
  EXPECT_DOUBLE_EQ(extent("#c"), 80);
  // The body's line-height: 1 inherited is 0 at size 0.
  EXPECT_EQ(l.at(p.el("#d")).h, 0);
  // 10% and 50% of 0 add nothing; 3px of letter-spacing still adds after each of the two letters.
  EXPECT_DOUBLE_EQ(extent("#e"), 0);
  EXPECT_DOUBLE_EQ(extent("#f"), 6);
  // sub and super under a parent at 0 shift by the 1px that is not of its size: each box is still over all of the 0-tall
  // strut, so its line is as tall as it.
  EXPECT_EQ(l.at(p.el("#g")).h, px(20));
  EXPECT_EQ(l.at(p.el("#t")), R(0, l.at(p.el("#g")).y / 64.0, 20, 20));
  EXPECT_EQ(l.at(p.el("#h")).h, px(20));
  EXPECT_EQ(l.at(p.el("#u")), R(0, l.at(p.el("#h")).y / 64.0, 20, 20));
}

// ---- lengths past the unit's range (design.md §2) ----

namespace {

// The largest length, 2^25 - 1/64 px, as CSS text.
const char * const kMaxLength = "33554431.984375px";

std::string with(const char * pattern, const char * value) {
  std::string s(pattern);
  for (size_t at; (at = s.find('@')) != std::string::npos;) {
    s.replace(at, 1, value);
  }
  return s;
}

// Every fragment under `n` (n's own, and the lines and inline boxes in it) flagged clamped.
void expect_flagged(const Laid & l, const std::vector<const void *> & nodes, const std::string & what) {
  for (const void * n : nodes) {
    auto it = l.clamped.find(n);
    ASSERT_NE(it, l.clamped.end()) << what;
    ASSERT_FALSE(it->second.empty()) << what;
    for (size_t i = 0; i < it->second.size(); i++) {
      EXPECT_TRUE(it->second[i]) << what << " fragment " << i;
    }
  }
}

// Each inline property layout reads a length of directly, with a length past the range in it ('@').
struct PastRange {
  const char * name;
  const char * body;
  const char * sheet;
} const kPastRange[] = {
    {"line-height", "<div id=a><span id=s>X</span></div><div id=b></div>", "#a{line-height:@}"},
    {"vertical-align", "<div id=a>X<span id=s>X</span></div><div id=b></div>", "#s{vertical-align:@}"},
    {"vertical-align, negative", "<div id=a>X<span id=s>X</span></div><div id=b></div>", "#s{vertical-align:calc(-1 * @)}"},
    {"letter-spacing", "<div id=a><span id=s>X</span></div><div id=b></div>", "#a{letter-spacing:@}"},
    {"word-spacing", "<div id=a><span id=s>X X</span></div><div id=b></div>", "#a{word-spacing:@}"},
    {"text-indent", "<div id=a><span id=s>X</span></div><div id=b></div>", "#a{text-indent:@}"},
    {"font-size", "<div id=a><span id=s>X</span></div><div id=b></div>", "#a{font-size:@;line-height:normal}"},
};

const char * const kPastRangeValues[] = {"calc(infinity * 1px)", "1e30px"};

} // namespace

// An infinite length (`calc(infinity * 1px)`) and a finite one past the range (1e30px) in each inline property layout
// reads directly saturate to 2^25 - 1/64 px: the layout is the one the saturated length gives, every line's lengths
// are finite, and the block container's fragment, its lines and its inline boxes are flagged clamped. The text is
// 125px, so that layout-inline's own range (2^30 steps of its paragraph grid, of 16 steps a px for a 125px Ahem em,
// about 67 million px) holds the saturated length; at 20px (100 steps a px) it does not (the next test), nor at 64px,
// where the grid is a whole 125 steps a px.
TEST(Saturation, LengthsPastTheRangeSaturateAndAreFlagged) {
  const std::string base = "body{font:125px/1 Ahem}";
  for (const PastRange & k : kPastRange) {
    Page want_page(k.body, base + with(k.sheet, kMaxLength));
    Context want_cx(want_page);
    Laid want;
    ASSERT_NO_FATAL_FAILURE(lay(want, want_cx));
    EXPECT_TRUE(want_cx.refused.features.empty()) << k.name;
    if (std::string(k.name) == "line-height") {
      EXPECT_EQ(want.at(want_page.el("#a")).h, INT32_MAX); // the saturated length, so the case reaches the range
    }
    for (const char * value : kPastRangeValues) {
      std::string what = std::string(k.name) + ": " + value;
      Page p(k.body, base + with(k.sheet, value));
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx));
      EXPECT_TRUE(cx.refused.features.empty()) << what;
      for (const char * sel : {"#a", "#s", "#b"}) {
        EXPECT_EQ(l.at(p.el(sel)), want.at(want_page.el(sel))) << what << " " << sel;
      }
      const auto & lf = l.line_fragments[p.el("#a")];
      const auto & wf = want.line_fragments[want_page.el("#a")];
      EXPECT_EQ(lf.size(), wf.size()) << what;
      EXPECT_FALSE(lf.empty()) << what;
      for (size_t i = 0; i < lf.size() && i < wf.size(); i++) {
        const GLAYINLINE_Line * line = glay__inline_fragment_line(lf[i], nullptr, nullptr);
        const GLAYINLINE_Line * wline = glay__inline_fragment_line(wf[i], nullptr, nullptr);
        if (!line || !wline) {
          ADD_FAILURE() << what << ": a line fragment without its line";
          continue;
        }
        EXPECT_TRUE(std::isfinite(line->extent) && std::isfinite(line->box.height) && std::isfinite(line->baseline)) << what;
        EXPECT_EQ(line->extent, wline->extent) << what;
        EXPECT_EQ(line->box.height, wline->box.height) << what;
        EXPECT_EQ(line->baseline, wline->baseline) << what;
      }
      EXPECT_EQ(l.lines[p.el("#a")], want.lines[want_page.el("#a")]) << what;
      expect_flagged(l, {p.el("#a"), p.el("#s")}, what);
    }
  }
}

// A line-height number whose used line height (the number times the font size) is past the range, an infinity
// (`calc(infinity)`) or a huge finite one, is the saturated length, flagged.
TEST(Saturation, ALineHeightNumberPastTheRangeIsTheSaturatedLength) {
  const std::string base = "body{font:125px/1 Ahem}";
  const char * const body = "<div id=a><span id=s>X</span></div><div id=b></div>";
  Page want_page(body, base + "#a{line-height:" + kMaxLength + "}");
  Context want_cx(want_page);
  Laid want;
  ASSERT_NO_FATAL_FAILURE(lay(want, want_cx));
  EXPECT_EQ(want.at(want_page.el("#a")).h, INT32_MAX);
  for (const char * value : {"calc(infinity)", "1e30"}) {
    Page p(body, base + "#a{line-height:" + value + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << value;
    for (const char * sel : {"#a", "#s", "#b"}) {
      EXPECT_EQ(l.at(p.el(sel)), want.at(want_page.el(sel))) << value << " " << sel;
    }
    EXPECT_EQ(l.lines[p.el("#a")], want.lines[want_page.el("#a")]) << value;
    expect_flagged(l, {p.el("#a"), p.el("#s")}, value);
  }
}

// Where layout-inline's range does not hold the saturated length (2^30 steps of a 20px Ahem paragraph's grid, of 100
// steps a px, is about 10.7 million px), an infinite or huge length has the outcome the saturated one has: never an
// infinity or a NaN handed on, which layout-inline refuses as an invalid argument.
TEST(Saturation, PastLayoutInlinesRangeTheOutcomeIsTheSaturatedLengths) {
  for (const PastRange & k : kPastRange) {
    auto outcome = [&](const char * value, GLAY_Error * e) {
      Page p(k.body, std::string(kBase) + with(k.sheet, value));
      Context cx(p);
      GLAY_LayoutResult * res = nullptr;
      GLAY_Environment env = viewport();
      GLAY_Result r = glay_context_layout(cx.c, &env, &res, e);
      glay_layout_result_unref(res);
      return r;
    };
    GLAY_Error we{};
    GLAY_Result want = outcome(kMaxLength, &we);
    for (const char * value : kPastRangeValues) {
      GLAY_Error e{};
      EXPECT_EQ(outcome(value, &e), want) << k.name << ": " << value << " " << (e.message ? e.message : "");
      EXPECT_STREQ(e.field, we.field) << k.name << ": " << value;
      EXPECT_STREQ(e.message, we.message) << k.name << ": " << value;
    }
  }
}

// A `text-indent` longer than a line's grid holds hides the line's text, or puts it far off, and nothing else is changed by
// it: a block of any width around its text, the ellipsis of a line that overflows, and the lines after the first.
TEST(Saturation, ATextIndentPastLayoutInlinesRangeIsLaidOut) {
  for (const char * length : {"-20000000px", "20000000px", "-1e13px", "1e13px", "calc(-infinity * 1px)", "1e13px hanging", "-1e13px each-line"}) {
    for (const char * more : {"width:100px", "width:max-content", "width:min-content", "float:left", "width:100px;direction:rtl",
             "width:100px;text-align:justify", "width:100px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap",
             "width:100px;writing-mode:vertical-rl", "width:100px;height:100px;writing-mode:sideways-lr"}) {
      const std::string what = std::string("text-indent:") + length + ";" + more;
      Page p("<div id=a>XX XX XX<br><span id=s>XX</span></div><div id=b></div>",
          "body{font:20px/1 Ahem} #a{text-indent:" + std::string(length) + ";" + more + "}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << what;
      EXPECT_TRUE(cx.refused.features.empty()) << what << ": " << cx.refused.features[0];
      expect_flagged(l, {p.el("#a")}, what);
      if (std::string(length) == "-1e13px" && std::string(more) == "width:100px") {
        EXPECT_EQ(l.at(p.el("#a")).h, px(40)) << "all three words are in the first line's room";
        EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 40, 20));
      }
    }
  }
}

// An atomic inline is longer than a line's grid holds only by a clamped length, so it is laid out, and flagged: along the line and
// across it, in a row and in a column, by itself and with others.
TEST(Saturation, AnAtomicInlinePastLayoutInlinesRangeIsLaidOut) {
  for (const char * flow : {"horizontal-tb", "vertical-rl", "vertical-lr", "sideways-lr"}) {
    for (const char * length : {"20000000px", "99999999px", "1e30px", "calc(infinity * 1px)"}) { // the first is a length of layout's
      for (const char * side : {"width", "height", "margin-top", "margin-right", "margin-bottom", "margin-left"}) {
        for (const char * body : {"<div id=a><b id=b></b></div>", "<div id=a>X<b id=b></b><b></b>X</div>"}) {
          const std::string what = std::string(flow) + " " + side + ":" + length + " " + body;
          Page p(body, "body{font:20px/1 Ahem} div{writing-mode:" + std::string(flow) + "} b{display:inline-block;width:10px;height:10px;" + side + ":" + length + "}");
          Context cx(p);
          Laid l;
          ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << what;
          EXPECT_TRUE(cx.refused.features.empty()) << what;
          expect_flagged(l, {p.el("#a")}, what);
          EXPECT_GE(l.at(p.el("#b")).w, 10 * 64) << what;
          EXPECT_GE(l.at(p.el("#b")).h, 10 * 64) << what;
          if (std::string(flow) == "horizontal-tb" && std::string(side) == "height") {
            EXPECT_EQ(l.at(p.el("#b")).y, 0) << what << ": at the top of its line";
          }
        }
      }
    }
  }
}

// Every length a paragraph reads, at the end of layout's range and past it, of either sign, on the block, on an inline box, on an atomic
// inline and in ruby, in each way a paragraph is measured and laid out: it is laid out, and no valid length ends in an error.
TEST(Saturation, NoLengthOnAParagraphEndsInAnError) {
  static const char * const kBlock[] = {"line-height", "letter-spacing", "word-spacing", "text-indent", "tab-size", "font-size", "line-padding",
      "hyphenate-limit-zone", "text-underline-offset", "text-decoration-thickness", "text-decoration-inset",
      "inline-size", "block-size", "padding-inline-start", "padding-block-end", "margin-inline-start"};
  static const char * const kBox[] = {"line-height", "letter-spacing", "word-spacing", "font-size", "vertical-align", "baseline-shift", "margin-left",
      "margin-right", "margin-top", "margin-bottom", "padding-left", "padding-right", "padding-top", "padding-bottom", "border-left-width",
      "border-right-width", "border-top-width", "border-bottom-width", "width", "height", "text-underline-offset"};
  static const char * const kLengths[] = {"8388600px", "-8388600px", "33554431px", "-33554431px", "1e13px", "-1e13px", "calc(infinity * 1px)",
      "calc(-infinity * 1px)"};
  static const char * const kForms[] = {"width:100px", "width:100px;white-space:pre", "width:max-content", "width:min-content", "float:left;direction:rtl",
      "width:100px;text-align:justify;text-wrap:balance", "width:100px;height:100px;writing-mode:vertical-rl",
      "width:100px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap"};
  const char * const body = "<div id=a>XX X\tXX <span class=t id=s>XX\tXX XX</span> <b class=t>X</b> <ruby>XX<rt class=t>XX X</rt></ruby>\nXX<br>XX</div>"
                            "<div id=z>X</div>";
  size_t laid = 0;
  auto run = [&](const char * of, const char * name, const char * length, const char * form) {
    const std::string what = std::string(of) + "{" + name + ":" + length + "} " + form;
    Page p(body, "body{font:20px/1 Ahem} b{display:inline-block} .t{border:0 solid} #a{" + std::string(form) + "} " + of + "{" + name + ":" + length + "}");
    Context cx(p);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport();
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << what << ": " << (e.message ? e.message : "");
    EXPECT_TRUE(cx.refused.features.empty()) << what << ": " << (cx.refused.features.empty() ? "" : cx.refused.features[0]);
    glay_layout_result_unref(res);
    laid++;
  };
  /* Each length of a property in another form, so that the eight of them go through the eight forms. */
  size_t turn = 0;
  static_assert(std::size(kLengths) == std::size(kForms));
  for (size_t l = 0; l < std::size(kLengths); l++) {
    turn = l;
    for (const char * name : kBlock) {
      run("#a", name, kLengths[l], kForms[turn++ % std::size(kForms)]);
    }
    for (const char * name : kBox) {
      for (const char * of : {"span", "b", "rt"}) {
        run(of, name, kLengths[l], kForms[turn++ % std::size(kForms)]);
      }
    }
  }
  EXPECT_EQ(laid, std::size(kLengths) * (std::size(kBlock) + 3 * std::size(kBox)));
}

// The spacings, the tab, the edges of inline boxes and the line's room that the paragraph's grid does not hold are laid out at what it does, and flagged.
TEST(Saturation, ALengthTheParagraphsGridShortensIsFlagged) {
  for (const char * sheet : {"#a{letter-spacing:33554431px}", "#a{word-spacing:8388600px}", "#a{word-spacing:33554431px}", "#a{tab-size:33554431px;white-space:pre}",
           "#s{margin-left:33554431px}", "#s{padding-right:33554431px}", "#s{border-left-width:33554431px}", "#a{width:20000000px}"}) {
    Page p("<div id=a>XX X\tX<span id=s>XX XX</span></div>", std::string("body{font:20px/1 Ahem} #s{border:0 solid} ") + sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx)) << sheet;
    expect_flagged(l, {p.el("#a")}, sheet);
  }
}

// ---- refusals ----

TEST(Refusals, InlineContentIsRefusedByName) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature; // the first refusal, "feature (step)"
  } cases[] = {
      {"<div>X</div>", "", nullptr},
      {"<div><span id=a>X</span></div>", "#a{vertical-align:top}", nullptr},
      {"<div><span id=a>X</span></div>", "#a{vertical-align:center}", nullptr},
      {"<div><span id=a>X</span></div>", "#a{display:inline-block}", nullptr},
      // An inline box of another writing mode is an inline-block, whose own text is vertical.
      {"<div><span id=a>X</span></div>", "#a{writing-mode:vertical-rl}", nullptr},
      {"<div><span id=a>X</span></div>", "#a{unicode-bidi:isolate}", nullptr},
      {"<div id=a>X</div>", "#a{unicode-bidi:plaintext}", nullptr},
      {"<div id=a>X</div>", "#a{writing-mode:vertical-rl;height:9px}", nullptr},
      // Vertical text at other metrics than its block container's (test_vertical.cpp); an isolate around two text runs is
      // taken (test_bidi.cpp).
      {"<div id=a>X<span id=b>Y</span></div>", "#a{writing-mode:vertical-rl;height:90px} #b{font-size:30px}", nullptr},
      {"<div><span id=a>X<b>Y</b></span></div>", "#a{unicode-bidi:isolate}", nullptr},
      // Each inline box has its own white space (CSS Text 3, 4.1.1 and 5.1); text with no box of its own in
      // layout-inline's paragraph has the one of the box it is in.
      {"<div><span id=a>X</span></div>", "#a{white-space:pre}", nullptr},
      {"<div><span id=a>X <span id=b>Y</span></span></div>", "#a{white-space:nowrap} #b{white-space:break-spaces}", nullptr},
      {"<div>X<span id=c>Y</span></div>", "#c{display:contents;white-space:pre}", nullptr},
      // Nested boxes are layout-inline's tree, each with its strut and shift, each placed where its piece on the line is
      // (GLAYINLINE_BoxPiece), whatever moved it: an alignment to an edge or middle inside a shifted box too.
      {"<div><span id=a>X<span id=b>Y</span></span></div>", "#b{font-size:30px}", nullptr},
      {"<div><span id=a>X<span id=b>Y</span></span></div>", "#a{vertical-align:5px} #b{vertical-align:sub}", nullptr},
      {"<div><span id=a>X<span id=b>Y</span></span></div>", "#a{font-size:30px} #b{vertical-align:text-top}", nullptr},
      {"<div><span id=a>X<span id=b>Y</span></span></div>", "#a{vertical-align:5px} #b{vertical-align:text-top}", nullptr},
      {"<div><span id=a>X<span><span id=b>Y</span></span></span></div>", "#a{vertical-align:-5px} #b{vertical-align:bottom}",
          nullptr},
      {"<div><span id=a>X<b>Y</b></span></div>", "", nullptr}, // bold Ahem: the same metrics
      {"<div><span id=a> <span>X</span></span></div>", "#a{padding-left:3px}", nullptr},
      {"<div id=a>X</div>", "#a{letter-spacing:10%;word-spacing:calc(1px + 5%)}", nullptr}, // of the font size
      {"<div id=a>X</div>", "#a{font-size:0}", nullptr},
      {"<div id=a>X<span>Y</span></div>", "#a span{font-size:0}", nullptr},
      // Every white-space-collapse value with either text-wrap-mode, and an alignment with a shift, are taken.
      {"<div id=a>X</div>", "#a{white-space-collapse:discard}", nullptr},
      {"<div id=a>X</div>", "#a{white-space-collapse:preserve-spaces;text-wrap-mode:nowrap}", nullptr},
      {"<div id=a>X</div>", "#a{white-space-collapse:preserve-breaks;text-wrap-mode:nowrap}", nullptr},
      {"<div id=a>X</div>", "#a{white-space:break-spaces;text-wrap-mode:nowrap}", nullptr},
      {"<div><span id=a>X</span></div>", "#a{vertical-align:text-top 5px}", nullptr},
      {"<div><span id=a>X</span></div>", "#a{vertical-align:middle sub}", nullptr},
      // Every baseline alignment-baseline and dominant-baseline name is taken (CSS Inline 3, 4.1 and 4.2.2), shifted or
      // not.
      {"<div><span id=a>X</span></div>", "#a{alignment-baseline:central;baseline-shift:5px}", nullptr},
      {"<div><span id=a>X</span></div>", "#a{alignment-baseline:hanging}", nullptr},
      {"<div id=a>X<span>Y</span></div>", "#a{dominant-baseline:mathematical}", nullptr},
      {"<div id=a>X</div>", "#a{text-align:'.'}", nullptr},
      {"<div id=a>X</div>", "#a{text-align:justify-all}", nullptr},
      {"<div id=a>X</div>", "#a{text-transform:uppercase}", nullptr}, // the text properties are passed (test_text.cpp)
      {"<div id=a>X</div>", "#a{text-transform:math-auto}", nullptr},
      {"<div id=a>X</div>", "#a::first-line{color:red}", nullptr},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    if (k.feature) {
      ASSERT_FALSE(cx.refused.features.empty()) << k.body << k.sheet;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.body << k.sheet;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.body << k.sheet << ": " << cx.refused.features[0];
    }
  }
}

// No fonts, or none the caller's table matches: the text and the inline boxes are refused, and laid out as absent.
TEST(Refusals, TextNeedsFonts) {
  Page p("<div id=a>X<span id=s>Y</span></div><div id=b></div>", "#b{height:1px}");
  {
    Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, nullptr);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    ASSERT_FALSE(cx.refused.features.empty());
    EXPECT_EQ(cx.refused.features[0], "inline content (no fonts given) (-)");
    EXPECT_EQ(l.at(p.el("#b")).y, 0);
  }
  {
    // Only the family Ahem matches; the page's is the user-agent sheet's serif.
    Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(false));
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    ASSERT_FALSE(cx.refused.features.empty());
    EXPECT_EQ(cx.refused.features[0], "font-family: no face matches (-)");
    EXPECT_EQ(l.at(p.el("#b")).y, 0);
  }
  {
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, nullptr);
    GLAY_Error e{};
    {
      Laid discarded;
      ASSERT_NO_FATAL_FAILURE(lay(discarded, cx, viewport(), GLAY_ERR_UNSUPPORTED, &e));
    }
    EXPECT_STREQ(e.field, "inline content (no fonts given)");
  }
}

// The Quirks Mode Standard's line height quirks (design.md §12, "The line height quirks"), which quirks mode and
// limited-quirks mode both have, as both pinned browsers do: a block container's line-height counts on a line only
// through its own text there (the blocks ignore line-height quirk, §3.4), and an inline box with no text and no
// inline-axis border or padding adds nothing to its line's height (the line height calculation quirk, §3.3). Only what
// stays on a line counts: collapsible white space removed at its start or end (CSS Text 3, 4.1.2) does not. The values
// the pinned browsers were measured on are theirs (the corpus's line-quirks-*); the rest follow the text and CSS 2
// §10.8.1 in 20px Ahem (16px ascent, 4px descent). No-quirks mode is the control.
struct QuirkCase {
  const char * body;
  double quirks_h, standard_h; // #a's height in px under the quirks, and in no-quirks mode
};

// The page laid out in `mode` (a quirks-mode page has no doctype): `#a`'s border box and `#s`'s (one line), and what was
// refused.
struct QuirkOut {
  Rect a{}, s{};
  Refused refused;
};

QuirkOut quirk_lay(const std::string & body, GLAY_DocumentMode mode, const std::string & sheet = "") {
  QuirkOut out;
  Page p(body, std::string(kBase) + "#a{line-height:50px}.ib{display:inline-block;width:20px;height:10px}" + sheet,
      mode == GLAY_DOCUMENT_QUIRKS);
  Context cx(p, false, mode);
  Laid l;
  lay(l, cx); // a failure is recorded, and leaves the maps empty for at() to read
  out.a = l.at(p.el("#a"));
  if (std::string(body).find("id=s") != std::string::npos) {
    out.s = l.at(p.el("#s"));
  }
  out.refused = cx.refused;
  return out;
}

const GLAY_DocumentMode kQuirkModes[] = {GLAY_DOCUMENT_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS};

void quirk_cases(const QuirkCase * cases, size_t n) {
  for (GLAY_DocumentMode mode : {GLAY_DOCUMENT_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS, GLAY_DOCUMENT_NO_QUIRKS}) {
    for (size_t i = 0; i < n; i++) {
      QuirkOut o = quirk_lay(cases[i].body, mode);
      EXPECT_TRUE(o.refused.features.empty()) << cases[i].body << " mode " << mode << ": " << o.refused.features[0];
      EXPECT_EQ(o.a.h, px(mode == GLAY_DOCUMENT_NO_QUIRKS ? cases[i].standard_h : cases[i].quirks_h))
          << cases[i].body << " mode " << mode;
    }
  }
}

// Quirks Mode Standard, 3.5: a percentage height's containing block is looked for through an inline-block of automatic height,
// a block container, as through a block; an inline-flex, which is none, ends the walk.
TEST(Quirks, APercentageHeightWalksUpThroughAnAtomicInline) {
  for (const std::string display : {"block", "inline-block", "inline-flex", "inline-grid"}) {
    for (GLAY_DocumentMode mode : {GLAY_DOCUMENT_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS, GLAY_DOCUMENT_NO_QUIRKS}) {
      const QuirkOut o = quirk_lay("<div id=a><div id=i><div id=s></div></div></div>", mode,
          "#a{height:100px} #i{display:" + display + "} #s{height:50%;width:10px}");
      const bool walks = mode == GLAY_DOCUMENT_QUIRKS && (display == "block" || display == "inline-block");
      EXPECT_EQ(o.s.h, px(walks ? 50 : 0)) << display << " mode " << mode;
    }
  }
}

TEST(Quirks, TheBlocksIgnoreLineHeightQuirk) {
  static const QuirkCase cases[] = {
      {"<div id=a>X</div>", 50, 50},                                              // its own text: its line-height counts
      {"<div id=a><span style='line-height:20px'>X</span></div>", 20, 50},         // text only in an inline box
      {"<div id=a><span class=ib></span></div>", 10, 50},                          // an atomic inline only
      {"<div id=a style='width:40px'>XX <span style='line-height:20px'>XX</span></div>", 70, 100}, // line by line
      {"<div id=a>\n<span style='line-height:20px'>X</span></div>", 20, 50},       // white space removed before the line
      {"<div id=a style='width:30px'>X <span style='line-height:20px'>X</span></div>", 70, 100}, // a space after its text
      {"<div id=a><b>X</b> X <b>X</b>\n</div>", 50, 50},                          // white space after text like its own
      // White space removed at the line's end, after an atomic inline (`<img> ` in a cell) or text of another line
      // height, and at its start: none of it counts.
      {"<div id=a><span class=ib></span> </div>", 10, 50},
      {"<div id=a>\n<span style='line-height:20px'>X</span>\n</div>", 20, 50},
      // A space that stays on the line between two atomic inlines is the block's text: its 50px counts.
      {"<div id=a><span class=ib></span> <span class=ib></span></div>", 50, 50},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
}

// A `<br>` counts by its own line height where the box it is directly in holds nothing else on the line that counts, and nowhere else
// (both browsers after a word; alone, Chromium). In no-quirks mode its line height is not asked for: its parent's strut is there.
TEST(Quirks, ALineBreakCountsWhereItIsAloneInItsBox) {
  static const QuirkCase cases[] = {
      {"<div id=a><br style='line-height:30px'></div>", 30, 50},
      {"<div id=a><br style='line-height:0'></div>", 0, 50},
      {"<div id=a><br></div>", 50, 50},
      {"<div id=a style='line-height:20px'>X<br style='line-height:80px'></div>", 20, 20},
      {"<div id=a>\n <br style='line-height:30px'></div>", 30, 50},
      {"<div id=a><span class=ib></span><br></div>", 10, 50},
      {"<div id=a><span style='line-height:20px'>X</span><br></div>", 20, 50},
      // In a box of its own it counts beside text elsewhere.
      {"<div id=a><b style='line-height:20px'>X</b><span style='line-height:70px'><br></span></div>", 70, 70},
      {"<div id=a><b style='line-height:20px'>X</b><span style='line-height:70px'><br style='line-height:30px'></span></div>", 30, 70},
      {"<div id=a><span style='line-height:20px'>X<br style='line-height:70px'></span></div>", 20, 50},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
}

TEST(Quirks, TheLineHeightCalculationQuirk) {
  static const QuirkCase cases[] = {
      // An empty inline box with no inline-axis edges: its line-height does not count.
      {"<div id=a style='line-height:20px'>X<span id=s style='line-height:80px'></span></div>", 20, 80},
      // With padding or a border at either inline side it does.
      {"<div id=a style='line-height:20px'>X<span style='line-height:80px;padding-left:5px'></span></div>", 80, 80},
      {"<div id=a style='line-height:20px'>X<span style='line-height:80px;padding-right:5px'></span></div>", 80, 80},
      {"<div id=a style='line-height:20px'>X<span style='line-height:80px;border-left:1px solid'></span></div>", 80, 80},
      // Its margins are not among the text's conditions (the Quirks Mode Standard §3.3 names border and padding): an
      // empty box with an inline margin takes the quirk all the same, at either side.
      {"<div id=a style='line-height:20px'>X<span style='line-height:80px;margin-left:5px'></span></div>", 20, 80},
      {"<div id=a style='line-height:20px'>X<span style='line-height:80px;margin-right:5px'></span></div>", 20, 80},
      // So does one with margins holding only an atomic inline, or only an inner box's text.
      {"<div id=a><span style='line-height:20px;margin-left:5px'><span class=ib></span></span></div>", 10, 50},
      {"<div id=a style='line-height:20px'><span style='line-height:80px;margin:0 5px'><span style='line-height:20px'>X</span>"
       "</span></div>",
          20, 80},
      // A block margin is not an inline-axis one either way.
      {"<div id=a style='line-height:20px'>X<span style='line-height:80px;margin-top:5px'></span></div>", 20, 80},
      // An empty one beside content off the baseline adds nothing either, not even a point at its baseline: a 10px atomic
      // inline raised 30px is a line 10px tall (no-quirks: the 50px strut, 31px above the baseline and 19px below, and
      // the atomic inline 40px above it); an empty box raised 30px is nothing (no-quirks: its strut 61px above the
      // baseline); one in a raised box with text is nothing beside the text (31px above and 19px below the raised
      // baseline); and text of line-height 0 is a line of no height (its inline box is a point 6px above the baseline).
      {"<div id=a><span class=ib style='vertical-align:30px'></span><span id=s></span></div>", 10, 59},
      {"<div id=a><span class=ib style='vertical-align:30px'></span><span id=s style='margin-left:5px'></span></div>", 10, 59},
      {"<div id=a><span class=ib></span><span id=s style='vertical-align:30px'></span></div>", 10, 80},
      {"<div id=a><span class=ib></span><span style='vertical-align:30px'>X<span id=s></span></span></div>", 61, 80},
      {"<div id=a><span style='line-height:0'>X</span><span id=s></span></div>", 0, 50},
      // A box holding only a space that stays on its line holds text: its 20px counts (a space removed would not).
      {"<div id=a><span class=ib></span><span style='line-height:20px'> </span><span class=ib></span></div>", 20, 50},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
  for (GLAY_DocumentMode mode : kQuirkModes) {
    // The box itself keeps its content area (CSS 2 §10.6.1) about the baseline: only its share of the line's height
    // goes (the pinned Chromium; Firefox gives it no height, design.md §12).
    QuirkOut o = quirk_lay("<div id=a style='line-height:20px'>X<span id=s style='line-height:80px'></span></div>", mode);
    EXPECT_EQ(o.s, R(20, 0, 0, 20)) << mode;
    // One holding only an atomic inline: the atomic inline alone (in no-quirks mode the box's own strut counts as well).
    o = quirk_lay("<div id=a><span id=s style='line-height:20px'><span class=ib></span></span></div>", mode);
    EXPECT_TRUE(o.refused.features.empty()) << mode;
    EXPECT_EQ(o.a.h, px(10)) << mode;
    EXPECT_EQ(o.s, R(0, -6, 20, 20)) << mode;
    // An inline margin keeps its room on the line: the empty box with a 5px margin starts 5px after the X.
    o = quirk_lay("<div id=a style='line-height:20px'>X<span id=s style='line-height:80px;margin-left:5px'></span>Y</div>", mode);
    EXPECT_TRUE(o.refused.features.empty()) << mode;
    EXPECT_EQ(o.a.h, px(20)) << mode;
    EXPECT_EQ(o.s, R(25, 0, 0, 20)) << mode;
    o = quirk_lay("<div id=a><span id=s style='line-height:20px;margin-left:5px'><span class=ib></span></span></div>", mode);
    EXPECT_EQ(o.s.x, px(5)) << mode;
    // Text only in an inner box: the outer box's line-height is not asked for.
    o = quirk_lay("<div id=a style='line-height:20px'><span id=s style='line-height:80px'><span style='line-height:20px'>X"
                  "</span></span></div>",
        mode);
    EXPECT_TRUE(o.refused.features.empty()) << mode;
    EXPECT_EQ(o.a.h, px(20)) << mode;
    EXPECT_EQ(o.s, R(0, 0, 20, 20)) << mode;
  }
}

// A box the line height calculation quirk sets aside but whose vertical-align moves it (design.md §12): one of
// layout-inline's boxes whose strut is not counted, so its shift is carried by what it holds and only that counts. Its
// text in its own style counts what its strut would (20px Ahem at 50px, raised 5px: 36px above the baseline and 14px
// below); text of another size in it, a box shifted again in it or an atomic inline in it counts for itself. No-quirks
// mode is the control, where the strut (31px above, 19px below) and every box's own count as well.
TEST(Quirks, ABoxTheQuirkSetsAsideKeepsItsShift) {
  static const QuirkCase cases[] = {
      // 30px text in it: 34px above its baseline and 16px below, raised 5px.
      {"<div id=a><span id=s style='vertical-align:5px'>X<span style='font-size:30px'>Y</span></span></div>", 53, 58},
      // Raised 2px more: 38px above and 12px below.
      {"<div id=a><span id=s style='vertical-align:5px'>X<span style='vertical-align:2px'>Y</span></span></div>", 52, 57},
      // A 10px atomic inline on its raised baseline: within the text.
      {"<div id=a><span id=s style='vertical-align:5px'>X<span class=ib></span></span></div>", 50, 55},
      {"<div id=a><span style='vertical-align:5px'>X<span id=s style='padding-left:2px'><span class=ib></span></span></span></div>",
          50, 55},
      // An inline margin does not keep the quirk off (the text names border and padding).
      {"<div id=a><span id=s style='vertical-align:5px;margin-left:2px'>X<span class=ib></span></span></div>", 50, 55},
      // Only an atomic inline in it: the atomic inline alone, 15px above the baseline and 5px below it.
      {"<div id=a><span style='vertical-align:5px'><span class=ib></span></span></div>", 10, 55},
      // Of its own contribution: the same.
      {"<div id=a><span id=s style='vertical-align:5px'>X<b>Y</b></span></div>", 50, 55},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
  for (GLAY_DocumentMode mode : kQuirkModes) {
    // A ::before list item raised 5px whose marker is in a font of its own: the ::before is the box the marker is in,
    // with a margin as without one, and with padding.
    for (const char * edge : {"", "margin-left:2px;", "padding-left:2px;"}) {
      const std::string sheet = std::string("#s::before{display:inline list-item;list-style-position:inside;vertical-align:5px;"
                                            "content:'X';") +
          edge + "} #s::before::marker{font-size:30px}";
      EXPECT_TRUE(quirk_lay("<div id=a><span id=s>Y</span></div>", mode, sheet).refused.features.empty()) << edge << " " << mode;
    }
  }
}

// A box the quirk sets aside is the parent its children are aligned against (CSS Inline 3, 4: `text-top` is the
// parent's text-over edge), as in no-quirks mode. An empty 40px span with no leading, which the quirk sets aside after
// the block's "X" (31px above its baseline and 19px below on 50px lines): a 60px atomic inline at its text top, 32px
// above the baseline, reaches 28px below it, a 60px line; a 10px span of 50px lines (28px above its baseline, 22px
// below) at its text top reaches 18px below it, a 51px line, where aligned against the block it is a 50px one. In
// no-quirks mode the span's strut (32px and 8px) adds nothing.
TEST(Quirks, ABoxTheQuirkSetsAsideIsItsChildrensParent) {
  static const QuirkCase cases[] = {
      {"<div id=a>X<span style='font-size:40px;line-height:40px'><span class=ib style='vertical-align:text-top;height:60px'>"
       "</span></span></div>",
          60, 60},
      {"<div id=a>X<span style='font-size:40px;line-height:40px'><span style='vertical-align:text-top;font-size:10px'>Y"
       "</span></span></div>",
          51, 51},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
}

// A box of forced line breaks alone whose line height is below its content area's (CSS 2 §10.8.1: a negative
// half-leading): its inline box is where the half-leading puts it, on whichever side of the baseline, and its vertical-
// align places it as any inline box's (CSS Inline 3, 4). In 30px Ahem (24px above the baseline, 6px below) of 30px lines,
// no leading, a box of `line-height: 0` is a point 9px above its baseline, and so is its break, text of the same style.
// A 10px atomic inline raised 40px (50px to 40px above the baseline) is the rest of the line; in no-quirks mode the
// block's strut adds 24px above and 6px below. Under the quirks the line runs from the atomic inline's top to the point:
// on the baseline, 9px above it (41px); raised 5px, 14px (36px); `super` raises it by a third of the block's 30px, to
// 19px (31px); `sub` lowers it by a fifth, to 3px (47px); `text-top` puts it at the block's text top, 24px (26px);
// `text-bottom` at its text bottom, 6px below (56px); `top` and `bottom` put it at the line's top or bottom, which it
// does not move (10px). In every mode `X` before it on the block's 50px lines is the line (50px).
TEST(Quirks, ABoxOfBreaksBelowItsContentArea) {
  static const QuirkCase cases[] = {
      {"<div id=a>X<span style='line-height:0'><br></span></div>", 50, 50},
      {"<div id=a>X<span style='line-height:100px'><span style='line-height:0'><br></span></span></div>", 50, 100},
      {"<div id=a>X<span style='line-height:100px'><span style='line-height:0;margin-left:5px'><br></span></span></div>", 50, 100},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0'>"
       "<br></span></div>",
          41, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:alphabetic'><br></span></div>",
          41, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:5px'><br></span></div>",
          36, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:super'><br></span></div>",
          30, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:sub'><br></span></div>",
          48, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:text-top'><br></span></div>",
          26, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:text-bottom'><br></span></div>",
          56, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:top'><br></span></div>",
          10, 56},
      {"<div id=a style='font:30px/30px Ahem'><span class=ib style='vertical-align:40px'></span><span style='line-height:0;"
       "vertical-align:bottom'><br></span></div>",
          10, 56},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
}

// A `display: contents` element's text is directly in the box the element is in (CSS Display 3, 2.5), so under the
// quirks it is that box's text, which counts all the box's strut would (CSS Inline 3, 4.6: the box's layout bounds are
// its own), whatever the element's line height: in a box of 80px lines (46px above the baseline, 34px below) the line
// is 80px in every mode, where `X` on the block's 50px lines alone would make a 50px one.
TEST(Quirks, ADisplayContentsElementsTextIsItsBoxs) {
  static const QuirkCase cases[] = {
      {"<div id=a>X<span style='line-height:80px'><span style='display:contents'>Y</span></span></div>", 80, 80},
      {"<div id=a>X<span style='line-height:80px'><span style='display:contents;line-height:0'>Y</span></span></div>", 80, 80},
  };
  quirk_cases(cases, sizeof cases / sizeof cases[0]);
}

// A collapsible space that collapsing removes inside a line (CSS Text 3, 4.1.1) counts nothing under the quirks, as one
// removed at a line's start or end does. An inline box with inline-axis border or padding makes a line box contribution
// of its own on every line it is on, its strut: as both pinned browsers lay it out.
TEST(Quirks, OnlyWhatStaysOnALineCounts) {
  const std::string nested = "<div id=a style='line-height:20px'><span id=s style='line-height:80px;padding-left:2px'>"
                             "<span style='line-height:20px'>X</span></span></div>";
  const std::string atomic = "<div id=a><span id=s style='padding-left:2px;line-height:20px'><span class=ib></span></span></div>";
  static const QuirkCase laid[] = {
      // The span's space collapses away after the block's (20px): nothing of the span stays.
      {"<div id=a style='line-height:20px'><span class=ib></span> <span style='line-height:80px'> </span><span class=ib></span></div>", 20, 80},
      {"<div id=a style='line-height:20px'>X <span style='line-height:80px'> </span><span class=ib></span></div>", 20, 80},
      {"<div id=a style='line-height:20px'>X <span style='line-height:80px'> </span>Y</div>", 20, 80},
      // After a space of the same contribution (a bold face of Ahem's metrics): the block's 50px.
      {"<div id=a><span class=ib></span> <b> </b><span class=ib></span></div>", 50, 50},
      // Before text of its own run, which counts the 80px with it.
      {"<div id=a style='line-height:20px'>X <span style='line-height:80px'> Y</span></div>", 80, 80},
      // At the line's start, before any content: removed.
      {"<div id=a style='line-height:20px'> <span style='line-height:80px'> </span><span class=ib></span></div>", 10, 80},
      // At the line's end, before the end of the block, a forced break or a preserved segment break: removed with the
      // space that stays (the second line's "Y" is 20px).
      {"<div id=a style='line-height:20px'>X <span style='line-height:80px'> </span></div>", 20, 80},
      {"<div id=a style='line-height:20px'>X <span style='line-height:80px'> </span><br>Y</div>", 40, 100},
      {"<div id=a style='line-height:20px;white-space:pre-line'>X <span style='line-height:80px'> </span>\nY</div>", 40, 100},
  };
  quirk_cases(laid, sizeof laid / sizeof laid[0]);
  for (GLAY_DocumentMode mode : kQuirkModes) {
    QuirkOut n = quirk_lay(nested, mode), at = quirk_lay(atomic, mode);
    EXPECT_TRUE(n.refused.features.empty()) << mode;
    EXPECT_EQ(n.a.h, px(80)) << mode; // the box's 80px strut
    EXPECT_EQ(n.s, R(0, 30, 22, 20)) << mode;
    EXPECT_TRUE(at.refused.features.empty()) << mode;
    EXPECT_EQ(at.a.h, px(20)) << mode; // the box's 20px strut, the 10px atomic inline on its baseline
    EXPECT_EQ(at.s, R(0, 0, 22, 20)) << mode;
  }
}

// The text limit bounds one inline formatting context's text.
TEST(Refusals, TheTextLimitHolds) {
  std::string text(300, 'X');
  Page p("<div id=a>" + text + "</div>", kBase);
  GLAY_Limits lim{};
  lim.max_text_bytes = 200;
  GLAY_ContextOptions o = glay_context_options_default();
  o.tree = p.t();
  o.registry = registry();
  o.fonts = glay_test_fonts(true);
  o.limits = &lim;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_text_bytes");
  glay_context_destroy(c);
}

// ---- br: a forced line break (HTML, "Phrasing content": `br { display-outside: newline; }`) ----

// A br ends its line: what follows starts the next one, and a br in an inline box splits that box's fragments.
TEST(Br, EndsTheLine) {
  Page p("<div id=a><span id=s>XX</span><br><span id=t>YY</span></div>"
         "<div id=b><span id=u>XX<br>YY</span></div><div id=z>X</div>",
      kBase);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.lines[p.el("#a")].size(), 2u);
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 20, 40, 20));
  const void * u = p.el("#u");
  ASSERT_EQ(l.rects[u].size(), 2u);
  EXPECT_EQ(l.rects[u][0].y, px(40));
  EXPECT_EQ(l.rects[u][1].y, px(60));
  EXPECT_EQ(l.at(p.el("#z")).y, px(80));
}

// Two brs make an empty line between them; a br at the end of a block makes none after it, but a br alone is a line
// (br-two, br-end-of-block).
TEST(Br, TwoMakeAnEmptyLineAndOneAtTheEndNone) {
  Page p("<div id=a>XX<br><br><span id=s>YY</span></div><div id=b>XX<br></div><div id=c><br></div>"
         "<div id=d>XX<br><br></div><div id=e>XX<br> </div><div id=z>X</div>",
      kBase);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.lines[p.el("#a")].size(), 3u);
  EXPECT_EQ(l.at(p.el("#s")).y, px(40));
  EXPECT_EQ(l.at(p.el("#a")).h, px(60));
  EXPECT_EQ(l.at(p.el("#b")).h, px(20));
  EXPECT_EQ(l.at(p.el("#c")).h, px(20));
  EXPECT_EQ(l.at(p.el("#d")).h, px(40));
  EXPECT_EQ(l.at(p.el("#e")).h, px(20)); // the collapsible space after it goes with it
  EXPECT_EQ(l.at(p.el("#z")).y, px(160));
}

// Under nowrap a br still breaks; a collapsible segment break elsewhere in the paragraph is still a space, and the
// spaces around a br are removed with it (br-nowrap, br-spaces).
TEST(Br, BreaksUnderNowrapAndKeepsCollapsing) {
  Page p("<div id=a><span id=s>XX</span> <span id=t>XX</span><br><span id=u>YY</span></div>"
         "<div id=b><span>XX</span>\n<span id=v>YY</span>   <br>   <span id=w>ZZ</span></div>",
      std::string(kBase) + "#a{white-space:nowrap;width:30px} #b{width:300px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#t")), R(60, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(0, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#v")), R(60, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#w")), R(0, 60, 40, 20));
}

// A line feed in generated content breaks as a br does where white space keeps segment breaks (br-generated-newline);
// a br under pre is one break, the line feeds beside it others (br-pre).
TEST(Br, GeneratedLineFeedsAndPre) {
  Page p("<div id=a><span class=k>X</span><span id=s>X</span></div><div id=b>X<br>\n<span id=t>X</span></div>",
      std::string(kBase) + "#a{white-space:pre-line} #a .k::after{content:'\\A'} #b{white-space:pre}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 80, 20, 20));
}

// The HTML Standard's rendering gives a br `display-outside: newline`, a forced break that is no box: whatever
// inline-level display it is given it breaks the line, and its margins, borders and padding take no room. The span
// after it starts the second line at its start, as after a plain br; a block br is an empty block box.
TEST(Br, AnyInlineLevelDisplayBreaksAndItsEdgesTakeNoRoom) {
  const char * sheets[] = {"", "br{display:inline-block}", "br{display:run-in}", "br{display:inline list-item}",
      "br{display:inline flow-root}", "br{margin:0 30px;padding:0 10px;border:solid 5px}",
      "br{display:inline-block;margin-left:40px}"};
  for (const char * sheet : sheets) {
    Page p("<div id=a>XX<span id=t>X</span><br><span id=s>X</span></div>", std::string(kBase) + sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << sheet;
    EXPECT_EQ(l.at(p.el("#t")), R(40, 0, 20, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 20, 20)) << sheet;
    EXPECT_EQ(l.at(p.el("#a")).h, px(40)) << sheet;
  }
}

// A br is refused for nothing: not for what it clears, its display or its own edges
// (Br.AnyInlineLevelDisplayBreaksAndItsEdgesTakeNoRoom), nor any white-space-collapse.
TEST(Br, IsNeverRefused) {
  struct Case {
    const char * body;
    const char * sheet;
  } cases[] = {
      {"<div>X<br>Y</div>", ""},
      {"<div>X<br clear=all>Y</div>", ""},
      {"<div>X<br>Y</div>", "br{clear:left}"},
      {"<div>X<br>Y</div>", "br{clear:top}"},
      {"<div>X<br>Y</div>", "br{display:inline-block}"},
      {"<div>X<br>Y</div>", "br{margin-left:3px}"},
      {"<div>X<br>Y</div>", "br{padding-top:3px}"}, // block-axis: a br's own box has no part in its line
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << k.sheet << ": " << cx.refused.features[0];
  }
}

// A br ends its line under every white-space-collapse, those that drop or keep as a space a segment break too, and
// leaves what collapse does to the other segment breaks of its paragraph as it is: between East Asian characters they
// are removed (CSS Text 3, 4.1.3).
TEST(Br, BreaksUnderEveryWhiteSpaceCollapse) {
  struct Case {
    const char * sheet;
    int x; // where the text after the break begins
  } cases[] = {{"#a{white-space-collapse:discard}", 0}, {"#a{white-space-collapse:preserve-spaces}", 0},
      {"#a{white-space-collapse:preserve}", 0}, {"#a{white-space-collapse:preserve-breaks}", 0},
      {"#a{white-space-collapse:break-spaces}", 0}, {"#a{white-space-collapse:collapse}", 0}};
  for (const Case & k : cases) {
    Page p("<div id=a>X<br><span id=t>Y</span></div>", std::string(kBase) + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#t")), R(k.x, 20, 20, 20)) << k.sheet;
    EXPECT_EQ(l.at(p.el("#a")).h, px(40)) << k.sheet;
  }
  // The white space of the box the br is in changes nothing.
  Page p("<div id=a>X<span id=s>Y<br>Z</span></div>", std::string(kBase) + "#s{white-space-collapse:preserve-spaces}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  for (const char * body : {"<div>一\n<span id=t>二</span><br>Y</div>", "<div>一\n<span id=t>二</span></div>",
           "<div><span style='white-space:pre'>一</span>\n<span id=t>二</span><br>Y</div>"}) {
    Page q(body, kBase);
    Context qx(q);
    Laid m;
    ASSERT_NO_FATAL_FAILURE(lay(m, qx));
    EXPECT_EQ(m.at(q.el("#t")).x, px(20)) << body;
  }
}

// A br is a forced bidi paragraph break (CSS Writing Modes 4, 2.4): under unicode-bidi: plaintext the text after it
// finds its own direction, so a right-to-left paragraph after a left-to-right one starts at the right.
TEST(Br, IsABidiParagraphBreak) {
  for (const char * sheet : {"#a{unicode-bidi:plaintext;width:200px}",
           "#a{unicode-bidi:plaintext;width:200px;white-space-collapse:preserve-spaces}"}) {
    Page p("<div id=a><span id=s>X</span><br><span id=t>\u05D0\u05D1</span></div>", std::string(kBase) + sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#s")).x, px(0)) << sheet;
    EXPECT_EQ(l.at(p.el("#t")), R(160, 20, 40, 20)) << sheet;
  }
}

// An inline box's edges beside a br are on the br's line, as both pinned browsers draw them: an end edge before a br it
// ends with against the text before it; a box of brs alone with its start edge on the first br's line and its end edge
// on the last's (br-box-edges, inline-edges-forced-break). The numbers are the browsers', a box with nothing wide in
// any piece being the rectangle holding its pieces here (CSSOM View gives its first).
TEST(Br, AnInlineBoxsEdgesBesideIt) {
  Page p("<div id=a>Y<span id=s style='margin-right:6px'><span id=z>Z</span><br></span><span id=q>Q</span></div>"
         "<div id=b><span id=t style='margin-left:6px;margin-right:9px'><br></span><span id=r>Q</span></div>"
         "<div id=c><span id=y>Z</span><span id=u style='margin-left:6px;margin-right:9px'><br><br></span><span id=w>Q</span></div>",
      kBase);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#z")), R(20, 0, 20, 20));
  EXPECT_EQ(l.at(p.el("#q")), R(0, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(6, 40, 0, 20));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 60, 20, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(0, 80, 26, 40));
  EXPECT_EQ(l.at(p.el("#w")), R(0, 120, 20, 20)); // the second br's line is empty
}

// Under text-align: right the edges take room on the br's line (br-box-edges-aligned).
TEST(Br, AnInlineBoxsEdgesTakeRoomOnItsLine) {
  Page p("<div id=a><span id=y>Y</span><span id=s style='margin-left:6px'><br></span><span id=z>Z</span></div>"
         "<div id=b><span id=t style='margin-right:6px'><span id=x>Y</span><br></span></div>"
         "<div id=c><span id=v>Y</span><span id=u style='margin-left:6px;margin-right:10px'><br></span></div>",
      std::string(kBase) + "div{text-align:right}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#y")).x, px(1254));
  EXPECT_EQ(l.at(p.el("#s")), R(1280, 0, 0, 20));
  EXPECT_EQ(l.at(p.el("#z")), R(1260, 20, 20, 20));
  EXPECT_EQ(l.at(p.el("#x")).x, px(1254));
  EXPECT_EQ(l.at(p.el("#v")).x, px(1244));
  EXPECT_EQ(l.at(p.el("#u")), R(1270, 60, 0, 20));
}

// The box tree (CSS 2 §10.8.1, CSS Inline 3 §4): each inline box's strut counts on every line holding its content, each
// vertical-align is against its parent box, nesting, and a box's edges are on the box, wherever its line ends. Every
// value here is what both pinned browsers lay out (Chromium 156 and Firefox 158, 20px Ahem, 1280px wide). q1, q2 and q4
// to q6 are in quirks mode, q4 to q6 a shifted box with no edges, which stays in the tree; r1 to r5 and e15 put an empty
// inline box or an atomic inline before a forced break, r5 and e15 right to left.
struct TreeCase {
  const char * name;
  bool quirks;
  const char * sheet;
  const char * body;
  std::vector<std::pair<const char *, Rect>> boxes;
};

// dominant-baseline and alignment-baseline (CSS Inline 3, 4.1 and 4.2.2): a box's baseline of a kind on its parent's of
// the same kind. 20px Ahem (16px ascent, 4px descent, no BASE table: the central baseline 6px above the alphabetic one,
// 12px at 40px; the hanging one .6em above it) on 20px lines, a 40px box (its inline box 10px of half-leading inside
// its content area on each side). On alphabetic baselines its inline box reaches 22px above the baseline and the line
// is 26px, its content area from 10px above the line. On central ones both inline boxes are 10px about the central
// baseline: a 20px line, the box's content area again from 10px above it. On hanging ones the root's inline box is 4px
// above the hanging baseline and 16px below, the box's 2px to 22px below: a 26px line, the box from 4px above it. Naming
// central as the box's alignment baseline under the root's alphabetic dominant baseline is the central case. The
// block's baseline is the root's alphabetic one wherever the line's is (26 - 4, 20 - 4).
TEST(Baselines, EveryDominantAndAlignmentBaseline) {
  struct Case {
    const char * sheet;
    double line, top, baseline;
  } cases[] = {
      {"", 26, -10, 22},
      {"#a{dominant-baseline:central}", 20, -10, 16},
      {"#a{dominant-baseline:hanging}", 26, -4, 16},
      {"#s{alignment-baseline:central}", 20, -10, 16},
      {"#a{dominant-baseline:central} #s{alignment-baseline:central}", 20, -10, 16},
  };
  for (const Case & k : cases) {
    Page p("<div id=a>X<span id=s>X</span></div>", std::string(kBase) + "#a{line-height:20px} #s{font-size:40px} " + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.line)) << k.sheet;
    EXPECT_EQ(l.at(p.el("#s")), R(20, k.top, 40, 40)) << k.sheet;
    ASSERT_TRUE(l.baselines[p.el("#a")].has_first) << k.sheet;
    EXPECT_EQ(glay_unit_to_raw(l.baselines[p.el("#a")].first), px(k.baseline)) << k.sheet;
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet;
  }
}

// A box that holds only a forced line break stands in its line as an object of its inline box's extent, measured from
// its dominant baseline (CSS Inline 3, 4.1): a 40px box on central baselines is 20px either side of the root's central
// baseline, as the 20px root's text is 10px, so the first line is 40px (it would be 42px measured from the alphabetic
// one: 32px above it and 8px below), and the second 20px.
TEST(Baselines, ABoxOfBreaksOnItsDominantBaseline) {
  Page p("<div id=a>X<span id=s><br></span>Y</div>",
      std::string(kBase) + "#a{line-height:20px;dominant-baseline:central} #s{font-size:40px;line-height:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#a")).h, px(60));
}

// An inline box inside a shifted one is where layout-inline put its piece, its own alignment to an edge included, on a
// line where the shifted box holds nothing else: the inner box's top on the line's top.
TEST(Baselines, AnEdgeAlignmentInsideAShiftedBox) {
  Page p("<div id=a>X<span id=s style='vertical-align:5px'><span id=b style='vertical-align:top'>Y</span></span></div>",
      std::string(kBase));
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")).y, 0);
  EXPECT_EQ(l.at(p.el("#a")).h, px(25));
  EXPECT_EQ(l.at(p.el("#s")), R(20, 0, 20, 20));
  EXPECT_TRUE(cx.refused.features.empty());
}

TEST(Tree, NestedInlineBoxesAreLaidOutAsBothBrowsersDo) {
  const TreeCase cases[] = {
      {"n1", false, "",
          "<div id=a><span id=s>X<span id=b style='font-size:30px'>Y</span></span></div>",
          {{"a", R(0, 0, 1280, 30)}, {"s", R(0, 8, 50, 20)}, {"b", R(20, 0, 30, 30)}}},
      {"n2", false, "",
          "<div id=a>X<span id=s style='vertical-align:5px'>Y<span id=b style='vertical-align:5px'>Z</span></span></div>",
          {{"a", R(0, 0, 1280, 30)}, {"s", R(20, 5, 40, 20)}, {"b", R(40, 0, 20, 20)}}},
      {"n4", false, "",
          "<div id=a style='line-height:20px'>X<span id=s style='line-height:60px'><span id=b style='line-height:20px'>Y</span></span></div>",
          {{"a", R(0, 0, 1280, 60)}, {"s", R(20, 20, 20, 20)}, {"b", R(20, 20, 20, 20)}}},
      {"n5", false, "",
          "<div id=a>X<span id=s style='vertical-align:10px'>Y<span id=b class=ib></span></span></div>",
          {{"a", R(0, 0, 1280, 30)}, {"s", R(20, 0, 30, 20)}, {"b", R(40, 6, 10, 10)}}},
      {"n6", false, "",
          "<div id=a>X<span id=s style='font-size:40px'><span id=b class=ib></span></span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(20, 0, 10, 40)}, {"b", R(20, 22, 10, 10)}}},
      {"n7", false, "",
          "<div id=a>X<span id=s style='vertical-align:top'>Y<span id=b style='font-size:40px'>Z</span></span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(20, 16, 60, 20)}, {"b", R(40, 0, 40, 40)}}},
      {"n8", false, "",
          "<div id=a>X<span id=s style='font-size:40px'>Y<span id=b style='vertical-align:text-top'>Z</span></span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(20, 0, 80, 40)}, {"b", R(60, 0, 40, 40)}}},
      {"n9", false, "",
          "<div id=a>X<span id=s style='font-size:40px'>Y<span id=b style='vertical-align:middle'>Z</span></span></div>",
          {{"a", R(0, 0, 1280, 44)}, {"s", R(20, 4, 80, 40)}, {"b", R(60, 0, 40, 40)}}},
      {"n10", false, "",
          "<div id=a style='width:60px'>X <span id=s style='vertical-align:10px'>Y <span id=b style='vertical-align:5px'>ZZZ</span></span></div>",
          {{"a", R(0, 0, 60, 65)}, {"s", R(0, 0, 60, 55)}, {"b", R(0, 30, 60, 20)}}},
      {"n11", false, "",
          "<div id=a>X<span id=s style='vertical-align:bottom;font-size:40px'>Y<span id=b style='font-size:10px;vertical-align:5px'>Z</span></span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(20, 0, 50, 40)}, {"b", R(60, 19, 10, 10)}}},
      {"n12", false, "",
          "<div id=a style='line-height:20px'>X<span id=s style='font-size:40px;line-height:40px'><span id=b class=ib style='vertical-align:text-bottom'></span></span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(20, 0, 10, 40)}, {"b", R(20, 30, 10, 10)}}},
      {"n13", false, "",
          "<div id=a>X<span id=s style='padding:0 4px;border-left:2px solid;margin-right:3px'>Y<span id=b style='margin-left:5px;font-size:30px'>Z</span></span>Q</div>",
          {{"a", R(0, 0, 1280, 30)}, {"s", R(20, 8, 65, 20)}, {"b", R(51, 0, 30, 30)}}},
      {"n14", false, "",
          "<div id=a style='width:50px'><span id=s style='box-decoration-break:clone;padding:0 4px'>XX YY<span id=b style='font-size:10px'>ZZ</span></span></div>",
          {{"a", R(0, 0, 50, 40)}, {"s", R(0, 0, 68, 40)}, {"b", R(44, 28, 20, 10)}}},
      {"q1", true, "",
          "<div id=a style='line-height:20px'><span id=s style='line-height:80px;padding-left:2px'><span id=b style='line-height:20px'>X</span></span></div>",
          {{"a", R(0, 0, 1280, 80)}, {"s", R(0, 30, 22, 20)}, {"b", R(2, 30, 20, 20)}}},
      {"q2", true, "",
          "<div id=a><span id=s style='padding-left:2px;line-height:20px'><span id=b class=ib></span></span></div>",
          {{"a", R(0, 0, 1280, 20)}, {"s", R(0, 0, 12, 20)}, {"b", R(2, 6, 10, 10)}}},
      {"r1", false, "#a{direction:rtl}",
          "<div id=a>Y<span id=s style='margin:0 6px'><br></span>Z</div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(1254, 0, 0, 20)}}},
      {"r2", false, "#a{direction:rtl}",
          "<div id=a>Y<span id=s style='margin:0 6px'></span><br>Z</div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(1254, 0, 0, 20)}}},
      {"r3", false, "#a{direction:rtl}",
          "<div id=a>Y<span id=s style='margin:0 6px'></span> <br>Z</div>",
          {{"a", R(0, 0, 1280, 40)}, {"s", R(1254, 0, 0, 20)}}},
      {"r5", false, "#a{direction:rtl;text-align:right}",
          "<div id=a><span id=y>Y</span><span id=s style='margin:0 6px'><br></span><span id=z>Z</span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"y", R(1260, 0, 20, 20)}, {"s", R(1254, 0, 0, 20)}, {"z", R(1260, 20, 20, 20)}}},
      {"q4", true, "",
          "<div id=a>X<span id=s style='vertical-align:10px'>Y</span></div>",
          {{"a", R(0, 0, 1280, 30)}, {"s", R(20, 0, 20, 20)}}},
      {"q5", true, "",
          "<div id=a>X<span id=s style='vertical-align:10px'><span id=b>Y</span></span></div>",
          {{"a", R(0, 0, 1280, 30)}, {"s", R(20, 0, 20, 20)}, {"b", R(20, 0, 20, 20)}}},
      {"q6", true, "",
          "<div id=a style='line-height:40px'>X<span id=s style='vertical-align:10px;line-height:40px'><span id=b style='line-height:40px'>Y</span></span></div>",
          {{"a", R(0, 0, 1280, 50)}, {"s", R(20, 10, 20, 20)}, {"b", R(20, 10, 20, 20)}}},
      {"e15", false, "#a{text-align:right;direction:rtl}",
          "<div id=a><span id=y>Y</span><span id=s style='display:inline-block;width:5px;height:5px'></span><br><span id=z>Z</span></div>",
          {{"a", R(0, 0, 1280, 40)}, {"y", R(1260, 0, 20, 20)}, {"s", R(1255, 11, 5, 5)}, {"z", R(1260, 20, 20, 20)}}},
  };
  for (const auto & k : cases) {
    Page p(k.body, std::string(kBase) + ".ib{display:inline-block;width:10px;height:10px}" + k.sheet, k.quirks);
    Context cx(p, true, k.quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    for (const auto & b : k.boxes) {
      EXPECT_EQ(l.at(p.el((std::string("#") + b.first).c_str())), b.second) << k.name << " #" << b.first;
    }
  }
}

// A box with no text stays on the line before a soft wrap, with its edges, as both pinned browsers set it (at x 40 of
// the first line); one holding white space that collapses away layout-inline moves to the next line, which is refused.
TEST(Inline, AnInlineBoxWithNoContentStaysBeforeAWrap) {
  struct Case {
    const char * body;
    int x, y, width;
  } cases[] = {
      {"<div>XX <span id=s></span>YYY</div>", 40, 0, 0},
      {"<div>XX <span id=s class=e></span>YYY</div>", 40, 0, 8},
      {"<div>XX-<span id=s></span>YYY</div>", 60, 0, 0},
      {"<div>ZZZ XX <span id=s class=e></span>YYY</div>", 40, 20, 8},
      {"<div>XX <span id=s class=e></span><span>YYY</span></div>", 40, 0, 8},
      // Held by a box that starts at the text after it, it goes with that text (as Chromium sets it).
      {"<div>XX <span><span id=s class=e></span>YYY</span></div>", 0, 20, 8},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + "div{width:60px} .e{border-left:3px solid;border-right:5px solid}");
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")), R(k.x, k.y, k.width, 20)) << k.body;
  }
}

// A box that begins with a space that collapses into one before it begins before the break that space allows (CSS Text 4,
// 4.3.1: it "retains its soft wrap opportunity"; Firefox does, Chromium begins it on the next line).
TEST(Inline, ABoxThatBeginsWithACollapsedSpaceBeginsBeforeTheBreak) {
  Page p("<div>XX <span id=s> Y</span>YY</div>", std::string(kBase) + "div{width:60px}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 40, 40));
}

// A box holding only white space that collapses away is as one with no content: it stays with the text before a wrap,
// after "XX" at 40px with its own edges (both pinned browsers), where the space it held counted as its text before.
TEST(Inline, AnInlineBoxOfCollapsedWhiteSpaceStaysBeforeAWrap) {
  struct Case {
    const char * body;
    const char * sheet;
    int x, y, width;
  } cases[] = {
      {"<div>XX <span id=s class=e> </span>YYY</div>", "", 40, 0, 8},
      {"<div>XX <span id=s class=e> <i></i> </span>YYY</div>", "", 40, 0, 8},
      {"<div>XX <span id=s> </span>YYY</div>", "div::first-line{color:red}", 40, 0, 0},
      {"<div>XX<br><span id=s> </span>YYY</div>", "", 0, 20, 0},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + "div{width:60px} .e{border-left:3px solid;border-right:5px solid}" + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#s")), R(k.x, k.y, k.width, 20)) << k.body;
  }
}

// The shift of a `::first-line` moves what is on the line in the root inline box, as that of a span round it does (CSS
// Pseudo 4, 3.2; CSS2/selectors/first-line-pseudo-013 and -016).
TEST(Inline, AFirstLineHasTheShiftOfItsStyle) {
  for (const char * shift : {"vertical-align:top", "vertical-align:bottom", "vertical-align:10px"}) {
    Page p("<div id=a>X<span id=s class=big>X</span>X</div><div id=c><span class=fl>X<span id=t class=big>X</span>X</span></div>",
        std::string(kBase) + "#a::first-line{" + shift + "} .fl{" + shift + "} .big{font-size:2em;vertical-align:text-bottom}");
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << shift << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#a")).h, l.at(p.el("#c")).h) << shift;
    EXPECT_EQ(l.at(p.el("#s")).y - l.at(p.el("#a")).y, l.at(p.el("#t")).y - l.at(p.el("#c")).y) << shift;
  }
}

TEST(Br, AStartEdgeAtAForcedBreakIsOnTheBreaksLine) {
  Page p("<div id=b>Y<span id=s2 style='padding-left:6px;border-left:2px solid'><br>Z</span></div>"
         "<div id=c style='white-space:pre'>Y<span id=s3 style='margin-left:6px;padding-left:4px'>\nZ</span></div>"
         "<div id=e style='white-space:pre'>Y<span id=s5 style='padding-left:4px'>\n</span>ZZZ</div>",
      kBase);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s2")), R(0, 0, 28, 40));
  EXPECT_EQ(l.at(p.el("#s3")), R(0, 40, 30, 40));
  EXPECT_EQ(l.at(p.el("#s5")), R(20, 80, 4, 20));
}

// Under the line height calculation quirk a box holding only forced breaks counts its strut on the lines they end, as
// Chromium lays it out (Firefox's lines are shorter).
TEST(Br, ABoxOfBreaksAloneInQuirksMode) {
  Page p("<div id=a>X<span><br></span>Y</div><div id=b>X<span><br><br></span>Y</div>", std::string(kBase) + "span{line-height:60px}");
  Context cx(p, true, GLAY_DOCUMENT_QUIRKS);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(80));
  EXPECT_EQ(l.at(p.el("#b")).h, px(140));
}

// display: none on a br breaks nothing; display: block makes it an empty block box between two anonymous ones
// (br-display).
TEST(Br, Display) {
  Page p("<div id=a>X<br>X</div><div id=b>X<br>X</div><div id=z>X</div>",
      std::string(kBase) + "#a br{display:block} #b br{display:none}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#b")).h, px(20));
}

// ---- the cache ----

// An edit of text, and a restyle of an inline box or of its block container, give what a layout from scratch gives: the
// text properties' among them (a font feature, text-transform, hyphens, and the content language, an edit of `lang`
// being a style change of the element, as the tree's contract says).
TEST(Cache, TextAndInlineEditsEqualScratch) {
  Page live("<div id=a>XX <span id=s>YY</span> ZZ</div><div id=b>Q</div>",
      std::string(kBase) + "#a{width:100px} .p{padding:0 9px} .c{text-align:center} .f{font-size:10px}"
                           " .u{unicode-bidi:bidi-override;direction:rtl} .q{text-autospace:punctuation} .v{writing-mode:vertical-rl}"
                           " .i{unicode-bidi:isolate;direction:rtl} .k{font-feature-settings:'kern' 0;font-variant-ligatures:none}"
                           " .t{text-transform:uppercase} .h{hyphens:auto}");
  static const char kX[] = "x1x"; // Liang's patterns: a break between any two x
  GLAY_HyphenationPatterns en{};
  en.language = "en";
  en.patterns = kX;
  en.patterns_length = sizeof kX - 1;
  std::vector<GLAY_HyphenationPatterns> hyph{en};
  Context inc(live, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), &hyph);
  {
    Laid discarded;
    ASSERT_NO_FATAL_FAILURE(lay(discarded, inc));
  }
  struct Edit {
    const char * selector;
    const char * cls;   // nullptr: a text edit of the selector's first child
    const char * text;
    const char * attr = "class";
  } edits[] = {
      {"#s", "p", nullptr}, {"#a", "c", nullptr}, {"#a", nullptr, "XX XX XX XX"}, {"#s", "f", nullptr},
      {"#b", "f", nullptr}, {"#a", "", nullptr},  {"#s", nullptr, "Y Y Y Y Y Y Y"}, {"#b", nullptr, " "},
      // A refusal of the container found when its inline content is met: a restyle in place would not meet it. Then
      // an override of the container's content, its writing mode (its lines in columns; the span back at the container's
      // font size first), and an isolate on the span.
      {"#a", "q", nullptr}, {"#a", "u", nullptr}, {"#s", "", nullptr}, {"#a", "v", nullptr}, {"#s", "i", nullptr}, {"#a", "v u", nullptr},
      {"#s", "", nullptr}, {"#a", "", nullptr},
      // The text properties: a font feature, a case transform, then hyphens (refused: no patterns for no language)
      // and the language that the patterns serve, which hyphenates the long word into lines.
      {"#s", "k", nullptr}, {"#s", "t", nullptr}, {"#a", nullptr, "XXXXXXXXXXXX "}, {"#a", "h", nullptr},
      {"#a", "en", nullptr, "lang"}, {"#a", "de", nullptr, "lang"}, {"#a", "en", nullptr, "lang"}, {"#a", "", nullptr},
  };
  for (const Edit & ed : edits) {
    GMARK_Tree_Node * n = live.el(ed.selector);
    GLAY_Change ch{};
    if (ed.cls) {
      ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, ed.attr, ed.cls, std::strlen(ed.cls)), GMARK_TREE_OK);
      ch = GLAY_Change{n, GLAY_CHANGE_STYLE};
    } else {
      GMARK_Tree_Node * t = gmark_tree_node_first_child(n);
      ASSERT_EQ(gmark_tree_node_set_data(t, ed.text, std::strlen(ed.text)), GMARK_TREE_OK);
      ch = GLAY_Change{t, GLAY_CHANGE_TEXT};
    }
    live.sync();
    ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
    size_t before = inc.refused.features.size(); // every layout reports all of its refusals
    Laid got;
    ASSERT_NO_FATAL_FAILURE(lay(got, inc));
    Context scratch(live, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), &hyph);
    Laid want;
    ASSERT_NO_FATAL_FAILURE(lay(want, scratch));
    EXPECT_EQ(std::vector<std::string>(inc.refused.features.begin() + before, inc.refused.features.end()),
        scratch.refused.features) << ed.selector << " " << (ed.cls ? ed.cls : ed.text);
    if (ed.cls && std::strcmp(ed.cls, "q") == 0) {
      EXPECT_EQ(scratch.refused.features, (std::vector<std::string>(2, // the block's style, and that of what is in it
          "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)")));
    }
    if (ed.cls && (std::strcmp(ed.cls, "u") == 0 || std::strcmp(ed.cls, "v") == 0 || std::strcmp(ed.cls, "i") == 0)) {
      EXPECT_EQ(scratch.refused.features, std::vector<std::string>{}) << ed.cls;
    }
    for (const char * sel : {"#a", "#s", "#b"}) {
      EXPECT_EQ(got.at(live.el(sel)), want.at(live.el(sel))) << ed.selector << " " << (ed.cls ? ed.cls : ed.text) << " " << sel;
    }
    EXPECT_EQ(got.lines[live.el("#a")], want.lines[live.el("#a")]);
    if (ed.attr != std::string("class") && std::strcmp(ed.cls, "en") == 0) {
      // "XXXX-" (100px) and on: the long word hyphenated, which it is not in German, for which no patterns were given.
      EXPECT_GT(want.lines[live.el("#a")].size(), 3u) << "lang " << ed.cls;
      EXPECT_TRUE(scratch.refused.features.empty()) << scratch.refused.features[0];
    }
    if (ed.attr != std::string("class") && std::strcmp(ed.cls, "de") == 0) {
      // The block container and the inline box in it, which inherits both.
      const char * none = "hyphens: auto in a language no hyphenation patterns were given for (-)";
      EXPECT_EQ(scratch.refused.features, (std::vector<std::string>{none, none}));
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
// `text-box-trim` trims an initial letter box's content area as an inline box's (CSS Inline 3, "Trimming Inline
// Boxes"): its glyphs stay, and under `border-box` alignment the trimmed area is what spans the two alignment points, at
// the font size where it does. Ahem at sink 2 over 40px lines: 70px, its cap height 56px and its descent 14px.
TEST(Inline, AnInitialLettersContentBoxIsTrimmed) {
  struct Case {
    const char * sheet;
    int x, y, width, height;
  } cases[] = {
      {"", 0, 640, 4480, 4480},
      {".l{text-box-trim:trim-both;text-box-edge:cap alphabetic}", 0, 640, 4480, 3584},
      {".l{text-box-trim:trim-start;text-box-edge:ex alphabetic}", 0, 640, 4480, 4480},
      {".l{text-box-trim:trim-end;text-box-edge:cap alphabetic}", 0, 640, 4480, 3584},
      {".l{text-box-trim:trim-both;text-box-edge:text}", 0, 640, 4480, 4480},
      {".l{text-box-trim:trim-both;text-box-edge:cap alphabetic;border:2px solid}", 0, 512, 4736, 3840},
      {".l{initial-letter-align:border-box}", 0, 640, 3584, 3584},
      {".l{initial-letter-align:border-box;text-box-trim:trim-both;text-box-edge:cap alphabetic}", 0, 640, 4480, 3584},
      {".l{initial-letter-align:border-box;text-box-trim:trim-both;text-box-edge:cap alphabetic;border-top:2px solid;"
       "padding-bottom:3px}", 0, 640, 4080, 3584},
      {"div{writing-mode:vertical-lr;height:300px}.l{initial-letter-align:border-box;text-box-trim:trim-start;"
       "text-box-edge:cap alphabetic}", 896, 0, 3584, 4480},
      {"div{writing-mode:vertical-lr;height:300px}.l{initial-letter-align:border-box}", 896, 0, 3584, 3584},
      // In vertical-lr the block-start side is the line-under one.
      {"div{writing-mode:vertical-lr;height:300px}.l{text-box-trim:trim-start;text-box-edge:cap alphabetic}", 896, 0, 3584,
          4480},
  };
  for (const Case & k : cases) {
    Page p("<div><span class=l id=a>X</span>XXX XXXX XXXX XXXX XXXX</div>",
        std::string(kBase) + "div{width:200px;line-height:2}.l{initial-letter:2}" + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.refused.features[0];
    Rect q = l.at(p.el("#a"));
    EXPECT_EQ(q.x, k.x) << k.sheet;
    EXPECT_EQ(q.y, k.y) << k.sheet;
    EXPECT_EQ(q.w, k.width) << k.sheet;
    EXPECT_EQ(q.h, k.height) << k.sheet;
  }
}

// Each line of a letter broken into lines has the trimmed content height.
TEST(Inline, AMultiLineInitialLetterIsTrimmedOnEveryLine) {
  for (bool trim : {false, true}) {
    Page p("<div><span class=l id=a>X<br>X</span>XXX XXXX XXXX XXXX XXXX</div>",
        std::string(kBase) + "div{width:200px;line-height:2}.l{initial-letter:2}" +
            (trim ? ".l{text-box-trim:trim-end;text-box-edge:cap alphabetic}" : ""));
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    const std::vector<Rect> & at = l.rects[p.el("#a")];
    ASSERT_EQ(at.size(), 2u);
    EXPECT_EQ(at[0].h, trim ? 3584 : 4480);
    EXPECT_EQ(at[1].h, trim ? 3584 : 4480);
  }
}

// An inline box whose text ends where a line is broken, with an empty box in it after that text that holds a positioned one, has a
// fragment on the next line too: the empty box and its own end edge, which the fragment before is without; with `clone` both
// have both edges. (Both pinned browsers' client rectangles, and what they answer for a point; CSS Text does not say.)
TEST(Inline, ABoxGoesOnToTheNextLineWithAnEmptyOneThatHoldsAPositionedBox) {
  const struct {
    const char * name;
    const char * body;
    const char * sheet;
    std::vector<Rect> s, u, b, i;
  } cases[] = {
      {"no edges", "<s>aaaa <b><i></i></b></s>bbbb", "", {R(0, 0, 40, 10), R(0, 10, 0, 10)}, {}, {R(0, 10, 0, 10)}, {R(0, 10, 4, 4)}},
      {"edges", "<s>aaaa <b><i></i></b></s>bbbb", "s{border:solid;border-width:0 10px} b{padding:0 10px}",
          {R(0, 0, 50, 10), R(0, 10, 30, 10)}, {}, {R(0, 10, 20, 10)}, {R(10, 10, 4, 4)}},
      {"cloned", "<s>aaaa <b><i></i></b></s>bbbb",
          "div{width:80px} s{border:solid;border-width:0 10px;box-decoration-break:clone} b{padding:0 10px}",
          {R(0, 0, 60, 10), R(0, 10, 40, 10)}, {}, {R(10, 10, 20, 10)}, {R(20, 10, 4, 4)}},
      {"two that end", "<s><u>aaa <b><i></i></b></u></s>bbbb", "s,u{border:solid;border-width:0 10px}",
          {R(0, 0, 50, 10), R(0, 10, 20, 10)}, {R(10, 0, 40, 10), R(0, 10, 10, 10)}, {R(0, 10, 0, 10)}, {R(0, 10, 4, 4)}},
      {"the outer goes on", "<s><u>aaa <b><i></i></b></u>bbbb</s>", "s,u{border:solid;border-width:0 10px}",
          {R(0, 0, 50, 10), R(0, 10, 60, 10)}, {R(10, 0, 40, 10), R(0, 10, 10, 10)}, {R(0, 10, 0, 10)}, {R(0, 10, 4, 4)}},
      {"right to left", "<s>aaaa <b><i></i></b></s>bbbb",
          "div{direction:rtl} s{border:solid;border-width:0 10px 0 20px} i{width:0}", {R(20, 0, 50, 10), R(10, 10, 20, 10)}, {},
          {R(30, 10, 0, 10)}, {R(30, 10, 0, 4)}},
      {"relative, and its containing block", "<s>aaaa <b><i></i></b></s>bbbb",
          "s{border:solid;border-width:0 10px;position:relative} i{inset:0;width:auto;height:auto}",
          {R(0, 0, 50, 10), R(0, 10, 10, 10)}, {}, {R(0, 10, 0, 10)}, {R(10, 0, 0, 20)}},
      {"on one line", "<s>aaaa <b><i></i></b></s>bbbb", "div{width:200px} s{border:solid;border-width:0 10px}",
          {R(0, 0, 70, 10)}, {}, {R(60, 0, 0, 10)}, {R(60, 0, 4, 4)}},
      {"no positioned box", "<s>aaaa <b></b></s>bbbb", "s{border:solid;border-width:0 10px}", {R(0, 0, 60, 10)}, {},
          {R(50, 0, 0, 10)}, {}},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(k.name);
    Page p(std::string("<div>") + k.body + "</div>", std::string("body{font:10px/10px Ahem} div{width:70px;position:relative} s,u{text-decoration:none}"
        "b{font-weight:400} i{position:absolute;width:4px;height:4px}") + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.rects[p.el("s")], k.s);
    if (!k.u.empty()) {
      EXPECT_EQ(l.rects[p.el("u")], k.u);
    }
    EXPECT_EQ(l.rects[p.el("b")], k.b);
    if (!k.i.empty()) {
      EXPECT_EQ(l.rects[p.el("i")], k.i);
    }
  }
}

// Eight times the paragraph is eight times the work, of layout's and of layout-inline's (`make check-work` counts both), however
// it is broken and whatever is in it. (All its ruby on one line is not here: each annotation is placed by a look at what the
// line holds, which is little where the lines are as wide as a page.)
TEST(Inline, WorkGrowsAsTheParagraphDoes) {
  static const struct {
    const char * name;
    const char * unit;
    const char * sheet;
    const char * tail = ""; // as many of these after the units
  } kinds[] = {
      {"words", "XX XXX ", ""},
      {"one line", "XX XXX ", "div{white-space:nowrap}"},
      {"one word", "XXXXXX", "div{overflow-wrap:anywhere}"},
      {"one word that is not broken", "XXXXXX", ""},
      {"preserved lines", "XX XXX\n", "div{white-space:pre-wrap}"},
      {"forced breaks", "XX<br>", ""},
      {"inline boxes", "<b>XX</b> <b>XXX</b> ", ""},
      {"inline boxes on one line", "<b>XX</b> <b>XXX</b> ", "div{white-space:nowrap}"},
      {"decorated boxes", "<b>XX</b> <b>XXX</b> ", "b{text-decoration:underline;padding:0 1px}"},
      {"justified", "XX XXX ", "div{text-align:justify}"},
      {"balanced", "XX XXX ", "div{text-wrap:balance}"},
      {"pretty", "XX XXX ", "div{text-wrap:pretty}"},
      {"atomic inlines", "<i></i> ", "i{display:inline-block;width:20px;height:5px}"},
      {"floats", "<i></i>XX XXX XX ", "i{float:left;width:20px;height:5px}"},
      {"embeddings", "<b dir=rtl>XX</b> XX ", ""},
      {"ruby", "<ruby>XX<rt>X</rt></ruby> ", ""},
      {"merged ruby", "<ruby>X<rt>X</rt>X<rt>X</rt></ruby> ", "ruby{ruby-merge:merge}"},
      {"wide ruby", "<ruby>X<rt>XXX</rt></ruby> XX ", "rt{ruby-overhang:auto}"},
      {"two levels of ruby", "<ruby>XX<rt>X</rt><rt>XX</rt></ruby> ", ""},
      {"ruby in ruby", "<ruby><ruby>XX<rt>X</rt></ruby><rt>X</rt></ruby> ", ""},
      {"ruby on one line", "<ruby>XX<rt>X</rt></ruby> ", "div{white-space:nowrap}"},
      {"ruby in boxes on one line", "<ruby><rb>XX</rb><rt>X</rt></ruby> ", "div{white-space:nowrap}rb{padding:0 1px}"},
      {"emphasis marks on one line", "XX XXX ", "div{white-space:nowrap;text-emphasis:filled dot}"},
      {"hidden ruby under marks", "<ruby>X<rt>X</rt></ruby> <b>XX</b> ", "div{text-emphasis:filled dot}"},
      {"hidden ruby under marks on one line", "<ruby>X<rt>X</rt></ruby> <b>XX</b> ", "div{white-space:nowrap;text-emphasis:filled dot}"},
      {"ruby beside its base", "<ruby>X<rt>X</rt></ruby> ", "rt{ruby-position:inter-character}"},
      {"emphasis marks", "XX XXX ", "div{text-emphasis:filled dot}"},
      {"emphasis marks and ruby", "<ruby>XX<rt>X</rt></ruby> XX ", "div{text-emphasis:filled dot}"},
      {"boxes of their contents", "<b>XX</b> XX ", "b{display:contents;white-space:nowrap}"},
      {"initial letters' lines", "XX <b>XXX</b> ", "div::first-letter{initial-letter:2}"},
      {"soft hyphens", "XX&shy;XXX ", ""},
      {"moved boxes", "<b>XX</b> XX ", "b{position:relative;top:1px}"},
      {"out-of-flow boxes", "<b>XX</b>XX ", "b{position:absolute}"},
      {"out-of-flow boxes that begin lines", "<i></i><b></b>XX<br>", "b{position:absolute}"},
      {"out-of-flow boxes that begin one line", "<b></b>", "b{position:absolute}div{white-space:nowrap}", "<i>XX</i> "},
      {"out-of-flow boxes among text of no width", "<i>&#8203;</i><b></b>", "b{position:absolute}div{white-space:nowrap}"},
      {"hanging spaces in boxes", "<b> </b><b> </b><b> </b><b> </b>", "div{white-space:pre-wrap}"},
  };
  // Long enough that a pass over the whole paragraph for each line would show, where the blocks are counted.
  const int units = std::getenv("GLAY_TEST_WORK") ? 100 : 10;
  for (const auto & k : kinds) {
    Work took[2];
    for (int i = 0; i < 2; i++) {
      std::string body;
      for (int n = 0; n < (i ? 8 : 1) * units; n++) {
        body += k.unit;
      }
      for (int n = 0; *k.tail && n < (i ? 8 : 1) * units; n++) {
        body += k.tail;
      }
      Page p("<div>" + body + "</div>", std::string(kBase) + "div{width:200px}" + k.sheet);
      Context cx(p, false);
      took[i] = glay_test_work(cx, viewport(800, 600), true);
      EXPECT_TRUE(cx.refused.features.empty()) << k.name << ": " << cx.refused.features[0];
    }
    glay_test_expect_linear(took[0], took[1], 8, k.name);
  }
}
