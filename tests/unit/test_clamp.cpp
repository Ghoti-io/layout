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
// `-webkit-line-clamp`, and `text-overflow`. Text is set in Ahem at 10px with a 10px line height,
// every glyph a 10px square, so every expected length is worked by hand from the spec's text. Where no pinned browser
// lays a case out as the spec says (the scrollable overflow of suppressed content, the ellipsis's style under a
// ::first-line), these tests are the only check.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
#include <ghoti.io/layout/paint_text.h>
}

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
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
  size_t ms = 0, me = 0;
  const GLAYINLINE_Line * l = glay__inline_fragment_line(line, &t, nullptr);
  if (!l || !glay__inline_fragment_mark(line, &ms, &me)) {
    return Span{-1, -1};
  }
  if (text) {
    text->assign(t + ms, me - ms);
  }
  double lo = 1e300, hi = -1e300;
  for (size_t k = 0; k < l->run_count; k++) {
    if (l->runs[k].start >= ms && l->runs[k].end <= me) {
      lo = std::min(lo, l->runs[k].pos);
      hi = std::max(hi, l->runs[k].pos + l->runs[k].advance);
    }
  }
  return lo > hi ? Span{-1, -1} : Span{lo, hi - lo};
}

// The far edge of a line's content (its runs that do not hang, the block overflow ellipsis aside), px.
double content_end(const GLAY_Fragment * line) {
  const GLAYINLINE_Line * l = glay__inline_fragment_line(line, nullptr, nullptr);
  size_t ms = 0, me = 0;
  bool mark = glay__inline_fragment_mark(line, &ms, &me);
  double end = 0;
  for (size_t k = 0; l && k < l->run_count; k++) {
    if (mark && l->runs[k].start >= ms && l->runs[k].end <= me) {
      continue; // (the ellipsis, not the content it follows)
    }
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
// fit ..., applying [[css-text-4#white-space-rules]] including [[css-text-4#white-space-phase-2]] before insertion":
// "cc dd" fills the 50px line, so "dd" goes, and the ellipsis follows "cc" (phase 2 removes the space after it, which is
// at the end of the line before the ellipsis goes in). What it displaced is on the lines after it, suppressed.
TEST(Clamp, EllipsisDisplacesContentToTheLastSoftWrapOpportunity) {
  Page p("<div id=a>aa bb cc dd ee</div>", kBase + "#a{width:50px;line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines ls = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(ls.f.size(), 3u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, false, true}));
  EXPECT_DOUBLE_EQ(content_end(ls.f[1]), 20);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[1]).start, 20);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
}

// "For this purpose, soft wrap opportunities added by 'overflow-wrap' are ignored": "ddd" goes whole though part of it
// would fit. "However, if after displacing all the content down to the first such soft wrap opportunity on the line there
// is still not enough room ..., the user agent must behave as if there was a soft wrap opportunity around every remaining
// typographic character unit", whatever `text-wrap-mode` and `word-break` say, "including any punctuation character or
// preserved white spaces" and beside a no-break space, a word joiner and the like: 40px of the 50px line is kept.
TEST(Clamp, WhereNoOpportunityLeavesRoomForTheEllipsisAnyCharacterMayGo) {
  struct Case { const char * what, * html, * css; double kept; };
  for (const Case & c : {
           Case{"an opportunity leaves room", "aaaaa b ddd e", "overflow-wrap:anywhere", 10},
           Case{"a word", "aaaaa bbbbb ccccc", "", 40},
           Case{"a word that overflows", "aaaaa bbbbbbbb ccccc", "", 40},
           Case{"of overflow-wrap", "aaaaa bbbbb ccccc", "overflow-wrap:anywhere", 40},
           Case{"of keep-all", "aaaaa bbbbb ccccc", "word-break:keep-all", 40},
           Case{"nowrap", "aaaaa<br>b b b b b b<br>c", "white-space:nowrap", 30},
           Case{"pre, its spaces kept", "aaaaa\nb  b b b b\nc", "white-space:pre", 40},
           Case{"a no-break space", "aaaaa b&nbsp;b&nbsp;b c", "", 40},
           Case{"punctuation", "aaaaa bbb.,b c", "", 40},
           Case{"nowrap in part", "aaaaa <b style='white-space:nowrap'>b bb bb</b> c", "", 40},
           Case{"nothing fits", "aaaaa bbbbb ccccc", "width:15px", 0}}) {
    SCOPED_TRACE(c.what);
    Page p((std::string("<div id=a>") + c.html + "</div>").c_str(),
        kBase + "#a{width:50px;line-clamp:2;" + c.css + "} b{font-weight:400}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    Lines ls = lines_of(l.find(p.el("#a")));
    ASSERT_GE(ls.f.size(), 3u);
    EXPECT_FALSE(ls.suppressed[1]);
    EXPECT_TRUE(ls.suppressed[2]);
    EXPECT_DOUBLE_EQ(content_end(ls.f[1]), c.kept);
    EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[1]).start, c.kept);
  }
}

// "If this results in the entire contents of the line box being displaced, the line box is considered to contain a strut":
// not one letter fits beside the ellipsis in 15px, so the line holds the ellipsis alone with its strut (10px), and "bbbbb"
// is on the suppressed line after it.
TEST(Clamp, EllipsisDisplacingTheWholeLineStandsAlone) {
  Page p("<div id=a>aaaaa <span id=s>bbbbb</span> ccccc</div>", kBase + "#a{width:15px;line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 20);
  Lines ls = lines_of(a);
  ASSERT_GE(ls.f.size(), 3u);
  EXPECT_EQ(ls.suppressed[1], false);
  EXPECT_EQ(ls.suppressed[2], true);
  Span e = ellipsis_of(ls.f[1]);
  EXPECT_DOUBLE_EQ(e.start, 0);
  EXPECT_DOUBLE_EQ(e.length, 10);
  EXPECT_DOUBLE_EQ(content_end(ls.f[1]), 0);
  EXPECT_DOUBLE_EQ(H(ls.f[1]), 10);
  for (size_t i = 0; i < glay_fragment_child_count(ls.f[1]); i++) {
    const GLAY_Box * b = glay_fragment_box(glay_fragment_child(ls.f[1], i));
    EXPECT_FALSE(b && glay_box_node(b) == p.el("#s"));
  }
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

// What ends an inline box after a block that splits it makes no line, so nothing follows the block's last line; a word there does.
TEST(Clamp, TheEndOfAnInlineBoxThatABlockSplitsIsNoContentAfterTheLastLine) {
  for (const char * after : {" ", "x"}) {
    Page p(std::string("<div id=a><span> <div id=b>aaaa bbbb</div>") + after + "</span> </div>", kBase + "#a{width:50px;line-clamp:2}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    Lines ls = lines_of(l.find(p.el("#b")));
    ASSERT_EQ(ls.f.size(), 2u);
    EXPECT_EQ(ellipsis_of(ls.f[1]).start, *after == 'x' ? 40 : -1);
    EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
  }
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
  // The ellipsis goes before the forced break, which still ends its line: it displaces nothing.
  Lines ls = lines_of(l.find(p.el("#p2")));
  ASSERT_EQ(ls.f.size(), 2u);
  EXPECT_EQ(ls.suppressed, (std::vector<bool>{false, true}));
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, 10);
}

// A clamp point between two in-flow siblings: the ellipsis goes on the last line before it ("Ignoring ... element
// closing boundaries"), and the automatic block size "will not take into account any visually suppressed boxes": the box
// before the clamp point is not one, so its block-end margin counts as a last child's does (CSS 2 §10.6.7), 10 + 10 + 5px.
// The next box's block-start margin is suppressed with it, and collapses with nothing.
TEST(Clamp, ClampPointBetweenSiblingsCountsTheMarginOfTheBoxBefore) {
  Page p("<div id=a><p>a</p><p id=p2>b</p><p id=p3>c</p></div>",
      kBase + "#a{line-clamp:2} #p2{margin-bottom:5px} #p3{margin-top:8px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 25);
  ASSERT_EQ(glay_fragment_child_count(a), 3u);
  EXPECT_TRUE(glay_fragment_child_suppressed(a, 2));
  Lines ls = lines_of(l.find(p.el("#p2")));
  ASSERT_EQ(ls.f.size(), 1u);
  EXPECT_DOUBLE_EQ(ellipsis_of(ls.f[0]).start, 10);
}

// A negative margin of the box before the clamp point pulls the container's end back over it: 10 - 4px. Less than nothing is
// nothing.
TEST(Clamp, ClampPointBetweenSiblingsCountsANegativeMargin) {
  Page p("<div id=a><p class=m>a</p><p>b</p></div><div id=b><p class=n>a</p><p>b</p></div>",
      kBase + "#a,#b{line-clamp:1} .m{margin-bottom:-4px} .n{margin-bottom:-15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 6);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#b"))), 0);
}

// The clamp point between two children of a nested box: the first's block-end margin is that box's last child's, so it
// collapses with the box's own (§8.3.1), max(5, 8)px after its 10px, or with 2px of padding after it is inside, 10 + 5 + 2px, the
// box's own 8px following.
TEST(Clamp, ClampPointBetweenNestedSiblingsCollapsesTheMarginThroughTheirParent) {
  const char * o = "><p class=m>a</p><p>b</p></div><p>c</p></div>";
  Page p(std::string("<div id=a><div id=o") + o + "<div id=b><div id=q" + o,
      kBase + "#a,#b{line-clamp:1} .m{margin-bottom:5px} #o,#q{margin-bottom:8px} #q{padding-bottom:2px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#o"))), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 18);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#q"))), 17);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#b"))), 25);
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

// The same where not even one line fits: the clamp point is the container's start, and every line of it is suppressed.
TEST(Clamp, AutoClampPointAtTheStartSuppressesEveryLine) {
  Page p("<div id=a>aaaa bbbb cccc dddd</div>", kBase + "#a{width:50px;continue:collapse;max-height:5px}");
  Context cx(p);
  Laid o;
  ASSERT_NO_FATAL_FAILURE(lay(cx, o));
  EXPECT_EQ(lines_of(o.find(p.el("#a"))).suppressed, (std::vector<bool>{true, true, true, true}));
  EXPECT_EQ(H(o.find(p.el("#a"))), 0);
}

// (Not a clamp: the helpers are here.) `text-box-trim` of the last line moves a float that follows the last forced break,
// which white space keeps on a line that is none: 60px of lines less the 10px under half-leading, and the 5px float.
TEST(TextBoxTrim, AFloatAfterTheLastBreakMovesWithTheTrimmedEnd) {
  Page p("<div id=a>aaaa<br>bbbb<br> <div id=f></div> </div>",
      kBase + "#a{position:absolute;width:50px;line-height:30px;text-box-trim:trim-end;text-box-edge:text}#f{float:right;width:5px;height:5px}");
  Context cx(p);
  Laid o;
  ASSERT_NO_FATAL_FAILURE(lay(cx, o));
  EXPECT_DOUBLE_EQ(H(o.find(p.el("#a"))), 55);
}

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

// "Displacing content to make room for the block overflow ellipsis can cause the logical height of line box where it is
// inserted to shrink. This must not cause a reevaluation of the effects of the 'continue' property": the ellipsis on the
// second line displaces #s, whose 30px line height made that line 30px, and leaves it 10px; the block would then be 20px,
// within its 35px max-height, but it is measured as it was before, 40px, so the clamp point is after the first line.
TEST(Clamp, AutoClampPointIsMeasuredBeforeTheEllipsisShrinksItsLine) {
  Page p("<div id=a>aaaa bb <span id=s>c</span> dddd eeee</div>",
      kBase + "#a{width:40px;continue:collapse;max-height:35px;block-ellipsis:ellipsis} #s{line-height:30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  Lines ls = lines_of(a);
  ASSERT_GE(ls.f.size(), 3u);
  EXPECT_EQ(ls.suppressed[0], false);
  EXPECT_EQ(ls.suppressed[1], true);
  EXPECT_DOUBLE_EQ(H(a), 10);
  EXPECT_GE(ellipsis_of(ls.f[0]).start, 0);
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
// paragraph, 10px after "a", pulled back over it, 15px after the empty one, and 25px in all: after the first
// paragraph nothing fits the 15px but the start, though the later two would.
TEST(Clamp, AutoClampPointStopsAtTheFirstOpportunityThatDoesNotFit) {
  Page p("<div id=a><p style=\"height:20px\"></p><p style=\"margin-top:-20px\">a</p><p style=\"height:5px\"></p><p>b</p></div>",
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

// The search measures the margin before each opportunity: 15px after "a" and 30px after "b", over the 27px that the 25px of
// their border boxes would fit. #b's negative margin counts the other way: its 20px box, 8px of it pulled back, fits 15px.
TEST(Clamp, AutoClampPointMeasuresTheMarginBeforeIt) {
  Page p("<div id=a><p>a</p><p>b</p><p>c</p></div><div id=b><p style=\"height:20px;margin-bottom:-8px\"></p><p>a</p></div>",
      kBase + "#a,#b{continue:collapse} #a{max-height:27px} #a p{margin-bottom:5px} #b{max-height:15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 15);
  ASSERT_EQ(glay_fragment_child_count(a), 3u);
  EXPECT_FALSE(glay_fragment_child_suppressed(a, 0));
  EXPECT_TRUE(glay_fragment_child_suppressed(a, 1));
  const GLAY_Fragment * b = l.find(p.el("#b"));
  EXPECT_DOUBLE_EQ(H(b), 12);
  ASSERT_EQ(glay_fragment_child_count(b), 2u);
  EXPECT_FALSE(glay_fragment_child_suppressed(b, 0));
  EXPECT_TRUE(glay_fragment_child_suppressed(b, 1));
}

// An empty box before the clamp point in a nested one: its margins collapse through it and through the nested box, which holds
// nothing else that is not suppressed, and end the content, 10 + 4px in 15px.
TEST(Clamp, AutoClampPointAfterANestedBoxThatCollapsesThrough) {
  Page p("<div id=a><p>a</p><div id=o><div style=\"margin:4px 0\"></div><p>b</p></div></div>",
      kBase + "#a{continue:collapse;max-height:15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 14);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#o"))), 0);
  EXPECT_FALSE(glay_fragment_child_suppressed(l.find(p.el("#a")), 1));
}

// A max-height that cuts a nested box drops its last child's margin, so the size can shrink from one opportunity to a later:
// 70px between #o's children (50 and the 20px margin of the first), 50px after #o. In 60px "it and all previous" leaves the start.
TEST(Clamp, AutoClampPointWhereAMaxHeightDropsAMargin) {
  Page p("<div id=a><div id=o><p style=\"height:50px;margin-bottom:20px\"></p><p style=\"height:10px\"></p></div>"
         "<p style=\"height:20px\"></p><p style=\"height:5px\"></p></div>",
      kBase + "#a{continue:collapse;max-height:60px} #o{max-height:50px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_DOUBLE_EQ(H(a), 0);
  EXPECT_TRUE(glay_fragment_child_suppressed(a, 0));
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

// CSS Overflow 5: `continue` applies to block, flex and grid containers. An inline box and a table's rows have nothing
// to refuse.
TEST(Clamp, PaginateIsRefusedByName) {
  const std::string body = "<div id=a>a<span id=s>b</span></div>";
  const auto refused = [&](const std::string & css) {
    Page p(body, kBase + css);
    Context cx(p, false);
    Laid l;
    lay(cx, l);
    std::string all;
    for (const std::string & f : cx.refused.features) {
      all += f + ";";
    }
    return all;
  };
  const std::string of = "continue:paginate", want = "continue: paginate (7.Z1);";
  for (const char * display : {"block", "flex", "grid", "flow-root", "table-cell"}) {
    EXPECT_EQ(refused("#a{display:" + std::string(display) + ";" + of + "}"), want) << display;
  }
  EXPECT_EQ(refused("#s{display:inline-block;" + of + "}"), want);
  EXPECT_EQ(refused("#s{" + of + "}"), "");
  EXPECT_EQ(refused("#a{display:table-row;" + of + "}"), "");
  EXPECT_EQ(refused("#a{continue:overflow}"), "");
}

// "layout must first be computed as if 'text-wrap-style' were set to 'stable'. Then, after any excess content has been
// truncated and after any necessary block overflow ellipsis has been inserted, the remaining content must be
// rebalanced": stable, "aaaa bbbb" fills the 100px first line and "cc" and the ellipsis are alone on the second (the
// control, #b); what is kept, rebalanced with the ellipsis in, is "aaaa" and "bbbb cc" and the ellipsis. With no
// ellipsis (`block-ellipsis: no-ellipsis`, or an empty string) what is kept is rebalanced too: "aaaa" and "bbbb cc".
TEST(Clamp, BalanceRebalancesWhatTheClampKeeps) {
  Page p("<div id=a>aaaa bbbb cc dddddddd</div><div id=b>aaaa bbbb cc dddddddd</div>",
      kBase + "#a,#b{width:100px;line-clamp:2} #a{text-wrap-style:balance}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 40);
  EXPECT_DOUBLE_EQ(content_end(a.f[1]), 70);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[1]).start, 70);
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_GE(b.f.size(), 2u);
  EXPECT_DOUBLE_EQ(content_end(b.f[0]), 90);
  EXPECT_DOUBLE_EQ(ellipsis_of(b.f[1]).start, 20);

  for (const char * ellipsis : {"no-ellipsis", "''"}) {
    Page q("<div id=a>aaaa bbbb cc dddddddd</div><div id=b>aaaa bbbb cc dddddddd</div><div id=c>aaaa bbbb cc</div>",
        kBase + "#a,#b,#c{width:100px;line-clamp:2;block-ellipsis:" + ellipsis + "} #a,#c{text-wrap-style:balance}");
    Context cq(q);
    Laid lq;
    ASSERT_NO_FATAL_FAILURE(lay(cq, lq));
    Lines qa = lines_of(lq.find(q.el("#a")));
    ASSERT_GE(qa.f.size(), 2u);
    EXPECT_DOUBLE_EQ(content_end(qa.f[0]), 40) << ellipsis;
    EXPECT_DOUBLE_EQ(content_end(qa.f[1]), 70) << ellipsis;
    Lines qb = lines_of(lq.find(q.el("#b")));
    EXPECT_DOUBLE_EQ(content_end(qb.f[0]), 90) << ellipsis;
    EXPECT_DOUBLE_EQ(content_end(qb.f[1]), 20) << ellipsis;
    // The clamp does not reach it: balanced over its own two lines.
    Lines qc = lines_of(lq.find(q.el("#c")));
    EXPECT_DOUBLE_EQ(content_end(qc.f[0]), 40) << ellipsis;
  }
  // What is rebalanced is what the clamp keeps, not the whole text, which at more than ten lines is not balanced.
  std::string rest = "aaaa bbbb cc";
  for (int i = 0; i < 12; i++) rest += " dddddddd";
  Page k("<div id=a>" + rest + "</div>",
      kBase + "#a{width:100px;line-clamp:2;block-ellipsis:no-ellipsis;text-wrap-style:balance}");
  Context ck(k);
  Laid lk;
  ASSERT_NO_FATAL_FAILURE(lay(ck, lk));
  Lines ka = lines_of(lk.find(k.el("#a")));
  ASSERT_GE(ka.f.size(), 2u);
  EXPECT_DOUBLE_EQ(content_end(ka.f[0]), 40);
  EXPECT_DOUBLE_EQ(content_end(ka.f[1]), 70);
  // On a first line of its own, which is one line as it is.
  Page f("<div id=a>aaaa bbbb cc dddddddd</div>",
      kBase + "#a{width:100px;line-clamp:1;block-ellipsis:no-ellipsis;text-wrap-style:balance} #a::first-line{color:red}");
  Context cf(f);
  Laid lf;
  ASSERT_NO_FATAL_FAILURE(lay(cf, lf));
  EXPECT_DOUBLE_EQ(content_end(lines_of(lf.find(f.el("#a"))).f[0]), 90);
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

// The ellipsis is "assigned line-height: 0": set in the block's style, whose 40px line height is not the first line's
// 10px, it adds nothing to the line's height.
TEST(Clamp, EllipsisHasNoLineHeight) {
  Page p("<div id=a>aa bb cc dd</div>", kBase + "#a{width:100px;line-clamp:1;line-height:40px} #a::first-line{line-height:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).length, 10);
  EXPECT_DOUBLE_EQ(H(a.f[0]), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 10);
}

// On the first line, after the forced break that ends it: the ordinary paragraph goes on after the break, which the
// ellipsis's box took in, so the next line is "cc dd" and there is no empty line between.
TEST(Clamp, FirstLineEllipsisBeforeAForcedBreak) {
  Page p("<div id=a>aa bb<br>cc dd</div>", kBase + "#a{width:120px;line-clamp:1} #a::first-line{font-size:20px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 2u);
  EXPECT_EQ(a.suppressed[1], true);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 100);
  EXPECT_DOUBLE_EQ(content_end(a.f[1]), 50);
}

// "For bidi purposes, the block overflow ellipsis must be treated as an anonymous inline with unicode-bidi: isolate, with
// the same embedding level as the bidi paragraph": at that level it ends the line's text in the paragraph's direction,
// whatever is on either side of it ("It should neither get itself reordered away from the end of the line", as Web
// Platform Tests' block-ellipsis-bidi-004 says): in a right-to-left paragraph, on the left of "aaaa".
TEST(Clamp, EllipsisInARightToLeftParagraphIsOnTheLeftOfALeftToRightWord) {
  Page p("<div id=a>aaaa bbbb cccc</div>", kBase + "#a{width:50px;line-clamp:1;direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  Span e = ellipsis_of(a.f[0]);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 50);
  EXPECT_DOUBLE_EQ(e.start, 0);
  EXPECT_DOUBLE_EQ(e.length, 10);
}

// And in a left-to-right paragraph on the right of the Hebrew before it, though Hebrew it displaced follows it: "aa " (30px),
// the Hebrew (20px), "x".
TEST(Clamp, EllipsisBetweenRightToLeftWordsEndsALeftToRightLine) {
  Page p("<div id=a>aa \u05d0\u05d1 <span style=\"display:inline-block;width:300px\"></span>\u05d2\u05d3</div>",
      kBase + "#a{width:200px;line-clamp:1;block-ellipsis:'x'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  Span e = ellipsis_of(a.f[0]);
  EXPECT_DOUBLE_EQ(e.start, 50);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 50);
}

// Where UAX #9 orders the isolate apart from the text before it, the isolate resolving to the paragraph's direction
// and not that text's: here the forced break after the ellipsis ends the bidi paragraph, so "1" after Hebrew in a
// left-to-right paragraph goes on the Hebrew's right, after "aa " (30px) and the Hebrew (20px).
TEST(Clamp, EllipsisOrderedApartFromTheTextBeforeIt) {
  Page p("<div id=a>aa \u05d0\u05d1<br>cc</div>", kBase + "#a{width:200px;line-clamp:1;block-ellipsis:'1'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 50);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 50);
}

// css-overflow-4: a line all of whose content the block ellipsis displaced "is considered to contain a strut styled
// according to the root inline box. However, it does not have struts corresponding to any other open inline boxes": the
// first line is the ellipsis before a forced break inside a span of three times the size.
TEST(Clamp, ALineTheEllipsisHasAloneHasTheRootStrutOnly) {
  Page p("<div id=a><span style=\"font-size:30px;line-height:30px\"><br>bbbb</span></div>", kBase + "#a{width:100px;line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(H(a.f[0]), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 10);
}

// The ellipsis's isolate "inherits 'direction' from the bidi paragraph", which `unicode-bidi: plaintext` gives each
// paragraph from its text: after Hebrew in a left-to-right block, "x." is right-to-left, its period on the left.
TEST(Clamp, EllipsisTakesTheBidiParagraphsDirection) {
  Page p("<div id=a>\u05d0\u05d1<br>cc</div>", kBase + "#a{width:200px;unicode-bidi:plaintext;line-clamp:1 'x.'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  const char * text = nullptr;
  size_t ms = 0, me = 0;
  const GLAYINLINE_Line * line = glay__inline_fragment_line(a.f[0], &text, nullptr);
  ASSERT_NE(line, nullptr);
  ASSERT_TRUE(glay__inline_fragment_mark(a.f[0], &ms, &me));
  double x = -1, period = -1;
  for (size_t k = 0; k < line->run_count; k++) {
    if (line->runs[k].start == ms) x = line->runs[k].pos;
    if (line->runs[k].start == ms + 1) period = line->runs[k].pos;
  }
  ASSERT_GE(x, 0);
  ASSERT_GE(period, 0);
  EXPECT_LT(period, x);
}

// The room the ellipsis needs counts what ends the line with it: the end padding a box repeats on every fragment
// (`box-decoration-break: clone`) takes 20px of the 60, so "bb" goes though "aa bb" and the ellipsis alone would fit:
// "aa", its padding, then the ellipsis.
TEST(Clamp, EllipsisCutCountsAClonedBoxsEndPadding) {
  Page p("<div id=a><span style=\"box-decoration-break:clone;padding-right:20px\">aa bb<br>cc</span></div>",
      kBase + "#a{width:60px;line-clamp:1;white-space:nowrap}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 40);
}

// The ellipsis is "subject to" `hanging-punctuation`, and its line is the last one shown, so under `last` a closing
// quote at its end hangs: aligned right, the ellipsis starts further right by the quote.
TEST(Clamp, ClosingQuoteOfTheEllipsisHangsAsOnTheLastLine) {
  double start[2] = {0, 0};
  for (int hang = 0; hang < 2; hang++) {
    Page p("<div id=a>aa<br>bb</div>", kBase + "#a{width:100px;text-align:right;line-clamp:1 'x\u201d';hanging-punctuation:"
        + (hang ? "last" : "none") + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    Lines a = lines_of(l.find(p.el("#a")));
    ASSERT_GE(a.f.size(), 2u);
    start[hang] = ellipsis_of(a.f[0]).start;
  }
  EXPECT_GT(start[1], start[0]);
}

// What the lines were broken to fit does not overflow them: ten characters of a fractional advance in a box of their exact width are
// within a 64th of a pixel of the box layout floors it to, and `text-overflow` marks nothing.
TEST(Clamp, TextThatFitsItsLineByAFractionIsNotTextOverflow) {
  Page p("<div id=a>0123456789</div>",
      kBase + "#a{font:12.041015625px/12px Ahem;width:120.41015625px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 1u);
  GLAY_TextOverflow o = {};
  EXPECT_FALSE(glay_text_overflow(a.f[0], &o) && o.high.marked);
}

// `text-wrap: balance` balances lines of differing heights too: greedy lines of 90, 70 and 20px here, three of 60px
// balanced, though "4" then brings its height to the second line.
TEST(Clamp, BalanceMovesATallerBoxToAnotherLine) {
  Page p("<div id=a>1 2 <span>3</span> <span>4</span> 5 6 7 8 <span>9</span></div>",
      kBase + "#a{width:91px;text-wrap:balance} span{font-size:20px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 3u);
  for (const GLAY_Fragment * line : a.f) {
    EXPECT_DOUBLE_EQ(content_end(line), 60);
  }
}

// What a clamp keeps is rebalanced "after any necessary block overflow ellipsis has been inserted", and where that
// makes it too tall for an automatic clamp point, the point is an earlier one: greedy, "1 2 3 4" and "5 6" fill three
// line heights (#b, not balanced); balanced, "4" makes the second line too tall, and only "1 2 3" and the ellipsis stay.
// #c is the same with the balanced text in a block inside the clamped one, after a line of its own.
TEST(Clamp, BalancingWhatAnAutoClampKeepsMovesTheClampPoint) {
  const std::string text = "1 2 <span>3</span> <span>4</span> 5 6 <span>999</span>";
  Page p("<div id=a>" + text + "</div><div id=b>" + text + "</div><div id=c>0<div id=d>" + text + "</div></div>",
      kBase + "#a,#b,#c{width:91px;line-clamp:auto;max-height:30px} #c{max-height:40px} #a,#d{text-wrap:balance} "
      "span{font-size:20px;line-height:20px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 1u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 60);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_size(l.find(p.el("#a"))).block_size), 20);
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_GE(b.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(b.f[1]).start, 30);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_size(l.find(p.el("#b"))).block_size), 30);
  Lines d = lines_of(l.find(p.el("#d")));
  ASSERT_GE(d.f.size(), 1u);
  EXPECT_DOUBLE_EQ(ellipsis_of(d.f[0]).start, 60);
  EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_size(l.find(p.el("#c"))).block_size), 30);
}

// A `textarea` keeps its own lines: `line-clamp` on it clamps nothing, in both pinned browsers.
TEST(Clamp, ATextareaIsNoLineClampContainer) {
  Page p("<textarea id=t>aa\nbb\ncc</textarea>",
      kBase + "#t{display:block;width:100px;margin:0;padding:0;border:0;font:10px/10px Ahem;white-space:pre-wrap;line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * t = l.find(p.el("#t"));
  ASSERT_NE(t, nullptr);
  EXPECT_DOUBLE_EQ(H(t), 30);
}

// A `textarea` keeps its white space under every `white-space-collapse`, as in both pinned browsers; `break-spaces` keeps
// its own effect, which is that a space at a line's end takes room and wraps.
TEST(Clamp, ATextareaKeepsItsWhiteSpaceUnderAnyCollapse) {
  const std::string area = "#t{display:block;width:60px;margin:0;padding:0;border:0;font:10px/10px Ahem;white-space-collapse:";
  for (const char * value : {"collapse", "preserve-breaks", "preserve-spaces", "discard", "preserve", "break-spaces"}) {
    Page p("<textarea id=t>aa  bb\ncc</textarea>", kBase + area + value + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    const GLAY_Fragment * t = l.find(p.el("#t"));
    ASSERT_NE(t, nullptr);
    EXPECT_DOUBLE_EQ(H(t), 20) << value; /* "aa  bb" is 60px, and the line feed starts "cc" */
  }
  for (const char * value : {"collapse", "break-spaces"}) {
    Page p("<textarea id=t>aaaa    </textarea>", kBase + area + value + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    const GLAY_Fragment * t = l.find(p.el("#t"));
    ASSERT_NE(t, nullptr);
    EXPECT_DOUBLE_EQ(H(t), std::string(value) == "break-spaces" ? 20 : 10) << value;
  }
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
  // #s is on the second line, from its start: the space before it ended the first line, where phase 2 removed it.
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

// "Layout must first be computed as if 'text-wrap-style' were set to 'stable'": `pretty` would leave "bb" alone on the
// second line to keep "d" from being alone on the last; laid out as stable, the second line is "bb cc", with which the
// ellipsis fits in 60px.
TEST(Clamp, EllipsisLinesAreLaidOutStable) {
  Page p("<div id=a>aaaa bb cc d</div><div id=b>aaaa bb cc d</div>",
      kBase + "#a,#b{width:60px;text-wrap-style:pretty} #a{line-clamp:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // (Without the clamp, `pretty` does move "cc".)
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_EQ(b.f.size(), 3u);
  EXPECT_DOUBLE_EQ(content_end(b.f[1]), 20);
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 3u);
  EXPECT_DOUBLE_EQ(content_end(a.f[1]), 50);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[1]).start, 50);
}

// The content is measured as the line would end at each opportunity, without the space before it: with an ellipsis of
// 30px, "a b c" (50px) and it fill the 80px line, though "a b c " and it do not.
TEST(Clamp, EllipsisFitsWithoutTheSpaceBeforeIt) {
  Page p("<div id=a>a b c d e f</div>", kBase + "#a{width:80px;line-clamp:1;block-ellipsis:'xxx'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 50);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 50);
}

// An inline box of forced breaks alone is an object before them (on the line the first ends): the ellipsis goes after
// that object and before the breaks, which the content end leaves out, however many there are.
TEST(Clamp, EllipsisGoesBeforeTheBreaksOfABoxOfBreaksAlone) {
  for (const char * brs : {"<br>", "<br><br>", "<br><br><br>", "<br><br><br><br>"}) {
    SCOPED_TRACE(brs);
    Page p(std::string("<div id=a>aaa<span id=s>") + brs + "</span>bbbbb</div>", kBase + "#a{width:80px;line-clamp:1}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    Lines a = lines_of(l.find(p.el("#a")));
    ASSERT_GE(a.f.size(), 2u);
    EXPECT_EQ(a.suppressed[0], false);
    EXPECT_EQ(a.suppressed[1], true);
    EXPECT_DOUBLE_EQ(content_end(a.f[0]), 30);
    EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 30);
    EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).length, 10);
  }
}

// The ellipsis's inline box is a child of the root inline box: put inside #s, at the soft wrap opportunity after "bb-",
// it splits #s in two, the piece on its line ending before it without #s's end margin and padding (which go with the
// piece after the ellipsis, which has no start edge), and the ellipsis after that piece, outside #s.
TEST(Clamp, EllipsisInsideAnInlineBoxSplitsIt) {
  Page p("<div id=a>aa <span id=s>bb-cc</span> dd</div>", kBase + "#a{width:80px;line-clamp:1} #s{padding:0 5px;margin:0 4px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  // #s's piece on line `li`: its offset and inline size.
  auto piece = [&](size_t li, double * at, double * size) {
    const GLAY_Fragment * s = nullptr;
    for (size_t i = 0; i < glay_fragment_child_count(a.f[li]); i++) {
      const GLAY_Box * b = glay_fragment_box(glay_fragment_child(a.f[li], i));
      if (b && glay_box_node(b) == p.el("#s")) {
        s = glay_fragment_child(a.f[li], i);
        *at = glay_unit_to_px(glay_fragment_child_offset(a.f[li], i).inline_offset);
      }
    }
    ASSERT_NE(s, nullptr);
    *size = glay_unit_to_px(glay_fragment_size(s).inline_size);
  };
  double at = -1, size = -1;
  // Its start margin and padding, "bb-", and neither end edge.
  ASSERT_NO_FATAL_FAILURE(piece(0, &at, &size));
  EXPECT_DOUBLE_EQ(at, 34);
  EXPECT_DOUBLE_EQ(size, 35);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 69);
  // After the ellipsis, on the next line: no start edge, "cc" and its end padding.
  ASSERT_NO_FATAL_FAILURE(piece(1, &at, &size));
  EXPECT_DOUBLE_EQ(at, 0);
  EXPECT_DOUBLE_EQ(size, 25);
}

// The white space the ellipsis goes before follows it and hangs at the end of its line, which it still ends: #s's piece
// on the line is "aa", the ellipsis after it, then a piece of the hanging space alone, which measures nothing; its piece
// on the next line starts with "bb", the space not at its start.
TEST(Clamp, WhiteSpaceBeforeTheEllipsisEndsItsLine) {
  Page p("<div id=a><span id=s>aa bb cc dd</span></div>", kBase + "#a{width:50px;line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 3u);
  EXPECT_EQ(a.suppressed, (std::vector<bool>{false, true, true}));
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 20);
  for (size_t li = 0; li < 2; li++) {
    std::vector<std::pair<double, double>> pieces; // {offset, size}
    for (size_t i = 0; i < glay_fragment_child_count(a.f[li]); i++) {
      const GLAY_Fragment * c = glay_fragment_child(a.f[li], i);
      if (glay_fragment_box(c) && glay_box_node(glay_fragment_box(c)) == p.el("#s")) {
        pieces.emplace_back(glay_unit_to_px(glay_fragment_child_offset(a.f[li], i).inline_offset),
            glay_unit_to_px(glay_fragment_size(c).inline_size));
      }
    }
    std::sort(pieces.begin(), pieces.end());
    if (li == 0) {
      EXPECT_EQ(pieces, (std::vector<std::pair<double, double>>{{0, 20}, {30, 0}}));
    }
    else {
      EXPECT_EQ(pieces, (std::vector<std::pair<double, double>>{{0, 50}}));
    }
  }
}

// A paragraph with ruby takes the ellipsis as any other, its annotations laid out without it. A ruby is never broken
// inside, so the ellipsis never goes inside one: after "aa bb" (the ruby "bb") where "cc" does not fit with it, and
// after "aa" where the ruby "bb cc" ends the content that fits and does not fit with it. The annotation stays over its
// base.
TEST(Clamp, EllipsisWithRuby) {
  struct Case {
    const char * html;
    double at;
  } cases[] = {
      {"<div id=a>aa <ruby id=r>bb<rt id=t>r</rt></ruby> cc dd ee</div>", 50},
      {"<div id=a>aa <ruby id=r>bb cc<rt id=t>r</rt></ruby> dd</div>", 20},
  };
  for (const Case & c : cases) {
    Page p(c.html, kBase + "#a{width:80px;line-clamp:1} rt{font-size:5px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    Lines a = lines_of(l.find(p.el("#a")));
    ASSERT_GE(a.f.size(), 2u) << c.html;
    EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, c.at) << c.html;
    EXPECT_DOUBLE_EQ(content_end(a.f[0]), c.at) << c.html;
  }
}

// A forced line break in a ruby base divides it (Ruby.AForcedBreakInABaseDividesItsAnnotation), so the end of a
// line's content can be inside one: the mark goes there, at the end of "aa bb" (50px), inside the base, which
// layout-inline lays the annotation out without (its "r" over "bb", its "s" on the line the clamp drops). Where no base
// is divided across the clamped line, the ruby takes the ellipsis as above.
TEST(Clamp, EllipsisWhereARubyBaseIsDivided) {
  for (bool divided : {true, false}) {
    Page p(std::string("<div id=a>aa <ruby>bb") + (divided ? "<br>" : " ") + "cc<rt>r s</rt></ruby> dd ee</div>",
        kBase + "#a{width:80px;line-clamp:1} ruby{ruby-align:center} rt{font-size:5px;text-wrap-mode:wrap}");
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty());
    if (divided) {
      Lines a = lines_of(l.find(p.el("#a")));
      ASSERT_GE(a.f.size(), 1u);
      EXPECT_DOUBLE_EQ(content_end(a.f[0]), 50);
      EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 50);
    }
  }
}

// The ellipsis is content of its line: what the line does with its content it does with the ellipsis. A <string> with
// white space at its start keeps it: " x" is set as it is in the root inline box, 20px, after "aa bb cc" (the space
// before the string's own is the line's, which phase 2 removes at the line's end before insertion).
TEST(Clamp, StringEllipsisKeepsItsOwnWhiteSpace) {
  Page p("<div id=a>aa bb cc dd ee ff</div><div id=b>aa bb cc dd ee ff</div>",
      kBase + "#a,#b{width:100px;line-clamp:1} #a{block-ellipsis:' x'} #b{block-ellipsis:'\\9 x';white-space:pre-wrap;tab-size:3}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  std::string text;
  Lines a = lines_of(l.find(p.el("#a")));
  Span e = ellipsis_of(a.f[0], &text);
  EXPECT_EQ(text, " x");
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 80);
  EXPECT_DOUBLE_EQ(e.start, 80);
  EXPECT_DOUBLE_EQ(e.length, 20);
  // A preserved tab in it ("\9 " is the escape, its space the escape's end) goes to the next tab stop of its line, 30px
  // apart: directly after "aa bb", the preserved space after it hanging after the ellipsis at the line's end, from 50px
  // to 60px, and "x" after it. With "cc" the tab and "x" would not fit.
  Lines b = lines_of(l.find(p.el("#b")));
  Span t = ellipsis_of(b.f[0], &text);
  EXPECT_EQ(text, "\tx");
  EXPECT_DOUBLE_EQ(t.start, 50);
  EXPECT_DOUBLE_EQ(t.length, 20);
}

// Preserved spaces at the end of the content kept: under `pre-wrap` they hang at the line's end, so the ellipsis is
// measured and goes without them, directly after "aa bb cc" (80px), and they hang after it; under `break-spaces` a space
// does not hang, and is content: "aa bb cc " (90px) and the ellipsis fill the 100px line. Before a forced break that
// ends the line the ellipsis goes before collapsible white space, which is removed there: after "aa bb" (50px). Preserved spaces
// there hang only as far as they do not fit (CSS Text 3, 4.1.2): the two of `#d` fit, so they are content and the ellipsis goes after
// them (70px), as in both pinned browsers. Where they and the ellipsis do not fit together (`#e`, 75px, and `#f`, where the
// spaces fit only in part) content is displaced as if the line wrapped after them, where they hang: 50px.
TEST(Clamp, PreservedSpacesBeforeTheEllipsisHangOnlyWhereTheyWould) {
  Page p("<div id=a>aa bb cc dd ee</div><div id=b>aa bb cc dd ee</div><div id=c>aa bb <br>cc</div>"
         "<div id=d>aa bb  <br>cc</div><div id=e>aa bb  <br>cc</div><div id=f>aa bb  <br>cc</div>",
      kBase + "div{width:100px;line-clamp:1} #a,#d,#e,#f{white-space:pre-wrap} "
              "#b{white-space-collapse:break-spaces} #e{width:75px} #f{width:65px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_GE(a.f.size(), 2u);
  ASSERT_GE(b.f.size(), 2u);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 80);
  EXPECT_DOUBLE_EQ(ellipsis_of(b.f[0]).start, 90);
  EXPECT_DOUBLE_EQ(content_end(b.f[0]), 90);
  const std::pair<const char *, double> broken[] = {{"#c", 50}, {"#d", 70}, {"#e", 50}, {"#f", 50}};
  for (const auto & [id, at] : broken) {
    Lines c = lines_of(l.find(p.el(id)));
    ASSERT_GE(c.f.size(), 2u) << id;
    EXPECT_DOUBLE_EQ(ellipsis_of(c.f[0]).start, at) << id;
    EXPECT_DOUBLE_EQ(content_end(c.f[0]), at) << id;
    EXPECT_DOUBLE_EQ(content_end(c.f[1]), 20) << id;
  }
}

// Before a forced break the ellipsis goes after the line's content only where the two fit: "aaaa bb" fills the 70px line,
// so it goes after "aaaa", at layout-inline's cut, and "bb" is displaced onto the next line, the break still after it.
TEST(Clamp, EllipsisBeforeAForcedBreakDisplacesWhatDoesNotFit) {
  Page p("<div id=a>aaaa bb<br>cc</div>", kBase + "#a{width:70px;line-clamp:1}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 3u);
  EXPECT_EQ(a.suppressed, (std::vector<bool>{false, true, true}));
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 40);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 40);
  EXPECT_DOUBLE_EQ(content_end(a.f[1]), 20);
  EXPECT_DOUBLE_EQ(content_end(a.f[2]), 20);
}

// Punctuation that would hang at the end of the line does not once the ellipsis follows it: "aa bb," fills the 60px
// line, so with the comma hanging the ellipsis would fit after it; it is not at the end, so "bb," is displaced too.
TEST(Clamp, HangingPunctuationBeforeTheEllipsisDoesNotHang) {
  Page p("<div id=a>aa bb, cc dd</div>", kBase + "#a{width:60px;line-clamp:1;hanging-punctuation:allow-end}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 20);
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0]).start, 20);
}

// "Text alignment and justification occurs after placement": a justified line is justified with the ellipsis in it,
// which ends at the line's end.
TEST(Clamp, JustificationTakesTheEllipsisIn) {
  Page p("<div id=a>aa bb cc dd ee ff</div><div id=b>aa bb cc dd ee ff</div>",
      kBase + "#a,#b{width:100px;line-clamp:1;text-align:justify} #b{text-justify:inter-character}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  for (const char * id : {"#a", "#b"}) {
    Lines a = lines_of(l.find(p.el(id)));
    ASSERT_GE(a.f.size(), 2u) << id;
    Span e = ellipsis_of(a.f[0]);
    EXPECT_DOUBLE_EQ(e.start + e.length, 100) << id;
  }
}

// The ellipsis on the line of an initial letter, after its content.
TEST(Clamp, EllipsisOnTheInitialLettersLine) {
  Page p("<div id=a>aa bb cc dd ee ff</div>", kBase + "#a{width:100px;line-clamp:1} #a::first-letter{initial-letter:2}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  Span e = ellipsis_of(a.f[0]);
  EXPECT_DOUBLE_EQ(e.length, 10);
  EXPECT_DOUBLE_EQ(e.start, content_end(a.f[0]));
  EXPECT_LE(e.start + e.length, 100);
}

// The fragments of `node` among the children of line `line`, as {x, y, width, height} in the line, px; and in `xs`, where
// not null, how many characters "X" the initial letter's own line each carries holds.
std::vector<std::vector<double>> parts_in(const GLAY_Fragment * line, const void * node, std::vector<int> * xs = nullptr) {
  std::vector<std::vector<double>> out;
  for (size_t i = 0; line && i < glay_fragment_child_count(line); i++) {
    const GLAY_Fragment * k = glay_fragment_child(line, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node) {
      GLAY_LogicalOffset o = glay_fragment_child_offset(line, i);
      out.push_back({glay_unit_to_px(o.inline_offset), glay_unit_to_px(o.block_offset), glay_unit_to_px(glay_fragment_size(k).inline_size),
          glay_unit_to_px(glay_fragment_size(k).block_size)});
      const char * t = nullptr;
      size_t n = 0;
      const GLAYINLINE_Line * l = glay__inline_fragment_letter(k, &t, &n);
      if (xs) {
        xs->push_back(l ? (int)std::count(t + l->start, t + std::min(l->end, n), 'X') : -1);
      }
    }
  }
  return out;
}

// A multi-line initial letter's lines before its last are line boxes of their own (CSS Inline 3, Multi-line Initial
// Letters), so a clamp point can follow one, and the block overflow ellipsis goes on a line box whose only content is a
// line of the letter. It "is wrapped in an anonymous inline whose parent is the block container's root inline box",
// "placed after any remaining content", in the root's style: after the letter's fragment, 10px. "X X X X X" in
// `initial-letter: 2` is set at 22.5px, and its lines are each broken in the line box's room.
struct LetterClamp {
  double height;
  std::vector<bool> suppressed;
  std::vector<Span> e;              // the ellipsis on each line
  std::vector<std::string> text;    // its text
  std::vector<double> end, line_h;  // each line's content end and block size
  std::vector<std::vector<std::vector<double>>> s; // #s's fragments on each line
  std::vector<std::vector<int>> xs;                 // and the "X"s of the letter's own line each carries
  std::vector<std::string> refused;
};

void letter_clamp(LetterClamp & out, const char * html, const std::string & css) {
  Page p(html, kBase + css);
  Context cx(p, false);
  Laid l;
  out = LetterClamp{};
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  ASSERT_NE(a, nullptr);
  out.height = H(a);
  Lines ls = lines_of(a);
  out.suppressed = ls.suppressed;
  for (const GLAY_Fragment * f : ls.f) {
    std::string t;
    out.e.push_back(ellipsis_of(f, &t));
    out.text.push_back(t);
    out.end.push_back(content_end(f));
    out.line_h.push_back(H(f));
    out.xs.emplace_back();
    out.s.push_back(parts_in(f, p.el("#s"), &out.xs.back()));
  }
  out.refused = cx.refused.features;
}

// "The user agent makes room as necessary ... by displacing content from the end of the line as if wrapping, until the
// last soft wrap opportunity that would still allow the entire block overflow ellipsis to fit": the letter's line is the
// line's content. In 40px the letter's second line ("X", 22.5px) and the mark fit: nothing is displaced. The block ends
// at the margin box of the letter's second line, 45px down (each as tall as Ahem's outlines, 18px and 4.5px
// about its baseline); the lines after the clamp point are suppressed.
TEST(Clamp, EllipsisOnALineOfAMultiLineInitialLetter) {
  const char * html = "<div id=a><span id=s>X X X X X</span> X</div>";
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:40px;line-clamp:2} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  ASSERT_EQ(m.e.size(), 5u); // (the last "X" is beside the letter's last line: 32.5px, the space between them collapsed away)
  EXPECT_EQ(m.suppressed, (std::vector<bool>{false, false, true, true, true}));
  Span e = m.e[1];
  EXPECT_EQ(m.text[1], "\xE2\x80\xA6");
  EXPECT_DOUBLE_EQ(e.start, 22.5);
  EXPECT_DOUBLE_EQ(e.length, 10);
  EXPECT_DOUBLE_EQ(m.e[0].start, -1);
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{0, 0, 22.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.height, 45);
  // In 72px its lines are "X X", "X X" and "X": "X X" (67.5px) and the mark do not fit, and "X", before the last soft
  // wrap opportunity, does. The letter's fragment there is what is left, 22.5px.
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:72px;line-clamp:2} #s{initial-letter:2}"));
  ASSERT_EQ(m.e.size(), 3u);
  EXPECT_EQ(m.s[0], (std::vector<std::vector<double>>{{0, 0, 67.5, 22.5}}));
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{0, 0, 22.5, 22.5}}));
  EXPECT_EQ(m.xs[0], (std::vector<int>{2}));
  EXPECT_EQ(m.xs[1], (std::vector<int>{1}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 22.5);
  EXPECT_DOUBLE_EQ(m.height, 45);
  // The end edges of an inline box the letter is in, on each of its lines under `box-decoration-break: clone`, are
  // after the letter's line and before the mark: in 82px, "X X" and the mark fit the letter's 79px room (#w's 3px start
  // padding before it), but not with #w's 3px end padding after it, so "X X" is cut to "X".
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><b id=w><span id=s>X X X X X</span></b> X</div>",
      "#a{width:82px;line-clamp:2} #w{padding:0 3px;box-decoration-break:clone} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{3, 0, 22.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 28.5);
  // In 80px the whole of "X X" stays.
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:80px;line-clamp:2} #s{initial-letter:2}"));
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{0, 0, 67.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 67.5);
}

// The same on the letter's last line, where the ellipsis is in the text's own line and goes before the letter: the letter's lines
// before it are laid out as without the ellipsis. (They were laid out with it, in one line box, which it broke: an internal error.)
TEST(Clamp, EllipsisDisplacingTheLastLineOfAnInitialLetter) {
  for (const char * html : {"<div id=a><span id=s>X X</span> X</div>", "<div id=a><span id=s>X X</span>X X</div>",
           "<div id=a> <b id=w><span id=s>X X</span>X</b> X</div>"}) {
    SCOPED_TRACE(html);
    const double pad = std::strstr(html, "id=w") ? 3 : 0;
    LetterClamp m;
    ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:30px;line-clamp:2} #w{padding-left:3px} #s{initial-letter:2}"));
    EXPECT_TRUE(m.refused.empty()) << m.refused[0];
    ASSERT_GE(m.e.size(), 2u);
    EXPECT_EQ(m.s[0], (std::vector<std::vector<double>>{{pad, 0, 22.5, 22.5}}));
    EXPECT_TRUE(m.s[1].empty());
    EXPECT_DOUBLE_EQ(m.e[1].start, 0);
    EXPECT_DOUBLE_EQ(m.line_h[1], 10);
    EXPECT_DOUBLE_EQ(m.height, 32.5);
  }
}

// An ellipsis takes in the forced break that ends its line; where that break ends the paragraph an empty line comes after it, which
// is no second line of the letter.
TEST(Clamp, EllipsisAfterAnInitialLetterBeforeAFinalBreak) {
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X</span><br><br></div>", "#a{width:40px;line-clamp:2} #s{initial-letter:2}"));
  ASSERT_GE(m.e.size(), 2u);
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{0, 0, 22.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 22.5);
  EXPECT_DOUBLE_EQ(m.height, 45);
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X<br></span><br></div>", "#a{width:40px;line-clamp:1} #s{initial-letter:2}"));
  ASSERT_GE(m.e.size(), 1u);
  EXPECT_DOUBLE_EQ(m.e[0].start, 22.5);
}

// "If this results in the entire contents of the line box being displaced, the line box is considered to contain a strut
// styled according to the root inline box": in 30px the letter's line and the mark do not fit and its line has no soft
// wrap opportunity, so the whole of it is displaced. No fragment of the letter is on the line, which holds the mark at its
// start with the strut, 10px; the block ends there (22.5px + 10px). On the letter's first line, it has no fragment at all.
TEST(Clamp, EllipsisDisplacingAWholeLineOfAnInitialLetter) {
  const char * html = "<div id=a><span id=s>X X X</span> X</div>";
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:30px;line-clamp:2} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  ASSERT_EQ(m.e.size(), 4u);
  EXPECT_EQ(m.suppressed, (std::vector<bool>{false, false, true, true}));
  EXPECT_EQ(m.s[0], (std::vector<std::vector<double>>{{0, 0, 22.5, 22.5}}));
  EXPECT_TRUE(m.s[1].empty());
  Span e = m.e[1];
  EXPECT_DOUBLE_EQ(e.start, 0);
  EXPECT_DOUBLE_EQ(e.length, 10);
  EXPECT_DOUBLE_EQ(m.end[1], 0);
  EXPECT_DOUBLE_EQ(m.line_h[1], 10);
  EXPECT_DOUBLE_EQ(m.height, 32.5);
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:30px;line-clamp:1} #s{initial-letter:2}"));
  EXPECT_EQ(m.suppressed, (std::vector<bool>{false, true, true, true}));
  EXPECT_TRUE(m.s[0].empty());
  EXPECT_DOUBLE_EQ(m.e[0].start, 0);
  EXPECT_DOUBLE_EQ(m.height, 10);
  // A letter of a definite width is that box whatever its text: displacing its text makes it no narrower, so a line of it
  // that does not fit with the mark is displaced whole, though its text has a soft wrap opportunity.
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X<br>X<br>X</span> X</div>",
      "#a{width:40px;line-clamp:2} #s{initial-letter:2;width:35px}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_TRUE(m.s[1].empty());
  EXPECT_DOUBLE_EQ(m.e[1].start, 0);
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X<br>X<br>X</span> X</div>",
      "#a{width:45px;line-clamp:2} #s{initial-letter:2;width:35px}"));
  EXPECT_EQ(m.s[1].size(), 1u);
  EXPECT_DOUBLE_EQ(m.e[1].start, 35);
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X<br>X X<br>X</span> X</div>",
      "#a{width:40px;line-clamp:2} #s{initial-letter:2;width:35px}"));
  EXPECT_TRUE(m.s[1].empty());
  EXPECT_DOUBLE_EQ(m.e[1].start, 0);
}

// The mark is part of the line's content: aligned with the letter's line as one ("X" and the mark, 32.5px, centered in
// 40px), and in a right-to-left paragraph before it on the left. The edges the letter has on each line under
// `box-decoration-break: clone` are before it.
TEST(Clamp, EllipsisOnALineOfAnInitialLetterAlignsWithIt) {
  const char * html = "<div id=a><span id=s>X X X</span> X</div>";
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:40px;line-clamp:2;text-align:center} #s{initial-letter:2}"));
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{3.75, 0, 22.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 26.25);
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:40px;line-clamp:2;direction:rtl} #s{initial-letter:2}"));
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{0, 0, 22.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 7.5);
  ASSERT_NO_FATAL_FAILURE(
      letter_clamp(m, html, "#a{width:60px;line-clamp:2} #s{initial-letter:2;padding:0 3px;box-decoration-break:clone}"));
  EXPECT_EQ(m.s[1], (std::vector<std::vector<double>>{{0, 0, 28.5, 22.5}}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 28.5);
  // Under a ::first-line, each of its lines being formatted as the first, the letter is set in the first line's style,
  // and the mark in the root inline box's own (10px).
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, html, "#a{width:60px;line-clamp:2} #a::first-line{font-size:15px} #s{initial-letter:2}"));
  EXPECT_DOUBLE_EQ(m.e[1].length, 10);
}

// "This must not cause a reevaluation of the effects of the 'continue' property": the letter is in #w, whose 30px line
// height makes each of the letter's line boxes 30px. Where the mark displaces the whole of the letter's line, #w goes
// with it and the line is 10px; the automatic clamp point is still measured with the line as it was, 30px.
TEST(Clamp, AutoClampPointAmongAnInitialLettersLinesIsMeasuredBeforeTheEllipsis) {
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><b id=w><span id=s>X X X</span></b> X</div>",
      "#a{width:30px;continue:collapse;max-height:45px;block-ellipsis:ellipsis} #w{line-height:30px} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  ASSERT_GE(m.e.size(), 2u);
  EXPECT_EQ(m.suppressed[0], false);
  EXPECT_EQ(m.suppressed[1], true);
  EXPECT_DOUBLE_EQ(m.e[0].start, 0);
  EXPECT_DOUBLE_EQ(m.line_h[0], 10);
  EXPECT_DOUBLE_EQ(m.height, 10);
}

// A clamp point right after the letter's line boxes before its last, before the first line of the normal text that
// holds its last line: that line is suppressed with the letter's fragment on it, and the block ends at the margin box of
// the letter's line before it, with or without a block overflow ellipsis.
TEST(Clamp, AClampPointAfterAnInitialLettersLinesBeforeItsLast) {
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X</span> X</div>", "#a{width:30px;max-lines:1;continue:collapse} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  EXPECT_EQ(m.suppressed[0], false);
  EXPECT_EQ(m.suppressed[1], true);
  EXPECT_DOUBLE_EQ(m.height, 22.5);
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X</span> X</div>", "#a{width:40px;line-clamp:1} #s{initial-letter:2}"));
  EXPECT_DOUBLE_EQ(m.e[0].start, 22.5);
  EXPECT_DOUBLE_EQ(m.height, 22.5);
  // And `text-wrap-style: balance` has no line of the normal text kept to rebalance.
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X</span> X</div>",
      "#a{width:30px;max-lines:1;continue:collapse;text-wrap-style:balance} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
}

// text-fit scales the line with the ellipsis in it, and the lines of what it displaced: "aa bb cc" and the ellipsis,
// 90px, grow to fill the 100px line.
TEST(Clamp, TextFitScalesTheEllipsisLine) {
  Page p("<div id=a>aa bb cc dd ee ff gg</div>", kBase + "#a{width:100px;line-clamp:1;text-fit:grow per-line-all}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  Span e = ellipsis_of(a.f[0]);
  EXPECT_GT(e.length, 10);
  EXPECT_NEAR(e.start + e.length, 100, 1.0 / 64);
  for (size_t i = 1; i < a.f.size(); i++) {
    EXPECT_TRUE(a.suppressed[i]) << i;
  }
}

// ---- text-overflow ----

namespace {

// What text-overflow does on a line, px and bytes: each edge's mark (its place and its text), the bytes hidden.
struct Ov {
  bool low = false, high = false, low_rtl = false, high_rtl = false; // the marks and their own lines' directions
  double low_pos = -1, high_pos = -1, low_len = -1, high_len = -1, high_height = -1;
  std::string low_text, high_text;
  std::vector<std::pair<size_t, size_t>> hidden;
};

Ov overflow_of(const GLAY_Fragment * line) {
  Ov o;
  GLAY_InlineTextOverflow t;
  if (!glay__inline_fragment_text_overflow(line, &t)) {
    return o;
  }
  o.low = t.low.marked;
  o.high = t.high.marked;
  if (o.low) {
    o.low_pos = t.low.pos;
    o.low_len = t.low.line->extent;
    o.low_rtl = t.low.line->rtl;
    o.low_text.assign(t.low.text, t.low.length);
  }
  if (o.high) {
    o.high_pos = t.high.pos;
    o.high_len = t.high.line->extent;
    o.high_rtl = t.high.line->rtl;
    o.high_height = t.high.line->box.height;
    o.high_text.assign(t.high.text, t.high.length);
  }
  for (size_t i = 0; i < t.hidden_count; i++) {
    o.hidden.push_back({t.hidden[i].start, t.hidden[i].end});
  }
  return o;
}

using Bytes = std::vector<std::pair<size_t, size_t>>;

} // namespace

// CSS Overflow 4, text-overflow: where a box clips, a line whose content overflows an edge whose value is ellipsis or
// a <string> hides the characters "at the applicable edge(s) of the line as necessary to fit the ellipsis/string" and
// places the mark "immediately adjacent" to what is left. It "only affects rendering and must not affect layout": the
// line is as it was. In a 50px line of eight 10px a's, a 10px 'x' at the end hides the four a's any part of which is
// within 10px of the edge or past it, and stands at 40px.
TEST(Clamp, TextOverflowMarksTheEndEdge) {
  Page p("<div id=a>aaaaaaaa</div><div id=b>aaaaaaaa</div>",
      kBase + "div{width:50px;white-space:nowrap;overflow:hidden} #a{text-overflow:'x'} #b{text-overflow:ellipsis}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 1u);
  Ov o = overflow_of(a.f[0]);
  EXPECT_FALSE(o.low);
  ASSERT_TRUE(o.high);
  EXPECT_EQ(o.high_text, "x");
  EXPECT_DOUBLE_EQ(o.high_len, 10);
  EXPECT_DOUBLE_EQ(o.high_pos, 40);
  // "The ellipsis is styled and baseline-aligned according to the block": its line is the block's line height (unlike
  // the block overflow ellipsis's, which is zero).
  EXPECT_DOUBLE_EQ(o.high_height, 10);
  EXPECT_EQ(o.hidden, (Bytes{{4, 5}, {5, 6}, {6, 7}, {7, 8}}));
  // Nothing moved: the line is as long as its content, and the box is as it was.
  EXPECT_DOUBLE_EQ(content_end(a.f[0]), 80);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 10);
  // ellipsis is U+2026, its length whatever the face that has it gives it.
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_EQ(b.f.size(), 1u);
  Ov e = overflow_of(b.f[0]);
  ASSERT_TRUE(e.high);
  EXPECT_EQ(e.high_text, "\xE2\x80\xA6");
  EXPECT_GT(e.high_len, 0);
  EXPECT_LE(e.high_pos + e.high_len, 50 + 1e-9);
  EXPECT_FALSE(e.hidden.empty());
}

// The forced line breaks of a string are those a line breaks after whatever `white-space` is, not the line feed alone: a
// line tabulation, a form feed, a carriage return, U+0085, U+2028 and U+2029, any run of them one break. Under `pre` they
// collapse too. A neighbor of each in the code space (U+000E, U+0084, U+2027, U+202A) is a character of the string.
TEST(Clamp, StringMarksCollapseEveryForcedBreak) {
  for (const char * ws : {"nowrap", "pre"}) {
    for (const char * brk : {"\\A ", "\\B ", "\\C ", "\\D ", "\\85 ", "\\2028 ", "\\2029 ", "\\2028\\2029 ", "\\A\\2028\\C\\85 "}) {
      SCOPED_TRACE(std::string(ws) + " " + brk);
      Page p("<div id=a>aaaaaaaa</div><div id=b>aa<br>bb</div>",
          kBase + "div{width:50px;overflow:hidden;white-space:" + ws + "} #a{text-overflow:'x" + brk + "y'} #b{line-clamp:1;block-ellipsis:'x" +
              brk + "y'}");
      Context cx(p);
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(cx, l));
      Lines a = lines_of(l.find(p.el("#a")));
      ASSERT_EQ(a.f.size(), 1u);
      EXPECT_EQ(overflow_of(a.f[0]).high_text, "x y");
      std::string text;
      ellipsis_of(lines_of(l.find(p.el("#b"))).f[0], &text);
      EXPECT_EQ(text, "x y");
    }
  }
  const std::pair<const char *, const char *> kept[] = {{"\\E ", "x\x0Ey"}, {"\\84 ", "x\xC2\x84y"}, {"\\2027 ", "x\xE2\x80\xA7y"},
      {"\\202A ", "x\xE2\x80\xAAy"}};
  for (const auto & k : kept) {
    Page p("<div id=a>aaaaaaaa</div>",
        kBase + "div{width:50px;overflow:hidden;white-space:nowrap} #a{text-overflow:'x" + k.first + "y'}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(overflow_of(lines_of(l.find(p.el("#a"))).f[0]).high_text, k.second);
  }
}

// Nothing is marked where nothing overflows a marked edge: `clip` only clips; a box that does not clip; a line that
// fits; an edge the line does not reach past (an overflowing end under a start-edge mark).
TEST(Clamp, TextOverflowMarksNothingElse) {
  Page p("<div id=a>aaaaaaaa</div><div id=b>aaaaaaaa</div><div id=c>aa</div><div id=d>aaaaaaaa</div>",
      kBase + "div{width:50px;white-space:nowrap;overflow:hidden;text-overflow:'x'} #a{text-overflow:clip}"
              " #b{overflow:visible} #d{text-overflow:'x' clip}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  for (const char * id : {"#a", "#b", "#c", "#d"}) {
    Lines k = lines_of(l.find(p.el(id)));
    ASSERT_EQ(k.f.size(), 1u) << id;
    GLAY_InlineTextOverflow t;
    EXPECT_FALSE(glay__inline_fragment_text_overflow(k.f[0], &t)) << id;
    EXPECT_EQ(t.hidden_count, 0u) << id;
  }
}

// Two values are the line-left and the line-right edges; one is the end edge, which in a right-to-left line is the
// left. A line pulled back past its start by a negative text-indent overflows its start edge.
TEST(Clamp, TextOverflowEdgesAndDirection) {
  Page p("<div id=a>aaaaaaaa</div><div id=b>aaaaaaaa</div><div id=c>aaaaaaaa</div>",
      kBase + "div{width:50px;white-space:nowrap;overflow:hidden} #a{direction:rtl;text-overflow:'x'}"
              " #b{text-overflow:'x' 'y';text-indent:-15px} #c{direction:rtl;text-overflow:'x' clip;text-indent:-15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Ov a = overflow_of(lines_of(l.find(p.el("#a"))).f[0]);
  EXPECT_FALSE(a.high);
  ASSERT_TRUE(a.low);
  EXPECT_EQ(a.low_text, "x");
  EXPECT_DOUBLE_EQ(a.low_pos, 0);
  Ov b = overflow_of(lines_of(l.find(p.el("#b"))).f[0]);
  ASSERT_TRUE(b.low);
  ASSERT_TRUE(b.high);
  EXPECT_EQ(b.low_text, "x");
  EXPECT_EQ(b.high_text, "y");
  // The content is at -15 to 65 in a line box of 0 to 50 (the indent is inside the line box). The low edge hides what
  // is within 10px of it, a2 and a3 (-5 to 15), not a1, which is clipped ("the first character or atomic inline-level
  // element on a line must be clipped rather than ellipsed"); the high edge hides a6 to a8 (35 to 65).
  EXPECT_EQ(b.hidden, (Bytes{{1, 2}, {2, 3}, {5, 6}, {6, 7}, {7, 8}}));
  EXPECT_DOUBLE_EQ(b.low_pos, 5);
  EXPECT_DOUBLE_EQ(b.high_pos, 35);
  // In a right-to-left line the indent is at the right: the content, at -15 to 65, overflows both edges by 15px; the
  // right is the start, where `clip` puts nothing, and the left the end, 'x'. It hides a1 to a3
  // (-15 to 15), and stands beside a4: the character that is only clipped is the one at the start edge, a8.
  Ov c = overflow_of(lines_of(l.find(p.el("#c"))).f[0]);
  ASSERT_TRUE(c.low);
  EXPECT_EQ(c.low_text, "x");
  EXPECT_FALSE(c.high);
  EXPECT_DOUBLE_EQ(c.low_pos, 5);
  EXPECT_EQ(c.hidden, (Bytes{{0, 1}, {1, 2}, {2, 3}}));
}

// Under unicode-bidi: plaintext each line's base direction is its bidi paragraph's (CSS Text 3, 7.3), and one value
// marks that line's end edge: in a right-to-left block, a Latin line's is the right and a Hebrew line's the left. Two
// values are the line-left and line-right edges whatever the line's direction. Each mark is laid out in its line's
// direction, as the line's own text would be, not as plaintext would find it in the mark ('x', left to right). A Hebrew
// first line pulled back by a negative text-indent overflows at its own start, the right.
TEST(Clamp, TextOverflowFollowsEachPlaintextLine) {
  Page p("<div id=a>aaaaaaaa\nאאאאאאאא</div>"
         "<div id=b>aaaaaaaa\nאאאאאאאא</div>"
         "<div id=c>אאא</div>",
      kBase + "div{width:50px;white-space:pre;overflow:hidden;unicode-bidi:plaintext;direction:rtl} #a{text-overflow:'x'}"
              " #b{text-overflow:'x' 'y'} #c{text-overflow:'x' 'y';text-indent:-15px;direction:ltr}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 2u);
  Ov a1 = overflow_of(a.f[0]), a2 = overflow_of(a.f[1]);
  EXPECT_FALSE(a1.low);
  ASSERT_TRUE(a1.high);
  EXPECT_EQ(a1.high_text, "x");
  EXPECT_DOUBLE_EQ(a1.high_pos, 40);
  EXPECT_FALSE(a1.high_rtl);
  EXPECT_FALSE(a2.high);
  ASSERT_TRUE(a2.low);
  EXPECT_EQ(a2.low_text, "x");
  EXPECT_DOUBLE_EQ(a2.low_pos, 0);
  EXPECT_TRUE(a2.low_rtl);
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_EQ(b.f.size(), 2u);
  Ov b1 = overflow_of(b.f[0]), b2 = overflow_of(b.f[1]);
  EXPECT_FALSE(b1.low);
  ASSERT_TRUE(b1.high);
  EXPECT_EQ(b1.high_text, "y");
  EXPECT_FALSE(b2.high);
  ASSERT_TRUE(b2.low);
  EXPECT_EQ(b2.low_text, "x");
  // #c's one line is right to left though #c is ltr: its 30px of Hebrew start 15px past its right edge, which takes 'y'.
  Ov c = overflow_of(lines_of(l.find(p.el("#c"))).f[0]);
  EXPECT_FALSE(c.low);
  ASSERT_TRUE(c.high);
  EXPECT_EQ(c.high_text, "y");
}

// In a vertical line the edges are along the column: one value is the end edge, the bottom of a vertical-rl line.
TEST(Clamp, TextOverflowInAColumn) {
  Page p("<div id=a>aaaaaaaa</div>",
      kBase + "div{height:50px;writing-mode:vertical-rl;white-space:nowrap;overflow:hidden;text-overflow:'x'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Ov a = overflow_of(lines_of(l.find(p.el("#a"))).f[0]);
  EXPECT_FALSE(a.low);
  ASSERT_TRUE(a.high);
  EXPECT_DOUBLE_EQ(a.high_pos, 40);
  EXPECT_EQ(a.hidden, (Bytes{{4, 5}, {5, 6}, {6, 7}, {7, 8}}));
}

// The indent is inside the line box whichever line it falls on: `each-line` indents a line after a forced break, and
// `hanging` every line but the first; sideways-lr turns the line, its start at the bottom.
TEST(Clamp, TextOverflowLineBoxAndIndent) {
  Page p("<div id=a>aaaaaaaa<br>aaaaaaaa</div><div id=b>aa<br>aaaaaaaa</div><div id=c>aaaaaaaa</div>"
         "<div id=d>aa<br>aaaaaaaa</div>",
      kBase + "div{width:50px;height:50px;white-space:nowrap;overflow:hidden;text-overflow:'x' 'y'}"
              " #a,#d{text-indent:-15px each-line} #b{text-indent:-15px hanging}"
              " #c{writing-mode:sideways-lr;text-indent:-15px} #d::first-line{font-size:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_EQ(a.f.size(), 2u);
  for (size_t i = 0; i < 2; i++) {
    Ov o = overflow_of(a.f[i]);
    EXPECT_TRUE(o.low) << i;
    EXPECT_DOUBLE_EQ(o.low_pos, 5) << i;
    EXPECT_DOUBLE_EQ(o.high_pos, 35) << i;
  }
  // The first line is not indented under hanging, and fits; the second is.
  Lines b = lines_of(l.find(p.el("#b")));
  ASSERT_EQ(b.f.size(), 2u);
  GLAY_InlineTextOverflow t;
  EXPECT_FALSE(glay__inline_fragment_text_overflow(b.f[0], &t));
  Ov b1 = overflow_of(b.f[1]);
  EXPECT_TRUE(b1.low);
  EXPECT_DOUBLE_EQ(b1.low_pos, 5);
  EXPECT_DOUBLE_EQ(b1.high_pos, 35);
  // Turned: the content runs up from 65 to -15 along the line; the start edge, the bottom, has 'x' over a3 to a2 (35
  // to 55), and the end, the top, 'y' over a7 and a8 (-15 to 5), beside a6.
  Ov c = overflow_of(lines_of(l.find(p.el("#c"))).f[0]);
  ASSERT_TRUE(c.low);
  ASSERT_TRUE(c.high);
  EXPECT_EQ(c.low_text, "y");
  EXPECT_EQ(c.high_text, "x");
  EXPECT_DOUBLE_EQ(c.low_pos, 5);
  EXPECT_DOUBLE_EQ(c.high_pos, 35);
  EXPECT_EQ(c.hidden.size(), 5u);
  // Under a ::first-line the second line is the ordinary paragraph's first, after the first line's forced break: both
  // are indented.
  Lines d = lines_of(l.find(p.el("#d")));
  ASSERT_EQ(d.f.size(), 2u);
  EXPECT_TRUE(overflow_of(d.f[0]).low);
  Ov d1 = overflow_of(d.f[1]);
  EXPECT_TRUE(d1.low);
  EXPECT_DOUBLE_EQ(d1.low_pos, 5);
}

// An atomic inline is one cluster, hidden whole, and judged where it is seen: "Ellipsing occurs after relative
// positioning and other graphical transformations" (CSS Overflow 4). Its border box as transformed, with its margins
// about it, is what passes an edge or does not: under the perspective of the box it is a child of, through an anonymous
// block box too, and on an offset path, which that box places it on. A 50px line of 10px letters and a 20px atomic.
TEST(Clamp, TextOverflowAndAtomicInlines) {
  const std::string two = "aaa<span id=t></span>aa", one = "aaa<span id=t></span>";
  const std::string deep = "#t{transform:translateZ(50px)} div{perspective:100px;perspective-origin:0 0}";
  const Bytes none, atom = {{3, 6}}, after = {{6, 7}, {7, 8}}, all = {{3, 6}, {6, 7}, {7, 8}}; // U+FFFC, then "aa"
  struct K {
    std::string body, sheet;
    int mark; // where the end mark stands, px; -1: no mark
    Bytes hidden;
  } cases[] = {
      {two, "", 30, all},
      {two, "#t{transform:translateX(-30px)}", 30, after},
      {two, "#t{transform:translateX(30px)}", 30, all},
      {two, "#t{transform:translateX(0)}", 30, all},
      {two, "#t{transform:translateX(0);margin:0 3px}", 30, all},
      {one, "#t{transform:translateX(10px)}", 30, atom},
      {one, "#t{transform:translateX(-10px)}", -1, none},
      {one, "#t{transform:scale(2)}", 20, atom}, // about its center: 20px to 60px
      {one, "#t{transform:translateZ(50px)}", -1, none},
      {one, deep, 30, atom}, // doubled, from the box's corner
      {"aaa<span><span id=t></span></span>", deep, -1, none}, // an inline box's child takes no perspective
      {one + "<div style='height:1px'></div>", deep, 30, atom},
      {one, "#t{offset-path:path('M 100 5 H 200');offset-rotate:0deg}", 30, atom},
      {two, "#t{offset-path:path('M -20 5 H 200');offset-rotate:0deg}", 30, after}, // from the box's own place, 30px
      {one, "#t{transform:translateY(20px)} div{writing-mode:vertical-rl;height:50px;width:auto}", 30, atom},
      {one, "#t{margin-right:8px;transform:translateX(0)}", 30, atom},
      {one, "#t{margin-left:-8px;transform:translateX(8px)}", -1, none},
  };
  for (const K & k : cases) {
    Page p("<div id=a>" + k.body + "</div>",
        kBase + "div{width:50px;white-space:nowrap;overflow:hidden;text-overflow:'x'}"
                " span[id]{display:inline-block;width:20px;height:10px}" + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.refused.features[0];
    Lines a = lines_of(l.find(p.el("#a")));
    if (a.f.empty()) {
      a = lines_of(glay_fragment_child(l.find(p.el("#a")), 0)); // the anonymous block's
    }
    ASSERT_FALSE(a.f.empty()) << k.body;
    Ov o = overflow_of(a.f[0]);
    EXPECT_EQ(o.high, k.mark >= 0) << k.body << k.sheet;
    if (k.mark >= 0) {
      EXPECT_DOUBLE_EQ(o.high_pos, k.mark) << k.body << k.sheet;
    }
    EXPECT_EQ(o.hidden, k.hidden) << k.body << k.sheet;
  }
}

// In a right-to-left line the end edge is the low one, and a transform moves the atomic there past it.
TEST(Clamp, TextOverflowAndATransformedAtomicRightToLeft) {
  Page p("<div id=a>aaa<span id=t></span></div>",
      kBase + "div{width:50px;white-space:nowrap;overflow:hidden;text-overflow:'x';direction:rtl}"
              " span{display:inline-block;width:20px;height:10px;transform:translateX(-10px)}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Ov o = overflow_of(lines_of(l.find(p.el("#a"))).f[0]);
  EXPECT_FALSE(o.high);
  ASSERT_TRUE(o.low);
  EXPECT_DOUBLE_EQ(o.low_pos, 10);
}

// Memory running out anywhere, in the line judged as it is made or again as its block is finished, fails the layout
// with GLAY_ERR_OOM and leaks nothing: each allocation is failed in turn.
TEST(Clamp, TextOverflowOverATransformedAtomicWithoutMemory) {
  struct Budget {
    long count = 0, fail_at = -1, live = 0;
    bool failed = false;
    bool take() {
      if (count++ != fail_at) {
        return true;
      }
      failed = true;
      return false;
    }
    static void * m(void * c, size_t n) {
      Budget * b = static_cast<Budget *>(c);
      void * q = b->take() ? std::malloc(n ? n : 1) : nullptr;
      b->live += q != nullptr;
      return q;
    }
    static void * z(void * c, size_t n, size_t size) {
      Budget * b = static_cast<Budget *>(c);
      void * q = b->take() ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
      b->live += q != nullptr;
      return q;
    }
    static void * r(void * c, void * old, size_t n) {
      Budget * b = static_cast<Budget *>(c);
      void * q = b->take() ? std::realloc(old, n ? n : 1) : nullptr;
      b->live += !old && q;
      return q;
    }
    static void f(void * c, void * q) {
      static_cast<Budget *>(c)->live -= q != nullptr;
      std::free(q);
    }
  };
  Page p("<div id=a>aaa<span></span><span></span><div style='height:1px'></div></div>",
      kBase + "div{width:50px;white-space:nowrap;overflow:hidden;text-overflow:'x';perspective:100px}"
              " span{display:inline-block;width:20px;height:10px;transform:translateX(1px)}");
  long ooms = 0;
  bool done = false;
  for (long k = 0; k < 100000 && !done; k++) {
    Budget budget;
    budget.fail_at = k;
    GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.allocator = &a;
    GLAY_Context * c = nullptr;
    GLAY_Result made = glay_context_create(&o, &c, nullptr);
    if (made == GLAY_OK) {
      {
        Laid l;
        GLAY_Environment e = viewport();
        GLAY_Error err{};
        GLAY_Result r = glay_context_layout(c, &e, &l.result, &err);
        if (r != GLAY_OK) {
          EXPECT_EQ(r, GLAY_ERR_OOM) << "allocation " << k << ": " << (err.message ? err.message : "");
          ooms++;
        } else {
          done = !budget.failed;
        }
      }
      glay_context_destroy(c);
    } else {
      EXPECT_EQ(made, GLAY_ERR_OOM) << "allocation " << k;
      ooms++;
    }
    EXPECT_EQ(budget.live, 0) << "allocation " << k;
  }
  EXPECT_TRUE(done);
  EXPECT_GT(ooms, 0);
}

// A suppressed line has no mark: lines after a clamp point are not rendered. The block overflow ellipsis's line is
// handled first ("If a line has a block overflow ellipsis, then any handling relating to it ... occurs first. If the
// line still overflows after that ... it is ellipsed according to the 'text-overflow' property").
TEST(Clamp, TextOverflowAndTheBlockEllipsis) {
  Page p("<div id=a>aaaaaaaa aaaaaaaa</div>",
      kBase + "div{width:25px;overflow:hidden;text-overflow:'x';line-clamp:1;block-ellipsis:'zz'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  Lines a = lines_of(l.find(p.el("#a")));
  ASSERT_GE(a.f.size(), 2u);
  // The first line holds the block overflow ellipsis alone with its strut (it leaves no room for a letter), which fits; then
  // the content it displaced, suppressed.
  std::string mark;
  EXPECT_DOUBLE_EQ(ellipsis_of(a.f[0], &mark).length, 20);
  for (size_t i = 0; i < a.f.size(); i++) {
    GLAY_InlineTextOverflow t;
    EXPECT_FALSE(glay__inline_fragment_text_overflow(a.f[i], &t)) << i;
  }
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

// Under a ::first-line the letter's lines are each formatted as the first, and the mark is the block overflow ellipsis of
// that paragraph: laid out with a line height of 0, so the strut, the first line's (10px), sets the line it stands on
// with the root's line height (40px) everywhere else. The letter ("X" per line, 60px) leaves no room for it on its second
// line: the mark displaces the whole of it and stands at the line's start, below the letter's first line.
TEST(Clamp, EllipsisOnAnInitialLettersLineUnderAFirstLine) {
  LetterClamp m;
  ASSERT_NO_FATAL_FAILURE(letter_clamp(m, "<div id=a><span id=s>X X X</span> X</div>",
      "#a{width:60px;line-clamp:2;line-height:40px} #a::first-line{line-height:10px} #s{initial-letter:2}"));
  EXPECT_TRUE(m.refused.empty()) << m.refused[0];
  ASSERT_EQ(m.e.size(), 4u);
  EXPECT_EQ(m.suppressed, (std::vector<bool>{false, false, true, true}));
  EXPECT_DOUBLE_EQ(m.e[1].start, 0);
  EXPECT_DOUBLE_EQ(m.e[1].length, 10);
  EXPECT_TRUE(m.s[1].empty());
  EXPECT_DOUBLE_EQ(m.line_h[1], 10);
  EXPECT_DOUBLE_EQ(m.height, 70);
}

// ---- floats ----

// CSS Overflow 4: a line-clamp container's automatic block size leaves out "any clipped float", with a clamp point or without
// one, and its scrollable overflow area does not take it into account; a float after the clamp point is suppressed.
TEST(Clamp, AFloatDoesNotMakeTheContainerTaller) {
  Page p("<div id=a><i id=f></i>aaaa bbbb cccc</div><div id=b><i id=g></i>aaaa</div>"
         "<div id=c><p>aaaa</p><p>bbbb</p><i id=h></i><p>cccc</p></div>",
      kBase + "div{width:80px}i{float:left;width:30px;height:70px}#a,#c{line-clamp:2}#b{line-clamp:3}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#b"))), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#c"))), 20);
  for (const char * id : {"#a", "#b", "#c"}) {
    const GLAY_Fragment * f = l.find(p.el(id));
    EXPECT_DOUBLE_EQ(glay_unit_to_px(glay_fragment_overflow(f).size.block_size), H(f)) << id;
  }
  auto suppressed = [&](const char * in, const char * id) {
    const GLAY_Fragment * f = l.find(p.el(in));
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Box * b = glay_fragment_box(glay_fragment_child(f, i));
      if (b && glay_box_node(b) == p.el(id)) {
        return glay_fragment_child_suppressed(f, i);
      }
    }
    ADD_FAILURE() << id;
    return false;
  };
  EXPECT_FALSE(suppressed("#a", "#f"));
  EXPECT_FALSE(suppressed("#b", "#g"));
  EXPECT_TRUE(suppressed("#c", "#h"));
}

// Nor is the clipped float part of what an ancestor scrolls, or of what the container does when it scrolls itself.
TEST(Clamp, AFloatInAClampIsNotScrolledTo) {
  Page p("<div id=s><div id=a><i></i>aaaa bbbb cccc</div></div><div id=b><p>aaaa</p><i></i>aaaa cccc</div>"
         "<div id=c><div id=d><i></i>aaaa bbbb cccc</div></div><div id=e><div id=g><div id=f><i></i>aaaa bbbb cccc</div></div></div>",
      kBase + "div{width:80px}i{float:left;width:30px;height:70px}#a,#b,#d,#f{line-clamp:2}#s,#b,#c,#e{overflow:scroll;scrollbar-width:none;height:10px}"
              "#b{padding-bottom:3px}#c{padding-bottom:50px}#d{display:inline-block;vertical-align:top}"
              "#g,#f{transform-style:preserve-3d;transform:translateX(1px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  auto scrolled = [&](const char * id) {
    GLAY_LogicalRect area{};
    EXPECT_TRUE(glay_fragment_scrolling_area(l.find(p.el(id)), &area));
    return glay_unit_to_px(area.size.block_size);
  };
  EXPECT_DOUBLE_EQ(scrolled("#s"), 20);
  EXPECT_DOUBLE_EQ(scrolled("#b"), 23);
  EXPECT_DOUBLE_EQ(scrolled("#c"), 70);
  EXPECT_DOUBLE_EQ(scrolled("#e"), 20);
}

// A float whose anchor is on a suppressed line is suppressed with it; one on the line before is not.
TEST(Clamp, AFloatOnASuppressedLineIsSuppressed) {
  Page p("<div id=a>aaaa <i id=f></i>bbbb cccc <i id=g></i>dddd</div>",
      kBase + "div{width:50px;line-clamp:2}i{float:right;width:5px;height:5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  std::vector<bool> got;
  for (size_t i = 0; i < glay_fragment_child_count(a); i++) {
    if (glay_fragment_box(glay_fragment_child(a, i))) {
      got.push_back(glay_fragment_child_suppressed(a, i));
    }
  }
  EXPECT_EQ(got, (std::vector<bool>{false, true}));
}

// "If, after displacing content to make room for the ellipsis and inserting the ellipsis, the content would be short enough
// for the line box to fit next to the float, the user agent must not shift the line box down": "bbbbbb" does not fit in the
// 50px beside the float; the ellipsis alone does. Where not even the ellipsis fits, the line does go below.
TEST(Clamp, TheEllipsisLineStaysBesideAFloatItFitsBeside) {
  Page p("<div id=a><i></i>aa bb cccccc dd</div><div id=b><i id=w></i>aa bb cccccc dd</div>",
      kBase + "div{width:80px;line-clamp:2}i{float:left;width:30px;height:40px}#w{width:75px;height:15px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  auto top = [&](const char * id) {
    const GLAY_Fragment * f = l.find(p.el(id));
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      if (!glay_fragment_box(glay_fragment_child(f, i)) && ellipsis_of(glay_fragment_child(f, i)).start >= 0) {
        return glay_unit_to_px(glay_fragment_child_offset(f, i).block_offset);
      }
    }
    return -1.0;
  };
  EXPECT_DOUBLE_EQ(top("#a"), 10);
  EXPECT_DOUBLE_EQ(H(l.find(p.el("#a"))), 20);
  EXPECT_DOUBLE_EQ(top("#b"), 25);
}

// The ellipsis takes in the forced break after it; an out-of-flow box before that break is asked about in the ellipsis's
// box, also after the paragraph was laid again with another cut.
TEST(Clamp, AnOutOfFlowBoxBeforeTheForcedBreakTheEllipsisTookIn) {
  Page p("<div class=lc><div class=pr>\n<span><div class=ab></div>\n</span></div>X</div>",
      "html{font:10px/10px Ahem} .lc{line-clamp:2} .pr{white-space:pre} .ab{position:absolute}", false, true);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
}
