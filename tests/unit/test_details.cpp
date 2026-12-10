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

// An HTML details (the HTML Standard's rendering, "The details and summary elements"): its first summary child, or its
// default summary, then its ::details-content, a box of its own holding every other child (CSS Pseudo 4, 9.4).

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using Key = std::pair<const void *, int>; // a node and a pseudo-element

// Every box of a layout, by node and pseudo-element, in the page's coordinates (the union of its fragments).
struct Laid {
  std::map<Key, std::vector<Rect>> rects;
  std::map<Key, std::string> text;
  std::map<Key, const GLAY_Box *> parent; // the box's parent box
  std::map<Key, const GLAY_Box *> box;
  std::map<Key, const GLAY_Fragment *> fragment; // the box's first fragment
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  Rect at(const void * n, int pseudo = GLAY_PSEUDO_NONE) const {
    auto it = rects.find(Key(n, pseudo));
    if (it == rects.end() || it->second.empty()) {
      return Rect{0, 0, 0, 0};
    }
    int64_t x0 = INT64_MAX, y0 = INT64_MAX, x1 = INT64_MIN, y1 = INT64_MIN;
    for (const Rect & r : it->second) {
      x0 = std::min<int64_t>(x0, r.x);
      y0 = std::min<int64_t>(y0, r.y);
      x1 = std::max<int64_t>(x1, (int64_t)r.x + r.w);
      y1 = std::max<int64_t>(y1, (int64_t)r.y + r.h);
    }
    return Rect{(int32_t)x0, (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0)};
  }
  bool has(const void * n, int pseudo = GLAY_PSEUDO_NONE) const {
    return rects.count(Key(n, pseudo)) != 0;
  }
  // The node and pseudo-element of the box a box is in.
  Key up(const void * n, int pseudo = GLAY_PSEUDO_NONE) const {
    auto it = parent.find(Key(n, pseudo));
    const GLAY_Box * b = it == parent.end() ? nullptr : it->second;
    while (b && glay_box_anonymous(b)) {
      b = glay_box_parent(b);
    }
    return b ? Key(glay_box_node(b), glay_box_pseudo(b)) : Key(nullptr, 0);
  }
};

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, Laid & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
    GLAY_LogicalSize sz = glay_fragment_size(k);
    Rect r{ox + glay_unit_to_raw(o.inline_offset), oy + glay_unit_to_raw(o.block_offset), glay_unit_to_raw(sz.inline_size),
        glay_unit_to_raw(sz.block_size)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b)) {
      Key key(glay_box_node(b), glay_box_pseudo(b));
      out.rects[key].push_back(r);
      out.parent[key] = glay_box_parent(b);
      out.box[key] = b;
      out.fragment.emplace(key, k);
      size_t n = 0;
      const char * t = glay_box_text(b, &n);
      if (t) {
        out.text[key] += std::string(t, n);
      }
    }
    collect(k, r.x, r.y, out);
  }
}

// The text of the boxes in a box, in tree order, but a ::marker's.
std::string text_in(const GLAY_Box * b) {
  std::string s;
  for (const GLAY_Box * k = b ? glay_box_first_child(b) : nullptr; k; k = glay_box_next_sibling(k)) {
    if (glay_box_pseudo(k) == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER || glay_box_pseudo(k) == GLAY_PSEUDO_MARKER) {
      continue;
    }
    size_t n = 0;
    const char * t = glay_box_text(k, &n);
    s += t ? std::string(t, n) : text_in(k);
  }
  return s;
}

void lay(Laid & out, Context & cx, const GLAY_Environment & env = viewport()) {
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(cx.c, &env, &out.result, &e);
  ASSERT_EQ(r, GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  collect(glay_layout_result_fragment(out.result), 0, 0, out);
}

const char * const kAhem = "body{font:20px/1 Ahem} summary{list-style:none}";

std::string sheet(const std::string & more) {
  return std::string(kAhem) + more;
}

std::string all(const Refused & r) {
  std::string s;
  for (const std::string & f : r.features) {
    s += "[" + f + "] ";
  }
  return s;
}

} // namespace

// The summary first, then the ::details-content's box, whose children are the details' others: the slot is a block box
// of the details, and the children are in it.
TEST(Details, TheSlotIsABoxBetweenTheSummaryAndTheContents) {
  Page p("<details open id=d><summary id=s></summary><div id=k></div><span id=t>ab</span></details>",
      sheet("#d{width:300px;padding:1px} #s{height:12px} #k{height:20px;margin-top:5px}"
            " #d::details-content{margin:6px 0 8px 10px;padding:4px 7px;border-left:3px solid;width:150px;height:70px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_EQ(l.at(p.el("#s")), R(1, 1, 300, 12));
  // The slot's margins do not collapse through the details' padding; its border box is 3 + 7 + 150 + 7 wide.
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT), R(11, 19, 167, 78));
  EXPECT_EQ(l.up(p.el("#k")), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
  EXPECT_EQ(l.up(p.el("#s")), Key(d, GLAY_PSEUDO_NONE));
  // #k's margin is inside the slot's padding: 19 + 4 + 5.
  EXPECT_EQ(l.at(p.el("#k")), R(21, 28, 150, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(21, 48, 40, 20));
  EXPECT_EQ(l.at(d), R(0, 0, 302, 1 + 12 + 6 + 78 + 8 + 1));
}

// A closed details: its ::details-content has `content-visibility: hidden` (the Standard's style attribute of the slot),
// so the contents make no boxes and the slot is sized as if empty, with its own edges.
TEST(Details, AClosedDetailsSkipsItsContentsAndKeepsTheSlotsEdges) {
  Page p("<details id=d><summary id=s>S</summary><div id=k></div></details><div id=z></div>",
      sheet("#d{width:200px} #k{height:30px} #z{height:2px} #d::details-content{padding:3px 5px;border:2px solid;margin:4px 0}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_FALSE(l.has(p.el("#k")));
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT), R(0, 24, 200, 10));
  // The slot's bottom margin collapses through the details' end, which has no padding or border.
  EXPECT_EQ(l.at(d), R(0, 0, 200, 20 + 4 + 10));
  EXPECT_EQ(l.at(p.el("#z")).y, px(38));
}

// What the details' children but the summary inherit, they inherit from the slot.
TEST(Details, TheContentsInheritFromTheSlot) {
  Page p("<details open id=d><summary id=s><span id=s1>AB</span></summary><span id=t>ABC</span></details>",
      sheet("#d{width:400px} #d::details-content{font-size:10px;line-height:15px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  EXPECT_EQ(l.at(p.el("#s1")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")).w, px(30));
  EXPECT_EQ(l.at(p.el("#t")).h, px(10));
  EXPECT_EQ(l.at(p.el("#d")).h, px(20 + 15));
}

// The slot's display is its own: flow-root, inline (beside an inline summary), contents (no box), none (nothing).
TEST(Details, TheSlotsDisplayIsItsOwn) {
  {
    Page p("<details open id=d><summary id=s></summary><div id=k></div></details>",
        sheet("#d{width:300px} #d::details-content{display:flow-root} #k{margin-top:10px;height:10px}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    // An independent formatting context: #k's margin stays inside it.
    EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_DETAILS_CONTENT), R(0, 0, 300, 20));
    EXPECT_EQ(l.at(p.el("#k")).y, px(10));
  }
  {
    Page p("<details open id=d><summary id=s>S</summary><span id=t>TT</span></details>",
        sheet("#d{width:300px} summary{display:inline} #d::details-content{display:inline}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#t")), R(20, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#d")).h, px(20));
  }
  {
    Page p("<details open id=d><summary id=s></summary><div id=k></div></details>",
        sheet("#d{width:300px} #d::details-content{display:contents} #k{height:7px}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_FALSE(l.has(p.el("#d"), GLAY_PSEUDO_DETAILS_CONTENT));
    EXPECT_EQ(l.up(p.el("#k")), Key(p.el("#d"), GLAY_PSEUDO_NONE));
    EXPECT_EQ(l.at(p.el("#k")), R(0, 0, 300, 7));
  }
  {
    Page p("<details open id=d><summary id=s></summary><div id=k></div></details>",
        sheet("#d{width:300px} #d::details-content{display:none} #k{height:9px}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_FALSE(l.has(p.el("#k")));
    EXPECT_EQ(l.at(p.el("#d")).h, px(0));
  }
}

// A slot that is a list item has its ::marker (CSS Lists 3, 3.1), `::details-content::marker`, which its selector styles:
// outside, so the slot's content is where it would be without it.
TEST(Details, AListItemSlotHasItsMarker) {
  Page p("<details open id=d><summary id=s></summary><div id=k></div></details>",
      sheet("#d{width:300px} #d::details-content{display:list-item} #d::details-content::marker{content:'M'} #k{height:9px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_DETAILS_CONTENT_MARKER)], "M");
  EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_MARKER), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
  EXPECT_FALSE(l.has(d, GLAY_PSEUDO_MARKER));
  EXPECT_EQ(l.at(p.el("#k")), R(0, 0, 300, 9));
}

// The slot's ::before and ::after (`::details-content::before`, CSS Pseudo 4, 9.4: an element-backed pseudo-element
// takes the pseudo-elements an element does) are its first and last children, inheriting from it; the details' own are
// around the summary and the slot. A list item one has its marker. A closed details skips the slot's contents, these
// with them.
TEST(Details, TheSlotHasItsBeforeAndAfter) {
  const std::string css = "#d{width:300px} #d::before{content:'x'} #d::after{content:'y'} #d::details-content{font-size:10px}"
                          " #d::details-content::before{content:'A';display:block}"
                          " #d::details-content::after{content:'BB';display:list-item;list-style:inside '*'} #k{height:7px}";
  Page p("<details open id=d><summary id=s style='display:block;height:5px'></summary><div id=k></div></details>",
      sheet(css));
  {
    Context cx(p);
    Laid l;
    lay(l, cx);
    const void * d = p.el("#d");
    // "x" (the details' ::before) on its own line, the summary, then the slot: its ::before, #k, its ::after.
    EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
    EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT), R(0, 25, 300, 27));
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), R(0, 25, 300, 10));
    EXPECT_EQ(l.at(p.el("#k")), R(0, 35, 300, 7));
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER), R(0, 42, 300, 10));
    EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER)], "*");
    EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER), Key(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER));
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_AFTER).y, px(52));
  }
  Page q("<details id=d><summary id=s style='display:block;height:5px'></summary><div id=k></div></details>", sheet(css));
  Context cx(q);
  Laid l;
  lay(l, cx);
  const void * d = q.el("#d");
  EXPECT_TRUE(l.has(d, GLAY_PSEUDO_DETAILS_CONTENT));
  EXPECT_FALSE(l.has(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE));
  EXPECT_FALSE(l.has(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER));
}

// A slot that is `display: contents` makes no box: its ::before and ::after are boxes of the details' content in its
// place; and in a slot that is an inline box, a block-level ::before makes it a block container's mixed content.
TEST(Details, TheSlotsBeforeAndAfterWhereItIsNoBlock) {
  {
    Page p("<details open id=d><summary id=s style='display:block;height:5px'></summary>k</details>",
        sheet("#d{width:300px} #d::details-content{display:contents} #d::details-content::before{content:'A';display:block}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    const void * d = p.el("#d");
    EXPECT_FALSE(l.has(d, GLAY_PSEUDO_DETAILS_CONTENT));
    EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), Key(d, GLAY_PSEUDO_NONE));
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), R(0, 5, 300, 20));
    EXPECT_EQ(l.at(d).h, px(45));
  }
  {
    Page p("<details open id=d><summary id=s style='display:inline'>S</summary>k</details>",
        sheet("#d{width:300px} #d::details-content{display:inline} #d::details-content::before{content:'A';display:block}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    const void * d = p.el("#d");
    // "S" and the slot's start on the first line, its block ::before on the second, "k" on the third.
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), R(0, 20, 300, 20));
    EXPECT_EQ(l.at(d).h, px(60));
  }
}

// A block-level ::before in a slot whose content is text makes it a block container of block-level boxes (CSS 2,
// 9.2.1.1): the ::before, then the text in an anonymous block box.
TEST(Details, ABlockBeforeInASlotOfTextMakesAnAnonymousBlock) {
  Page p("<details open id=d><summary id=s style='display:block;height:5px'></summary>kk</details>",
      sheet("#d{width:300px} #d::details-content::before{content:'A';display:block;height:7px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), R(0, 5, 300, 7));
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT), R(0, 5, 300, 27));
  EXPECT_EQ(l.at(d).h, px(32));
}

// A run-in ::before of the slot runs into the block box after it in the slot (CSS Display 3, 2.5).
TEST(Details, TheSlotsRunInBeforeRunsIn) {
  Page p("<details open id=d><summary id=s style='display:block;height:5px'></summary><div id=k>K</div></details>",
      sheet("#d{width:300px} #d::details-content{font-size:10px} #d::details-content::before{content:'R';display:run-in}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), Key(p.el("#k"), GLAY_PSEUDO_NONE));
  // In the slot's 10px font, which it inherits from the slot and not from the details.
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE).w, px(10));
}

// The slot has a ::first-line and a ::first-letter of its own, as an element-backed pseudo-element takes those an
// element does (CSS Pseudo 4, 9.4): `::details-content::first-line` styles the slot's first formatted line, which the
// details' own ::first-line, on the summary's, does not reach.
TEST(Details, TheSlotsFirstLineIsItsOwn) {
  Page p("<details open id=d><summary id=s>S</summary><span id=t>kk</span><br><span id=u>k</span></details>",
      sheet("#d{width:400px} #d::first-line{font-size:30px} #d::details-content::first-line{font-size:40px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 400, 30));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 30, 80, 40));
  EXPECT_EQ(l.at(p.el("#u")), R(0, 70, 20, 20));
}

// `::details-content::first-letter` is an inline box of the details and that pseudo-element, around the slot's first
// letter in the box that letter is in; the details' own ::first-letter is the summary's first letter.
TEST(Details, TheSlotsFirstLetterIsItsOwn) {
  Page p("<details open id=d><summary id=s>ab</summary><span id=t>kl</span></details>",
      sheet("#d{width:400px} #d::first-letter{font-size:30px} #d::details-content::first-letter{font-size:40px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
  EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_FIRST_LETTER)], "a");
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_FIRST_LETTER), R(0, 0, 30, 30));
  EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER)], "k");
  EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), Key(p.el("#t"), GLAY_PSEUDO_NONE));
  // The first line of the slot is 40px: the letter's 32px ascent and 8px descent, #t's text on the same baseline.
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), R(0, 30, 40, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 46, 60, 20));
}

// What the slot's ::first-line refuses is refused as the slot's, its node the details and its pseudo-element
// `::details-content::first-line`: here a text-wrap-mode, which the paragraph is made with.
TEST(Details, TheSlotsFirstLineRefusesAsTheSlots) {
  Page p("<details open id=d><summary id=s></summary>k</details>",
      sheet("#d::details-content::first-line{text-wrap-mode:nowrap}"));
  Context cx(p, false);
  Laid l;
  lay(l, cx);
  ASSERT_EQ(cx.refused.features.size(), 1u) << all(cx.refused);
  EXPECT_EQ(cx.refused.features[0], "::first-line: text-wrap-mode other than its element's (1b)");
  EXPECT_EQ(cx.refused.nodes[0], p.el("#d"));
  EXPECT_EQ(cx.refused.pseudos[0], GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE);
  {
    // A property layout-inline sets once for a paragraph.
    Page q("<details open id=d><summary id=s></summary>k</details>",
        sheet("#d::details-content::first-line{text-wrap-style:balance}"));
    Context cq(q, false);
    Laid m;
    lay(m, cq);
    ASSERT_EQ(cq.refused.features.size(), 1u) << all(cq.refused);
    EXPECT_EQ(cq.refused.features[0], "::first-line: text-wrap-style other than its element's (1b)");
    EXPECT_EQ(cq.refused.nodes[0], q.el("#d"));
    EXPECT_EQ(cq.refused.pseudos[0], GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE);
  }
  {
    // The same where a block in the slot has a ::first-line of its own, which nests in the slot's: what the two leave the
    // line is checked again, as the slot's (each place a refusal is found reports it).
    Page q("<details open id=d><summary id=s></summary><div id=k>k</div></details>",
        sheet("#d::details-content::first-line{text-wrap-style:balance} #k::first-line{color:blue}"));
    Context cq(q, false);
    Laid m;
    lay(m, cq);
    ASSERT_EQ(cq.refused.features.size(), 2u) << all(cq.refused);
    for (size_t i = 0; i < 2; i++) {
      EXPECT_EQ(cq.refused.features[i], "::first-line: text-wrap-style other than its element's (1b)");
      EXPECT_EQ(cq.refused.nodes[i], q.el("#d"));
      EXPECT_EQ(cq.refused.pseudos[i], GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE);
    }
  }
  {
    // The slot's first line is an outer block's too, and the styled tree cannot nest the two.
    Page q("<div id=o><details open id=d><summary id=s style=display:none></summary>k</details></div>",
        sheet("#o::first-line{color:red} #d::details-content::first-line{color:blue}"));
    GLAY_StyledTree t = *q.t();
    t.style_with_parents = nullptr;
    q.tree = &t;
    Context cq(q, false);
    Laid m;
    lay(m, cq);
    ASSERT_EQ(cq.refused.features.size(), 1u) << all(cq.refused);
    EXPECT_EQ(cq.refused.features[0], "::first-line on the first line of another block's ::first-line (the styled tree has "
                                      "no style_with_parents to nest them) (-)");
    EXPECT_EQ(cq.refused.nodes[0], q.el("#d"));
    EXPECT_EQ(cq.refused.pseudos[0], GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE);
  }
}

// The slot's ::first-letter is in its ::first-line, whose style it inherits (CSS Pseudo 4, 3.2), and an initial letter
// like a block's: a two-line drop cap, its cap height spanning two 20px lines (16px + 20px over 0.8 is 45px), its fragment
// carrying its laid-out line.
TEST(Details, TheSlotsFirstLetterIsInItsFirstLine) {
  {
    Page p("<details open id=d><summary id=s></summary><span id=t>kl</span></details>",
        sheet("#d{width:400px} #d::details-content::first-line{font-size:40px} #d::details-content::first-letter{color:red}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
    EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), R(0, 0, 40, 40));
  }
  {
    Page p("<details open id=d><summary id=s></summary>kl kl kl</details>",
        sheet("#d{width:200px} #d::details-content::first-letter{initial-letter:2}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    const void * d = p.el("#d");
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), R(0, 0, 45, 45));
    const GLAY_Fragment * f = l.fragment[Key(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER)];
    ASSERT_NE(f, nullptr);
    const char * text = nullptr;
    size_t n = 0;
    ASSERT_NE(glay__inline_fragment_letter(f, &text, &n), nullptr);
    EXPECT_EQ(std::string(text, n), "k");
  }
}

// The slot's first letter is an outer block's too: the slot's ::first-letter is nested inside the outer one (CSS Pseudo
// 4, 3.2), made from it, and is the slot's.
TEST(Details, TheSlotsFirstLetterNestsInAnOuterBlocks) {
  Page p("<div id=o><details open id=d><summary id=s style=display:none></summary><span id=t>kl</span></details></div>",
      sheet("#o{width:400px} #o::first-letter{font-size:30px} #d::details-content::first-letter{color:red}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
  EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER)], "k");
  EXPECT_FALSE(l.has(d, GLAY_PSEUDO_FIRST_LETTER));
  EXPECT_EQ(l.up(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), Key(p.el("#o"), GLAY_PSEUDO_FIRST_LETTER));
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), R(0, 0, 30, 30));
}

// A change that gives the slot a ::first-letter, or a ::first-line, generates it. The slot's content is a block, so
// nothing else about the change has its inline content generated again.
TEST(Details, AChangeThatGivesTheSlotAFirstLetterMakesIt) {
  Page p("<details open id=d><summary id=s></summary><div id=t>kl</div></details>",
      sheet("#d{width:400px} #d.x::details-content::first-letter{font-size:40px}"
            " #d.y::details-content::first-line{font-size:30px}"));
  Context cx(p);
  GMARK_Tree_Node * d = p.el("#d");
  {
    Laid l;
    lay(l, cx);
    EXPECT_FALSE(l.has(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER));
    EXPECT_EQ(l.at(p.el("#t")), R(0, 0, 400, 20));
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(d, nullptr, nullptr, "class", "x", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{d, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  {
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER), R(0, 0, 40, 40));
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(d, nullptr, nullptr, "class", "y", 1), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  lay(l, cx);
  EXPECT_FALSE(l.has(d, GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 0, 400, 30));
}

// A pseudo-class after ::details-content is the slot's state (CSS Pseudo 4, 9.4): markup derives :defined and
// :read-only, and :has-slotted while the details has a child other than its summary, and the caller adds the dynamic
// states through its element interface's backing_state (markup's adapter options), which layout reads in the styles
// markup computes.
TEST(Details, APseudoClassAfterTheSlotIsTheSlots) {
  const std::string css = "#d{width:400px} #d::details-content:defined{padding-left:1px}"
                          " #d::details-content:read-only{padding-top:2px} #d::details-content:has-slotted{padding-right:3px}"
                          " #d::details-content:hover{padding-left:7px}";
  {
    Page p("<details open id=d><summary id=s></summary><div id=k></div></details>", sheet(css));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#k")), R(1, 2, 396, 0));
  }
  {
    // A details with nothing but its summary: the slot has nothing slotted.
    Page p("<details open id=d><summary id=s>S</summary></details>", sheet(css));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_DETAILS_CONTENT), R(0, 20, 400, 2));
  }
  {
    GMARK_CSS_Markup_Options o{};
    o.backing_state = [](void *, const GMARK_Tree_Node *, GMARK_CSS_Backed_Pseudo pseudo) -> uint64_t {
      return pseudo == GMARK_CSS_BACKED_DETAILS_CONTENT ? GMARK_CSS_STATE_HOVER : 0;
    };
    Page p("<details open id=d><summary id=s></summary><div id=k></div></details>", sheet(css), false, false, nullptr, &o);
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#k")), R(7, 2, 390, 0));
  }
}

// A pseudo-class after a pseudo-element that is no element is that pseudo-element's state, which only the caller
// knows: its element interface's pseudo_state (markup's adapter options). Without it, nothing is hovered.
TEST(Details, APseudoElementsOwnStateIsTheCallers) {
  const std::string css = "#k::before{content:'';display:block;height:10px} #k::before:hover{height:30px}";
  {
    Page p("<div id=k></div>", sheet(css));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#k"), GLAY_PSEUDO_BEFORE).h, px(10));
  }
  GMARK_CSS_Markup_Options o{};
  o.pseudo_state = [](void *, const GMARK_Tree_Node *, const GMARK_CSS_Selector_List *, size_t) -> uint64_t {
    return GMARK_CSS_STATE_HOVER;
  };
  Page p("<div id=k></div>", sheet(css), false, false, nullptr, &o);
  Context cx(p);
  Laid l;
  lay(l, cx);
  EXPECT_EQ(l.at(p.el("#k"), GLAY_PSEUDO_BEFORE).h, px(30));
}

// No summary child: the default summary, a list item with the disclosure marker inside and the context's text, before
// the slot, which holds every child, text too.
TEST(Details, WithoutASummaryTheDefaultSummaryComesFirst) {
  Page p("<details open id=d><div id=k></div><span id=t>X</span></details>", sheet("#d{width:400px} #k{height:10px}"));
  {
    Context cx(p);
    Laid l;
    lay(l, cx);
    const void * d = p.el("#d");
    EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER)], "▾ ") << "disclosure-open: the details is open";
    EXPECT_EQ(l.at(d, GLAY_PSEUDO_DEFAULT_SUMMARY), R(0, 0, 400, 20));
    EXPECT_EQ(l.up(p.el("#k")), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
    EXPECT_EQ(l.at(p.el("#k")), R(0, 20, 400, 10));
    EXPECT_EQ(l.at(p.el("#t")).y, px(30));
    // The text is the context's: "Details" by default.
    EXPECT_EQ(text_in(l.box[Key(d, GLAY_PSEUDO_DEFAULT_SUMMARY)]), "Details");
  }
  {
    // The caller's text, and a closed details' marker.
    Page q("<details id=d><div id=k></div></details>", sheet("#d{width:400px}"));
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = q.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.details_summary = "Mehr";
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    ASSERT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
    Laid l;
    collect(glay_layout_result_fragment(res), 0, 0, l);
    const void * d = q.el("#d");
    EXPECT_EQ(text_in(l.box[Key(d, GLAY_PSEUDO_DEFAULT_SUMMARY)]), "Mehr");
    EXPECT_EQ(l.text[Key(d, GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER)], "▸ ");
    EXPECT_FALSE(l.has(q.el("#k")));
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// The first summary child is slotted first wherever it is; what comes before it, and a second summary, are in the slot
// in tree order.
TEST(Details, TheFirstSummaryIsSlottedFirst) {
  Page p("<details open id=d><span id=t1>ab</span><div id=k1></div><summary id=s1></summary><summary id=s2></summary></details>",
      sheet("#d{width:300px} #k1{height:10px} #s1{height:12px} #s2{display:block;height:5px}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_EQ(l.at(p.el("#s1")), R(0, 0, 300, 12));
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT), R(0, 12, 300, 20 + 10 + 5));
  EXPECT_EQ(l.at(p.el("#t1")), R(0, 12, 40, 20));
  EXPECT_EQ(l.at(p.el("#k1")).y, px(32));
  EXPECT_EQ(l.at(p.el("#s2")).y, px(42));
  EXPECT_EQ(l.up(p.el("#s2")), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
}

// A ::details-content that is a size container answers its contents' queries; the summary queries the details.
TEST(Details, ASlotThatIsAQueryContainerAnswersItsContents) {
  Page p("<details open id=d><summary id=s><span id=s1></span></summary><div id=k></div></details>",
      sheet("#d{container-type:inline-size;width:300px} #d::details-content{container-type:inline-size;padding:0 50px}"
            " #k{height:10px} #s1{display:block;height:5px}"
            " @container (width > 250px) { #k { width: 120px } #s1 { width: 30px } }"
            " @container (width <= 250px) { #k { width: 60px } }"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  EXPECT_EQ(l.at(p.el("#s1")).w, px(30));
  EXPECT_EQ(l.at(p.el("#k")), R(50, 5, 60, 10));
}

// A scroll-state query of the slot is answered from the caller's state of that box: the view source is told which.
TEST(Details, ASlotsScrollStateIsAskedOfTheSlot) {
  struct Source {
    const void * node = nullptr;
    int asked = -1;
    int snapped = -1;
  } src;
  Page p("<details open id=d><summary id=s></summary><div id=k></div><div id=m></div></details>",
      sheet("#d{width:300px} #d::details-content{container-type:scroll-state;overflow:auto;height:50px}"
            " #k{height:200px} #m{height:1px}"
            " @container scroll-state(scrollable: bottom) { #m { width: 40px } }"
            " @container scroll-state(snapped: y) { #m { height: 3px } }"));
  src.node = p.el("#d");
  GLAY_ViewSource v{};
  v.size = sizeof v;
  v.user = &src;
  v.state = [](void * user, const void * node, int pseudo, GLAY_ScrollState *) {
    auto * s = static_cast<Source *>(user);
    if (node == s->node) {
      s->asked = pseudo;
    }
    return false;
  };
  v.snapped = [](void * user, const void * node, int pseudo) -> uint32_t {
    auto * s = static_cast<Source *>(user);
    if (node == s->node) {
      s->snapped = pseudo;
    }
    return pseudo == GLAY_PSEUDO_DETAILS_CONTENT ? GMARK_CSS_SNAP_AXIS_Y : 0u;
  };
  GLAY_Environment env = viewport();
  env.view = &v;
  Context cx(p);
  Laid l;
  lay(l, cx, env);
  EXPECT_EQ(src.asked, (int)GLAY_PSEUDO_DETAILS_CONTENT);
  EXPECT_EQ(src.snapped, (int)GLAY_PSEUDO_DETAILS_CONTENT);
  EXPECT_EQ(l.at(p.el("#m")), R(0, 200, 40, 3));
}

// Opening the details is a change of its style: the slot and its contents are generated again.
TEST(Details, OpeningTheDetailsGeneratesTheContents) {
  Page p("<details id=d><summary id=s></summary><div id=k></div></details>", sheet("#d{width:300px} #k{height:10px}"));
  Context cx(p);
  {
    Laid l;
    lay(l, cx);
    EXPECT_FALSE(l.has(p.el("#k")));
  }
  GMARK_Tree_Node * d = p.el("#d");
  ASSERT_EQ(gmark_tree_element_set_attribute(d, nullptr, nullptr, "open", "", 0), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{d, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  lay(l, cx);
  EXPECT_EQ(l.at(p.el("#k")), R(0, 0, 300, 10));
}

// A change that gives the slot a ::before is a change of the details' style, which generates its children again, even
// where the slot makes no box of its own (`display: contents`) to find among them.
TEST(Details, AChangeThatGivesTheSlotABeforeGeneratesIt) {
  Page p("<details open id=d><summary id=s style='display:block;height:5px'></summary><div id=k></div></details>",
      sheet("#d{width:300px} #d::details-content{display:contents} #k{height:10px}"
            " #d.x::details-content::before{content:'A';display:block}"));
  Context cx(p);
  {
    Laid l;
    lay(l, cx);
    EXPECT_FALSE(l.has(p.el("#d"), GLAY_PSEUDO_DETAILS_CONTENT_BEFORE));
    EXPECT_EQ(l.at(p.el("#k")).y, px(5));
  }
  GMARK_Tree_Node * d = p.el("#d");
  ASSERT_EQ(gmark_tree_element_set_attribute(d, nullptr, nullptr, "class", "x", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{d, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  lay(l, cx);
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), R(0, 5, 300, 20));
  EXPECT_EQ(l.at(p.el("#k")).y, px(25));
}

// A run-in summary goes into the first inline formatting context of the block box after it, the slot, when that
// establishes no independent formatting context: here #k's, inside the slot.
TEST(Details, ARunInSummaryRunsIntoTheSlot) {
  Page p("<details open id=d><summary id=s>S</summary><div id=k>K</div></details>",
      sheet("#d{width:300px} #s{display:run-in}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d");
  EXPECT_EQ(l.up(p.el("#s")), Key(p.el("#k"), GLAY_PSEUDO_NONE));
  EXPECT_EQ(l.up(p.el("#k")), Key(d, GLAY_PSEUDO_DETAILS_CONTENT));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 20, 20));
  EXPECT_EQ(l.at(d).h, px(20));
}

// A details that is an inline box directly in a ruby box is inlinified, and inlinifies its in-flow children in turn (CSS
// Display 3, 2.7): its summary, its ::details-content and its default summary are inline boxes, as markup computes them.
TEST(Details, InARubyTheShadowBoxesAreInlinified) {
  Page p("<ruby><details open id=d><summary id=s>S</summary>x</details><details open id=e>y</details><rt>r</rt></ruby>",
      sheet("#d, #e{display:inline}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  const void * d = p.el("#d"), * e = p.el("#e");
  EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 20, 20));
  EXPECT_EQ(l.at(d, GLAY_PSEUDO_DETAILS_CONTENT), R(20, 20, 20, 20));
  EXPECT_EQ(l.at(e, GLAY_PSEUDO_DEFAULT_SUMMARY).y, px(20));
  EXPECT_EQ(l.at(e, GLAY_PSEUDO_DETAILS_CONTENT).y, px(20));
  EXPECT_EQ(l.at(e, GLAY_PSEUDO_DEFAULT_SUMMARY).h, px(20));
}

// On a ::first-line, what the slot's children inherit, they inherit from the slot's style there: the slot is made with
// the line's style as its first-line parent, and they with the slot's, whether the slot is an inline box or none.
TEST(Details, OnAFirstLineTheContentsInheritThroughTheSlot) {
  for (const char * display : {"inline", "contents"}) {
    Page p("<details open id=d><summary id=s>S</summary><span id=t>TT</span></details>",
        sheet(std::string("#d{width:400px} summary{display:inline} #d::first-line{font-size:40px}"
                          " #d::details-content{line-height:1;display:") +
            display + "}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#s")).w, px(40)) << display;
    EXPECT_EQ(l.at(p.el("#t")).w, px(80)) << display;
  }
  {
    // The slot's own font size, which the ::first-line does not set, is what its children inherit there.
    Page p("<details open id=d><summary id=s>S</summary><span id=t>TT</span></details>",
        sheet("#d{width:400px} summary{display:inline} #d::first-line{letter-spacing:1px}"
              " #d::details-content{display:contents;font-size:10px}"));
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_EQ(l.at(p.el("#t")).w, px(22));
  }
}

// The slot is an element of the details' shadow tree: its counter properties apply, and its counters are in scope for
// its children (CSS Lists 3, 4.4).
TEST(Details, TheSlotsCountersReachItsChildren) {
  Page p("<details open id=d><summary id=s></summary><div id=k></div></details>",
      sheet("#d{width:400px} #d::details-content{counter-reset:x 5} #k::before{content:counter(x)}"));
  Context cx(p);
  Laid l;
  lay(l, cx);
  EXPECT_EQ(l.text[Key(p.el("#k"), GLAY_PSEUDO_BEFORE)], "5");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
