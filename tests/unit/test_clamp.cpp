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

// Line clamping (design.md §12, "Line clamping"): CSS Overflow 4's `continue`, `max-lines` and `block-ellipsis`, the legacy
// `-webkit-line-clamp`, and what layout refuses of `text-overflow`. Text is set in Ahem at 10px with a 10px line height,
// every glyph a 10px square, so every expected length is worked by hand from the spec's text. Where no pinned browser
// lays a case out as the spec says (the scrollable overflow of suppressed content, the ellipsis's style under a
// ::first-line), these tests are the only check.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <cstdint>
#include <string>
#include <vector>

namespace {

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  const GLAY_Fragment * find(const void * node) const {
    return walk(glay_layout_result_fragment(result), node);
  }
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node)) {
        return r;
      }
    }
    return nullptr;
  }
};

void lay(Context & cx, Laid & out) {
  GLAY_Environment e = viewport();
  GLAY_Error err{};
  GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

double H(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).block_size) : -1;
}

// The line fragments of a block container's fragment (children with no box), and whether each is suppressed.
struct Lines {
  std::vector<const GLAY_Fragment *> f;
  std::vector<bool> suppressed;
};

Lines lines_of(const GLAY_Fragment * box) {
  Lines out;
  for (size_t i = 0; box && i < glay_fragment_child_count(box); i++) {
    if (!glay_fragment_box(glay_fragment_child(box, i))) {
      out.f.push_back(glay_fragment_child(box, i));
      out.suppressed.push_back(glay_fragment_child_suppressed(box, i));
    }
  }
  return out;
}

// Where a line's block overflow ellipsis lies along it, px: {start, length}; {-1, -1} with none.
struct Span {
  double start, length;
};

Span ellipsis_of(const GLAY_Fragment * line, std::string * text = nullptr) {
  const char * t = nullptr;
  size_t n = 0;
  double shift = 0;
  const GLAYINLINE_Line * e = glay__inline_fragment_ellipsis(line, &t, &n, &shift);
  if (!e) {
    return Span{-1, -1};
  }
  if (text) {
    text->assign(t, n);
  }
  return Span{shift + e->offset, e->extent};
}

// The far edge of a line's content (its runs that do not hang), px.
double content_end(const GLAY_Fragment * line) {
  const GLAYINLINE_Line * l = glay__inline_fragment_line(line, nullptr, nullptr);
  double end = 0;
  for (size_t k = 0; l && k < l->run_count; k++) {
    if (!l->runs[k].hanging && l->runs[k].pos + l->runs[k].advance > end) {
      end = l->runs[k].pos + l->runs[k].advance;
    }
  }
  return end;
}

const std::string kBase = "body{margin:0;font:10px/10px Ahem} p{margin:0}";

} // namespace

// ---- the line-based clamp point ----

// `line-clamp: 2` is `max-lines: 2; block-ellipsis: ellipsis; continue: collapse`: the clamp point is "the first clamp
// opportunity after its 2nd descendant in-flow line box", between the second and third lines. The later lines are laid
// out and visually suppressed, and the automatic block size does not take them into account: two lines, 20px. The
// ellipsis goes on the second line, after its content: "bbbb" is 40px and the ellipsis 10px, which fits in 50px.
TEST(Clamp, LineBasedClampPointSuppressesTheLinesAfter) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div>", kBase + "#a{width:50px;line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  ASSERT_NE(a, nullptr);
  EXPECT_DOUBLE_EQ(H(a), 20);
  Lines ls = lines_of(a);
  ASSERT_EQ(ls.f.size(), 4u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, false, true, true}));
  std::string text;
  Span e = ellipsis_of(ls.f[1], &text);
  EXPECT_EQ(text, "\xE2\x80\xA6");
  EXPECT_DOUBLE_EQ(e.start, 40);
  EXPECT_DOUBLE_EQ(e.length, 10);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, -1);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[2]).start, -1);
  // The last baseline is the last line's that is not suppressed (Ahem's ascent is 0.8em).
  GLAY_Baselines b = glay_fragment_baselines(a);
  ASSERT_TRUE(b.has_last);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(b.last), 18);
  // Its scrollable overflow does not take the suppressed lines into account either.
  EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_overflow(a).size.block_size), 20);
}

// "The user agent makes room as necessary of the block overflow ellipsis by displacing content from the end of the line
// as if wrapping, until the last soft wrap opportunity that would still allow the entire block overflow ellipsis to
// fit": "cc dd" fills the 50px line, so "dd" goes, and the ellipsis follows "cc" (the space after it hangs, and goes).
TEST(Clamp, EllipsisDisplacesContentToTheLastSoftWrapOpportunity) {
  Page p("<div id=a>aa bb cc dd ee</div>", kBase + "#a{width:50px;line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines ls = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(ls.f.size(), 3u);
  EXPECT_DOUBLE_EQ(content_end(ls.f[1]), 20);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[1]).start, 20);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
}

// "For this purpose, soft wrap opportunities added by 'overflow-wrap' are ignored": "aaaaa" fills the line and has no
// soft wrap opportunity but overflow-wrap's, so the whole content would be displaced and the line hold a strut alone,
// which layout-inline does not lay out: refused, and the line is left as it was laid.
TEST(Clamp, EllipsisDisplacingTheWholeLineIsRefused) {
  Page p("<div id=a>aaaaa bbbbb ccccc</div>", kBase + "#a{width:50px;line-clamp:2;overflow-wrap:anywhere}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 1u);
  EXPECT_EQ(cx.refused.features[0], "block-ellipsis displacing the whole content of its line (a line of a strut alone) (1b)");
  EXPECT_EQ(cx.refused.nodes[0], p.el("#a"));
  Lines ls = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(ls.f.size(), 3u);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[1]).start, -1);
  EXPECT_DOUBLE_EQ(content_end(ls.f[1]), 50);
  // The strict form fails on it, naming it.
  Context strict(p);
  GLAY_Environment e = viewport();
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error err{};
  EXPECT_EQ(glay_context_layout(strict.c, &e, &res, &err), GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(err.field, "block-ellipsis displacing the whole content of its line (a line of a strut alone)");
  EXPECT_EQ(res, nullptr);
}

// With exactly N lines and nothing after them there is no clamp opportunity after the Nth, "so there cannot be a clamp
// point": nothing is suppressed and no ellipsis is shown.
TEST(Clamp, ExactlyNLinesHaveNoClampPoint) {
  Page p("<div id=a>aaaa bbbb</div>", kBase + "#a{width:50px;line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines ls = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(ls.f.size(), 2u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, false}));
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[1]).start, -1);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
}

// ---- counting through the block formatting context ----

// The lines are counted through nested blocks ("descendant in-flow line boxes"): "a" is the first, "b" the second, and
// the clamp point is between "b" and "c" inside the second paragraph, whose own automatic block size ends there; the
// third paragraph follows the clamp point and is suppressed.
TEST(Clamp, CountsLinesThroughNestedBlocks) {
  Page p("<div id=a><p id=p1>a</p><p id=p2>b<br>c</p><p id=p3>d</p></div>", kBase + "#a{line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 20);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#p2"))), 10);
  ASSERT_EQ(glay_fragment_child_count(a), 3u);
  EXPECT_FALSE(glay_fragment_child_suppressed(a, 0));
  EXPECT_FALSE(glay_fragment_child_suppressed(a, 1));
  EXPECT_TRUE(glay_fragment_child_suppressed(a, 2));
  Lines ls = lines_of(l.find(p.el("#p2")));
  ASSERT_EQ(ls.f.size(), 2u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, true}));
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, 10);
}

// A clamp point between two in-flow siblings: the ellipsis goes on the last line before it ("Ignoring ... element
// closing boundaries"), and the automatic block size ends at the border box of the box before it, without its block-end
// margin (both pinned browsers).
TEST(Clamp, ClampPointBetweenSiblingsEndsAtTheBorderBoxBefore) {
  Page p("<div id=a><p>a</p><p id=p2>b</p><p id=p3>c</p></div>", kBase + "#a{line-clamp:2} #p2{margin-bottom:5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 20);
  ASSERT_EQ(glay_fragment_child_count(a), 3u);
  EXPECT_TRUE(glay_fragment_child_suppressed(a, 2));
  Lines ls = lines_of(l.find(p.el("#p2")));
  ASSERT_EQ(ls.f.size(), 1u);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, 10);
}

// "Independent formatting contexts are skipped": a flow root's lines are not counted and get no ellipsis; "c" is the
// first line, and the clamp point is after it, before "d".
TEST(Clamp, IndependentFormattingContextsAreSkipped) {
  Page p("<div id=a><div id=f style=\"display:flow-root\">x<br>y</div><p id=c>c</p><p>d</p></div>", kBase + "#a{line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 30);
  for (const GLAY_Fragment * f : lines_of(l.find(p.el("#f"))).f) {
    EXPECT_DOUBLE_EQ(ellipsis_of(f).start, -1);
  }
  EXPECT_DOUBLE_EQ(ellipsis_of(lines_of(l.find(p.el("#c"))).f[0]).start, 10);
}

// ---- the automatic clamp point ----

// `max-lines: auto` (the initial value) with `continue: collapse`: "the last clamp opportunity such that, for it and all
// previous clamp opportunities, the container's automatic block size ... is not greater than the block size the box would
// have if its automatic block size were infinite", here its max-height, 25px: after two lines (20px); after three is 30px.
TEST(Clamp, AutoClampPointFitsTheMaxHeight) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div>", kBase + "#a{width:50px;continue:collapse;max-height:25px;block-ellipsis:ellipsis}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 20);
  Lines ls = lines_of(a);
  ASSERT_EQ(ls.f.size(), 4u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, false, true, true}));
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[1]).start, 40);
}

// A definite height is the size it would have whatever its content: 35px holds three lines.
TEST(Clamp, AutoClampPointFitsADefiniteHeight) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div>", kBase + "#a{width:50px;continue:collapse;height:35px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 35);
  EXPECT_EQ(lines_of(a).suppressed, (std::vector<bool>{false, false, false, true}));
}

// Content that fits whole has no automatic clamp point; and with no max-height or height the size would be infinite, "then
// there is no auto clamp point".
TEST(Clamp, NoAutoClampPointWhenTheContentFitsOrTheSizeIsInfinite) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div><div id=b>aaaa bbbb cccc dddd</div>",
      kBase + "#a,#b{width:50px;continue:collapse} #a{max-height:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 40);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#b"))), 40);
  EXPECT_EQ(lines_of(l.find(p.el("#a"))).suppressed, (std::vector<bool>(4, false)));
}

// With both, "whichever comes earlier takes precedence": the automatic one, after one line (15px holds 10px, not 20).
TEST(Clamp, TheEarlierOfTheTwoClampPointsIsChosen) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div><div id=b>aaaa bbbb cccc dddd</div>",
      kBase + "#a,#b{width:50px;continue:collapse;max-lines:3 auto} #a{max-height:15px} #b{max-height:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#b"))), 30);
}

// A negative margin can pull content back, so a later opportunity can fit where an earlier one did not; "for it and all
// previous" stops at the first that does not. The automatic block size is 0 at the start, 20px after the first
// paragraph (its margin is not counted), 10px after "a", 15px after the empty one, and 25px in all: after the first
// paragraph nothing fits the 15px but the start, though the later two would.
TEST(Clamp, AutoClampPointStopsAtTheFirstOpportunityThatDoesNotFit) {
  Page p("<div id=a><p style=\"height:20px;margin-bottom:-20px\"></p><p>a</p><p style=\"height:5px\"></p><p>b</p></div>",
      kBase + "#a{continue:collapse;max-height:15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 0);
  ASSERT_EQ(glay_fragment_child_count(a), 4u);
  for (size_t i = 0; i < 4; i++) {
    EXPECT_TRUE(glay_fragment_child_suppressed(a, i)) << i;
  }
}

// margin-trim's block-end trimming in a line-clamp container is of the content before the clamp point: the automatic
// clamp point is between the empty #e and "b" (10px fits the 15px; 20px does not), so #e is the last thing before it,
// and its margins, collapsed with the paragraph's end, are trimmed: it sits at the paragraph's end.
TEST(Clamp, MarginTrimTrimsTheContentBeforeTheClampPoint) {
  Page p("<div id=a><p>a</p><div id=e></div><p>b</p></div>",
      kBase + "#a{continue:collapse;max-height:15px;margin-trim:block-end} #e{margin:3px 0}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 10);
  ASSERT_EQ(glay_fragment_child_count(a), 3u);
  EXPECT_FALSE(glay_fragment_child_suppressed(a, 1));
  EXPECT_TRUE(glay_fragment_child_suppressed(a, 2));
  EXPECT_EQ(glay_unit_to_px(glay_fragment_child_offset(a, 1).block_offset), 10);
}

// ---- the legacy form, discard, and what is refused ----

// `-webkit-line-clamp` clamps a vertical legacy box ("-webkit-legacy ... only takes effect if the specified value of the
// display property is -webkit-box or -webkit-inline-box and the value of the -webkit-box-orient property is vertical"),
// and nothing else.
TEST(Clamp, WebkitLineClampClampsOnlyAVerticalLegacyBox) {
  Page p("<div id=a>aaaa bbbb cccc</div><div id=b>aaaa bbbb cccc</div>",
      kBase + "#a,#b{width:50px;-webkit-line-clamp:2} #a{display:-webkit-box;-webkit-box-orient:vertical}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#b"))), 30);
}

// `continue: discard` makes a fragmentation container, which step 7 builds.
TEST(Clamp, DiscardIsRefusedForStep7) {
  Page p("<div id=a>a</div>", kBase + "#a{continue:discard}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 1u);
  EXPECT_EQ(cx.refused.features[0], "continue: discard (7)");
}

// "layout must first be computed as if 'text-wrap-style' were set to 'stable'. Then, after any excess content has been
// truncated ... the remaining content must be rebalanced": layout-inline's to build, refused where a clamp truncates the
// paragraph, and not where it does not reach it.
TEST(Clamp, BalanceInATruncatedParagraphIsRefused) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div><div id=b>aaaa bbbb</div>",
      kBase + "#a,#b{width:50px;line-clamp:2;text-wrap-style:balance}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 1u);
  EXPECT_EQ(cx.refused.features[0], "text-wrap-style: balance in a paragraph a line clamp truncates (1b)");
  EXPECT_EQ(cx.refused.nodes[0], p.el("#a"));
}

// ---- the block overflow ellipsis ----

// A <string> is the ellipsis, its forced line breaks collapsed "as defined for collapsible segment breaks": "x\A y"
// is "x y", 30px; "bb" is displaced to make room on the 50px line. The empty string is `no-ellipsis`.
TEST(Clamp, StringEllipsisCollapsesItsSegmentBreaks) {
  Page p("<div id=a>aa bb cc dd</div><div id=b>aa bb cc dd</div>",
      kBase + "#a,#b{width:50px;line-clamp:1} #a{block-ellipsis:'x\\A y'} #b{block-ellipsis:''}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  std::string text;
  Lines a = lines_of(l.find(p.el("#a")));
  Span e = ellipsis_of(a.f[0], &text);
  EXPECT_EQ(text, "x y");
  EXPECT_DOUBLE_EQ(e.length, 30);
  EXPECT_DOUBLE_EQ(e.start, 20);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 20);
  EXPECT_DOUBLE_EQ(ellipsis_of(lines_of(l.find(p.el("#b"))).f[0]).start, -1);
}

// "The block overflow ellipsis must not be included in ... the ::first-line pseudo-element": it is set in the root
// inline box's style, 10px, though the first line's is 20px.
TEST(Clamp, EllipsisIsNotInTheFirstLine) {
  Page p("<div id=a>aa bb cc dd</div>", kBase + "#a{width:100px;line-clamp:1} #a::first-line{font-size:20px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).length, 10);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, content_end(a.f[0]));
}

// In a right-to-left paragraph the ellipsis follows the content on its left ("with the same embedding level as the bidi
// paragraph").
TEST(Clamp, EllipsisFollowsRightToLeftContentOnTheLeft) {
  Page p("<div id=a>aaaa bbbb cccc</div>", kBase + "#a{width:50px;line-clamp:1;direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 3u);
  const GLAYINLINE_Line * line = glay__inline_fragment_line(a.f[0], nullptr, nullptr);
  ASSERT_NE(line, nullptr);
  double lo = 1e9;
  for (size_t k = 0; k < line->run_count; k++) {
    if (!line->runs[k].hanging && line->runs[k].pos < lo) {
      lo = line->runs[k].pos;
    }
  }
  Span e = ellipsis_of(a.f[0]);
  EXPECT_DOUBLE_EQ(lo, 10);
  EXPECT_DOUBLE_EQ(e.start, 0);
  EXPECT_DOUBLE_EQ(e.length, 10);
}

// "Text alignment and justification occurs after placement, and measures the inserted block overflow ellipsis together
// with the rest of the line's content": "a bb" and the ellipsis are 50px, centered in 100px from 25px. Neither pinned
// browser does this (both align the line without the ellipsis), so this test is the check.
TEST(Clamp, AlignmentMeasuresTheEllipsisWithTheLine) {
  Page p("<div id=a><span id=s>a</span> bb ccccccccc</div>", kBase + "#a{width:100px;line-clamp:1;text-align:center}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 65);
  const GLAY_Fragment * s = l.find(p.el("#s"));
  ASSERT_NE(s, nullptr);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_child_offset(a.f[0], 0).inline_offset), 25);
}

// The content the ellipsis displaces goes "as if wrapping": onto the next line, which follows the clamp point and is
// suppressed. "cc dd" fills the line; "dd" (in #s) is displaced, and its box is on the second line, at its start. Neither
// pinned browser moves it (both leave it in place under the ellipsis), so this test is the check.
TEST(Clamp, DisplacedContentWrapsOntoASuppressedLine) {
  Page p("<div id=a>cc <span id=s>dd</span> ee</div>", kBase + "#a{width:50px;line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 10);
  Lines ls = lines_of(a);
  ASSERT_EQ(ls.f.size(), 2u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, true}));
  EXPECT_DOUBLE_EQ(content_end(ls.f[0]), 20);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, 20);
  // #s is on the second line, from its start.
  bool on_second = false;
  for (size_t i = 0; i < glay_fragment_child_count(ls.f[1]); i++) {
    const GLAY_Box * b = glay_fragment_box(glay_fragment_child(ls.f[1], i));
    if (b && glay_box_node(b) == p.el("#s")) {
      on_second = true;
      EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_child_offset(ls.f[1], i).inline_offset), 0);
    }
  }
  EXPECT_TRUE(on_second);
  for (size_t i = 0; i < glay_fragment_child_count(ls.f[0]); i++) {
    const GLAY_Box * b = glay_fragment_box(glay_fragment_child(ls.f[0], i));
    EXPECT_FALSE(b && glay_box_node(b) == p.el("#s"));
  }
}

// Where the clamp point is the next opportunity after this paragraph, the ellipsis goes on its last line, and what it
// displaces is past the clamp point too: the paragraph ends at that line (10px), not at the displaced content's line.
TEST(Clamp, DisplacedContentBeforeABoundaryClampPointAddsNothing) {
  Page p("<div id=a><p id=p1>cc dd</p><p>ee</p></div>", kBase + "#a{width:50px;line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#p1"))), 10);
  Lines ls = lines_of(l.find(p.el("#p1")));
  ASSERT_EQ(ls.f.size(), 2u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, true}));
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, 20);
}

// What layout-inline does not lay the ellipsis out with is refused for it (1b), naming the case, and the line is left as
// it was laid: a <string> with white space at an end, which would collapse or hang with the line's own; punctuation that
// hangs at the line's end, which the ellipsis stops being at the end; a justified line whose slack would reach into or
// beside the ellipsis; the line of an initial letter; a line text-fit scales.
TEST(Clamp, EllipsisCasesLayoutInlineDoesNotLayOutAreRefused) {
  struct Case {
    const char * css;
    const char * feature;
  } cases[] = {
      {"#a{block-ellipsis:' x'}", "block-ellipsis: a <string> with white space at its start or end, or a preserved tab (1b)"},
      {"#a{hanging-punctuation:allow-end}", "block-ellipsis on a line whose hanging-punctuation hangs at its end (1b)"},
      {"#a{text-align:justify;text-justify:inter-character}", "block-ellipsis on a justified line with a justification opportunity in or beside the ellipsis (1b)"},
      {"#a::first-letter{initial-letter:2}", "block-ellipsis on the line of an initial letter (1b)"},
      {"#a{text-fit:grow per-line-all}", "block-ellipsis on a line text-fit scales (1b)"},
  };
  for (const Case & c : cases) {
    Page p("<div id=a>aa bb cc dd ee ff</div>", kBase + "#a{width:100px;line-clamp:1}" + c.css);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    ASSERT_GE(cx.refused.features.size(), 1u) << c.css;
    EXPECT_EQ(cx.refused.features.back(), c.feature) << c.css;
    Lines a = lines_of(l.find(p.el("#a")));
    ASSERT_GE(a.f.size(), 1u) << c.css;
    EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, -1) << c.css;
  }
}

// ---- text-overflow ----

// A line that overflows the end edge of a box that clips, under `ellipsis` there, is refused (layout-inline places the
// mark); `clip` only clips, and a box that does not clip, or a line that fits, has nothing to mark. Two values are the
// line-left and line-right edges: in a right-to-left line the end edge is the line-left one.
TEST(Clamp, TextOverflowMarkOnAnOverflowingLineIsRefused) {
  Page p("<div id=a>aaaaaaaa</div><div id=b>aaaaaaaa</div><div id=c>aaaaaaaa</div><div id=d>aa</div>"
         "<div id=e>aaaaaaaa</div><div id=f>aaaaaaaa</div><div id=g>aaaaaaaa</div><div id=h>aaaaaaaa</div>",
      kBase + "div{width:50px;white-space:nowrap;overflow:hidden} #a{text-overflow:ellipsis} #b{text-overflow:clip}"
              " #c{text-overflow:ellipsis;overflow:visible} #d{text-overflow:ellipsis} #e{text-overflow:ellipsis clip}"
              " #f{text-overflow:clip ellipsis} #g{direction:rtl;text-overflow:'x' clip}"
              " #h{text-overflow:'x' ellipsis}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 4u);
  EXPECT_EQ(cx.refused.features[0], "text-overflow: ellipsis on a line that overflows (1b)");
  EXPECT_EQ(cx.refused.nodes[0], p.el("#a"));
  EXPECT_EQ(cx.refused.nodes[1], p.el("#f"));
  EXPECT_EQ(cx.refused.features[2], "text-overflow: <string> on a line that overflows (1b)");
  EXPECT_EQ(cx.refused.nodes[2], p.el("#g"));
  // The edge the line overflows decides which mark is named: #h's end edge is `ellipsis`, its start edge a <string>.
  EXPECT_EQ(cx.refused.features[3], "text-overflow: ellipsis on a line that overflows (1b)");
  EXPECT_EQ(cx.refused.nodes[3], p.el("#h"));
}

// ---- the fragment interface ----

TEST(Clamp, SuppressingAChildPastTheEndIsInvalid) {
  GLAY_FragmentBuilder * b = nullptr;
  GMARK_CSS_Flow flow{};
  GLAY_Fragment * f = nullptr;
  GLAY_Error err{};
  ASSERT_EQ(glay_fragment_builder_create(nullptr, nullptr, &flow, &b, nullptr), GLAY_OK);
  EXPECT_EQ(glay_fragment_builder_suppress_child(b, 0, &err), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_builder_suppress_child(nullptr, 0, nullptr), GLAY_ERR_INVALID);
  ASSERT_EQ(glay_fragment_builder_finish(b, &f, nullptr), GLAY_OK);
  EXPECT_FALSE(glay_fragment_child_suppressed(f, 0));
  glay_fragment_unref(f);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
