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
#include <cstdint>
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
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), lines(std::move(o.lines)), line_fragments(std::move(o.line_fragments)),
      baselines(std::move(o.baselines)), result(o.result) {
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
    int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
    for (const Rect & r : it->second) {
      x0 = std::min(x0, r.x);
      y0 = std::min(y0, r.y);
      x1 = std::max(x1, r.x + r.w);
      y1 = std::max(y1, r.y + r.h);
    }
    return Rect{x0, y0, x1 - x0, y1 - y0};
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
      out.baselines[glay_box_node(b)] = glay_fragment_baselines(k);
      next = glay_box_node(b);
    }
    collect(k, r.x, r.y, next, out);
  }
}

Laid lay(Context & cx, const GLAY_Environment & env = viewport(), GLAY_Result want = GLAY_OK, GLAY_Error * err = nullptr) {
  Laid out;
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(cx.c, &env, &out.result, &e);
  EXPECT_EQ(r, want) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (err) {
    *err = e;
  }
  if (r == GLAY_OK) {
    collect(glay_layout_result_fragment(out.result), 0, 0, nullptr, out);
  }
  return out;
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
  Laid l = lay(cx);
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

// The glyph data stays reachable from a line's fragment (for painting, through an internal accessor until step 5).
TEST(Lines, TheGlyphDataIsReachableFromALine) {
  Page p("<div id=a>XX YY</div>", std::string(kBase) + "#a{width:40px}");
  Context cx(p);
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
  EXPECT_EQ(l.at(p.el("#a")).h, px(16 + 10 + 4));
  EXPECT_EQ(l.at(p.el("#s")).y, 0);
  // -25% of 40px lowers by 10px: the box's 10px of half-leading below its 4px descent reaches 24px under the baseline,
  // and its top (26px above its own baseline) 16px above the line's, the strut's.
  EXPECT_EQ(l.at(p.el("#b")).h, px(16 + 24));
  // sub lowers by a fifth of the parent's font-size (CSS Inline 3, 4.2), 4px.
  EXPECT_EQ(l.at(p.el("#c")).h, px(16 + 4 + 4));
  EXPECT_EQ(l.at(p.el("#u")).y, l.at(p.el("#c")).y + px(4));
  // super raises by a third of the parent's (20px), not of its own (10px).
  int32_t base = l.at(p.el("#d")).y + px(16);
  int32_t raised = glay_unit_to_raw(glay_unit_from_px_int(20, nullptr)) / 3;
  EXPECT_NEAR(double(l.at(p.el("#v")).y), double(base - raised - px(8)), 1.0);
}

// CSS 2 §9.4.2: a line holding only collapsed white space and inline boxes with no margin, border or padding is
// zero tall and not there for margin collapsing; an inline box on it is an empty rectangle at its top. Padding on an
// empty inline box makes the line count.
TEST(Lines, PhantomLinesAreZeroHeight) {
  Page p("<div id=q></div><div id=a> <span id=s></span> </div><div id=b></div><div id=c><span id=e></span></div>",
      std::string(kBase) + "#q{height:1px;margin-bottom:10px} #a{margin:20px 0} #s{line-height:60px} #b{height:1px}"
                           " #e{padding-left:1px}");
  Context cx(p);
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
  ASSERT_EQ(l.rects[p.el("#s")].size(), 2u);
  EXPECT_EQ(l.rects[p.el("#s")][0], R(0, 0, 10 + 100, 20));
  EXPECT_EQ(l.rects[p.el("#s")][1], R(0, 20, 40 + 10, 20));
  ASSERT_EQ(l.rects[p.el("#t")].size(), 2u);
  EXPECT_EQ(l.rects[p.el("#t")][0], R(0, 40, 120, 20));
  EXPECT_EQ(l.rects[p.el("#t")][1], R(0, 60, 60, 20));
}

// ---- the paragraph's properties (CSS Text 3) ----

TEST(Paragraph, AlignIndentDirectionAndWhiteSpace) {
  Page p("<div id=a><span id=s>XX</span></div><div id=b><span id=t>XX</span></div><div id=c><span id=u>XX</span></div>"
         "<div id=d><span id=v>X</span></div><div id=e><span id=w>X</span>  <span id=x>X</span>\nX</div>"
         "<div id=f>   <span id=y>X</span>    <span id=z>X</span>   </div>",
      std::string(kBase) + "#a,#b,#c{width:100px} #a{text-align:center} #b{text-align:right} #c{direction:rtl}"
                           " #d{width:200px;text-indent:10%} #e{white-space:pre}");
  Context cx(p);
  Laid l = lay(cx);
  EXPECT_EQ(l.at(p.el("#s")).x, px(30));
  EXPECT_EQ(l.at(p.el("#t")).x, px(60));
  EXPECT_EQ(l.at(p.el("#u")).x, px(60));
  EXPECT_EQ(l.at(p.el("#v")).x, px(20));
  EXPECT_EQ(l.at(p.el("#x")).x, px(60));
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#y")).x, 0);
  EXPECT_EQ(l.at(p.el("#z")).x, px(40));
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
  Laid l = lay(cx);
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
  Laid l = lay(cx);
  EXPECT_EQ(l.at(p.el("#s")).x, px(80));
  EXPECT_EQ(l.at(p.el("#t")).x, 0);
}

// ---- refusals ----

TEST(Refusals, InlineContentIsRefusedByName) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature; // the first refusal, "feature (step)"
  } cases[] = {
      {"<div>X</div>", "", nullptr},
      {"<div><span id=a>X</span></div>", "#a{vertical-align:top}", "vertical-align: top, center or bottom (the line-relative values) (3.3b)"},
      {"<div><span id=a>X</span></div>", "#a{display:inline-block}", "display: inline-block (3.3b)"},
      {"<div><span id=a>X</span></div>", "#a{writing-mode:vertical-rl}",
          "display: inline with a writing mode other than its parent's (an inline-block) (3.3b)"},
      {"<div><span id=a>X</span></div>", "#a{unicode-bidi:isolate}", "unicode-bidi (3)"},
      {"<div id=a>X</div>", "#a{unicode-bidi:plaintext}", "unicode-bidi (3)"},
      {"<div id=a>X</div>", "#a{writing-mode:vertical-rl;height:9px}", "inline layout in a vertical writing mode (3.3)"},
      {"<div><span id=a>X</span></div>", "#a{white-space:pre}", "white-space: an inline box's other than its block container's (1b)"},
      {"<div><span id=a>X<span id=b>Y</span></span></div>", "#b{font-size:30px}",
          "an inline box in another of a different font, line-height or vertical-align (1b)"},
      {"<div><span id=a>X<b>Y</b></span></div>", "", nullptr}, // bold Ahem: the same metrics
      {"<div><span id=a> <span>X</span></span></div>", "#a{padding-left:3px}",
          "an inline box with margin, border or padding at text that is all collapsible white space (1b)"},
      {"<div id=a>X</div>", "#a{letter-spacing:10%;word-spacing:calc(1px + 5%)}", nullptr}, // of the font size
      {"<div id=a>X</div>", "#a{font-size:0}", "font-size: zero (1b)"},
      {"<div id=a>X</div>", "#a{white-space-collapse:discard}", "white-space: a combination layout-inline cannot take (1b)"},
      {"<div id=a>X</div>", "#a{white-space:break-spaces;text-wrap-mode:nowrap}",
          "white-space: a combination layout-inline cannot take (1b)"},
      {"<div><span id=a>X</span></div>", "#a{vertical-align:text-top 5px}",
          "vertical-align: an alignment baseline with a shift (1b)"},
      {"<div id=a>X</div>", "#a{text-align:'.'}", "text-align: a string (character alignment in a table column) (7)"},
      {"<div id=a>X</div>", "#a{text-align:justify-all}", nullptr},
      {"<div id=a>X</div>", "#a{text-transform:uppercase}", "text-transform (3)"},
      {"<div id=a>X</div>", "#a::first-line{color:red}", nullptr},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kBase) + k.sheet);
    Context cx(p, false);
    Laid l = lay(cx);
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
    Laid l = lay(cx);
    ASSERT_FALSE(cx.refused.features.empty());
    EXPECT_EQ(cx.refused.features[0], "inline content (no fonts given) (-)");
    EXPECT_EQ(l.at(p.el("#b")).y, 0);
  }
  {
    // Only the family Ahem matches; the page's is the user-agent sheet's serif.
    Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(false));
    Laid l = lay(cx);
    ASSERT_FALSE(cx.refused.features.empty());
    EXPECT_EQ(cx.refused.features[0], "font-family: no face matches (-)");
    EXPECT_EQ(l.at(p.el("#b")).y, 0);
  }
  {
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, nullptr);
    GLAY_Error e{};
    lay(cx, viewport(), GLAY_ERR_UNSUPPORTED, &e);
    EXPECT_STREQ(e.field, "inline content (no fonts given)");
  }
}

// Quirks mode and limited-quirks mode change line boxes (the Quirks Mode Standard's line height quirks, 3.3e): inline
// content is refused in both, by name, and the blocks around it still lay out; a page with none is not refused.
TEST(Refusals, QuirksModeInlineContent) {
  const char * const want = "inline content in quirks or limited-quirks mode (the line height quirks) (3.3e)";
  for (GLAY_DocumentMode mode : {GLAY_DOCUMENT_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS}) {
    bool quirks = mode == GLAY_DOCUMENT_QUIRKS;
    Page p("<div id=a>X</div><div id=b></div>", std::string(kBase) + "#b{height:1px}", quirks);
    Context cx(p, false, mode);
    Laid l = lay(cx);
    EXPECT_EQ(cx.refused.features, (std::vector<std::string>{want})) << mode;
    EXPECT_EQ(cx.refused.nodes, (std::vector<const void *>{p.el("#a")})) << mode;
    EXPECT_EQ(l.at(p.el("#b")).h, px(1)) << mode;
    Page none("<div id=a> </div><div id=b></div>", std::string(kBase) + "#b{height:1px}", quirks);
    Context cn(none, true, mode);
    lay(cn);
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

// ---- the cache ----

// An edit of text, and a restyle of an inline box or of its block container, give what a layout from scratch gives.
TEST(Cache, TextAndInlineEditsEqualScratch) {
  Page live("<div id=a>XX <span id=s>YY</span> ZZ</div><div id=b>Q</div>",
      std::string(kBase) + "#a{width:100px} .p{padding:0 9px} .c{text-align:center} .f{font-size:10px}"
                           " .u{unicode-bidi:bidi-override}");
  Context inc(live, false);
  lay(inc);
  struct Edit {
    const char * selector;
    const char * cls;   // nullptr: a text edit of the selector's first child
    const char * text;
  } edits[] = {
      {"#s", "p", nullptr}, {"#a", "c", nullptr}, {"#a", nullptr, "XX XX XX XX"}, {"#s", "f", nullptr},
      {"#b", "f", nullptr}, {"#a", "", nullptr},  {"#s", nullptr, "Y Y Y Y Y Y Y"}, {"#b", nullptr, " "},
      // A refusal of the container found when its inline content is met: a restyle in place would not meet it.
      {"#a", "u", nullptr}, {"#a", "", nullptr},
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
    size_t before = inc.refused.features.size(); // every layout reports all of its refusals
    Laid got = lay(inc);
    Context scratch(live, false);
    Laid want = lay(scratch);
    EXPECT_EQ(std::vector<std::string>(inc.refused.features.begin() + before, inc.refused.features.end()),
        scratch.refused.features) << ed.selector << " " << (ed.cls ? ed.cls : ed.text);
    if (ed.cls && std::strcmp(ed.cls, "u") == 0) {
      EXPECT_EQ(scratch.refused.features, (std::vector<std::string>{"unicode-bidi (3)"}));
    }
    for (const char * sel : {"#a", "#s", "#b"}) {
      EXPECT_EQ(got.at(live.el(sel)), want.at(live.el(sel))) << ed.selector << " " << (ed.cls ? ed.cls : ed.text) << " " << sel;
    }
    EXPECT_EQ(got.lines[live.el("#a")], want.lines[live.el("#a")]);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
