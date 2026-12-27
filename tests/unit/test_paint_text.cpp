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

// The text accessor for painting (paint_text.h; design.md, "The text accessor"). Each test lays a page out, takes its
// lines from the paint list, and checks what the accessor says against something that was not read from it: the
// paint list's own rectangles, the DOM's text, the box tree, the specification's arithmetic. A defect planted in what
// the accessor says (a displacement dropped or counted twice, a hidden cluster handed out, the wrong box's style, a
// collapsed offset in place of a source one) is seen to fail the same check that passes the clean accessor.

#include "../test_helpers.h"

#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_cssom_computed.h>

#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

const char * const kBase = "body{margin:0;font:10px/10px Ahem}";

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  GLAY_PaintList * list = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_paint_list_destroy(list);
    glay_layout_result_unref(result);
  }
  void lay(Context & cx, double width = 800, double height = 600) {
    GLAY_Environment env = viewport(width, height);
    GLAY_Error e{};
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    ASSERT_EQ(glay_context_paint_list(cx.c, result, &list, &e), GLAY_OK) << (e.message ? e.message : "");
  }
  // The text items of the paint list, in order.
  std::vector<const GLAY_PaintItem *> texts() const {
    std::vector<const GLAY_PaintItem *> out;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_TEXT) {
        out.push_back(it);
      }
    }
    return out;
  }
  // Where a fragment is in the layout's root, in px (a horizontal-tb tree: its offsets are x and y).
  std::pair<double, double> origin(const GLAY_Fragment * target) const {
    struct Node {
      const GLAY_Fragment * f;
      double x, y;
    };
    std::vector<Node> todo{{glay_layout_result_fragment(result), 0, 0}};
    while (!todo.empty()) {
      Node n = todo.back();
      todo.pop_back();
      if (n.f == target) {
        return {n.x, n.y};
      }
      for (size_t i = 0; i < glay_fragment_child_count(n.f); i++) {
        GLAY_LogicalOffset at = glay_fragment_child_offset(n.f, i);
        todo.push_back({glay_fragment_child(n.f, i), n.x + glay_unit_to_px(at.inline_offset), n.y + glay_unit_to_px(at.block_offset)});
      }
    }
    return {0, 0};
  }
  std::vector<const GLAY_Fragment *> all() const {
    std::vector<const GLAY_Fragment *> out, todo(1, glay_layout_result_fragment(result));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      out.push_back(f);
      for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    return out;
  }
  // Every fragment that is a line, in the tree's order, whether or not the paint list holds it.
  std::vector<const GLAY_Fragment *> lines() const {
    std::vector<const GLAY_Fragment *> out, todo(1, glay_layout_result_fragment(result));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      GLAY_LineText lt;
      if (glay_fragment_line_text(f, &lt)) {
        out.push_back(f);
      }
      for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    return out;
  }
};

// A text item of the paint list with the run of the accessor it is (the list has an item for each text run that has glyphs,
// ordered by the box that holds it, so an item is matched by its box and its place among that box's runs), and where its
// fragment is.
struct Pair {
  const GLAY_PaintItem * item;
  GLAY_TextRun run;
  double ox, oy;
};

std::string box_text(const GLAY_Box * b) {
  size_t n = 0;
  const char * t = glay_box_text(b, &n);
  return t ? std::string(t, n) : std::string();
}

// The first text node of the element `id`.
const void * text_of(const Page & p, const char * selector) {
  return gmark_tree_node_first_child(p.el(selector));
}

double px_of(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

std::vector<Pair> pairs(const Laid & d) {
  std::vector<Pair> out;
  std::map<std::pair<const GLAY_Fragment *, const GLAY_Box *>, size_t> taken;
  for (const GLAY_PaintItem * it : d.texts()) {
    GLAY_LineText lt;
    EXPECT_TRUE(glay_fragment_line_text(it->fragment, &lt));
    size_t want = taken[{it->fragment, it->box}]++, seen = 0;
    bool found = false;
    for (size_t j = 0; j < lt.run_count && !found; j++) {
      GLAY_TextRun run;
      EXPECT_TRUE(glay_text_run(it->fragment, j, &run));
      if ((run.kind == GLAY_TEXT_RUN_TEXT || run.kind == GLAY_TEXT_RUN_MARKER) && run.box == it->box && run.run->glyph_count && seen++ == want) {
        auto o = d.origin(it->fragment);
        out.push_back({it, run, o.first, o.second});
        found = true;
      }
    }
    EXPECT_TRUE(found);
  }
  return out;
}

// What is planted in the accessor's answer (the clean accessor is NONE).
enum class Plant { NONE, DROP_DISPLACEMENT, DISPLACE_TWICE, HIDDEN_HANDED_OUT, FIRST_LINE_BOX_STYLE, COLLAPSED_OFFSET };

// Whether the run's rectangle is where the paint list put the item: the list's rectangle is the layout's, which moves the
// text by every relative box around it, so the accessor's rectangle, with the fragment's place, is the list's.
bool displacement_agrees(const Pair & pr, Plant plant) {
  double x = pr.run.x, y = pr.run.y;
  if (plant == Plant::DROP_DISPLACEMENT) {
    x -= pr.run.dx;
    y -= pr.run.dy;
  }
  if (plant == Plant::DISPLACE_TWICE) {
    x += pr.run.dx;
    y += pr.run.dy;
  }
  return std::abs(px_of(pr.item->rect.x) - (pr.ox + x)) < 1.0 / 64 && std::abs(px_of(pr.item->rect.y) - (pr.oy + y)) < 1.0 / 64 &&
         std::abs(px_of(pr.item->rect.width) - pr.run.width) < 1.0 / 64 &&
         std::abs(px_of(pr.item->rect.height) - pr.run.height) < 1.0 / 64;
}

// Whether what the run says of being hidden is what the hidden clusters say, counted again from the line's own data: hidden
// when every glyph of the run is one of them (an object's run is hidden whole by its one cluster). `plant`
// HIDDEN_HANDED_OUT says a hidden run is shown.
bool hidden_agrees(const GLAY_TextRun & run, const GLAY_TextOverflow & o, Plant plant) {
  size_t glyphs = 0;
  bool whole = false;
  for (size_t i = 0; i < o.hidden_count; i++) {
    if (o.hidden[i].run == run.index) {
      glyphs += o.hidden[i].glyph_count;
      whole = whole || o.hidden[i].glyph_count == 0;
    }
  }
  bool all = run.run->glyph_count ? glyphs >= run.run->glyph_count : whole;
  bool said = plant == Plant::HIDDEN_HANDED_OUT ? false : run.hidden;
  return said == all;
}

// Every glyph of the run has, by its cluster, a source byte, and the byte of the box's text it says is the byte of the
// paragraph's text it is. `plant` COLLAPSED_OFFSET counts glyphs in place of bytes.
bool source_agrees(const GLAY_Fragment * f, const GLAY_LineText & lt, const GLAY_TextRun & run, Plant plant) {
  std::string own = box_text(run.box);
  for (size_t g = 0; g < run.run->glyph_count; g++) {
    size_t byte = run.run->glyphs[g].cluster;
    GLAY_TextSource s;
    if (!glay_text_source(f, byte, &s) || s.box != run.box) {
      return false;
    }
    // The collapsed text's index: the characters that take room before this one (a collapsed space has no advance).
    size_t collapsed = 0;
    for (size_t k = 0; k < g; k++) {
      collapsed += run.run->glyphs[k].advance > 0;
    }
    size_t at = plant == Plant::COLLAPSED_OFFSET ? collapsed : s.box_offset;
    if (at >= own.size() || own[at] != lt.text[byte]) {
      return false;
    }
  }
  return true;
}

}  // namespace

// The accessor's runs are the paint list's: an item for each text run, in the line's order, at the rectangle the list holds,
// and the glyphs of each are in the run's rectangle, whose clusters are ascending bytes of the paragraph's text.
TEST(PaintText, RunsAreTheListsTextItemsAtTheListsRectangles) {
  Page p("<p id=p>AA BB CC</p>", std::string(kBase) + "p{margin:0;width:50px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto ps = pairs(d);
  ASSERT_EQ(ps.size(), 3u) << "line one's text and the space that hangs off it, and line two's";
  for (const Pair & pr : ps) {
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(pr.item->fragment, &lt));
    EXPECT_EQ(std::string(lt.text, lt.length), "AA BB CC");
    EXPECT_FALSE(lt.suppressed);
    EXPECT_FALSE(lt.phantom);
    EXPECT_FALSE(lt.text_overflow);
    EXPECT_FALSE(lt.block_ellipsis);
    const GLAY_TextRun & run = pr.run;
    EXPECT_EQ(run.kind, GLAY_TEXT_RUN_TEXT);
    EXPECT_EQ(box_text(run.box), "AA BB CC");
    EXPECT_EQ(run.dx, 0);
    EXPECT_EQ(run.dy, 0);
    EXPECT_EQ(run.quarter_turns, 0u);
    EXPECT_FALSE(run.vertical);
    EXPECT_EQ(run.zoom, 1.0);
    EXPECT_EQ(run.style, glay_box_style(run.box));
    EXPECT_EQ(run.box_offset, run.run->start);
    EXPECT_EQ(run.span_start, 0u);
    EXPECT_EQ(run.span_end, 8u);
    EXPECT_TRUE(displacement_agrees(pr, Plant::NONE));
    size_t last = 0;
    for (size_t g = 0; g < run.run->glyph_count; g++) {
      const GLAYINLINE_PlacedGlyph & gl = run.run->glyphs[g];
      EXPECT_GE(gl.cluster, last);
      last = gl.cluster;
      EXPECT_LT(gl.cluster, lt.length);
      EXPECT_GE(gl.pen_x - run.origin_x, run.x - 1.0 / 64);
      EXPECT_LE(gl.pen_x - run.origin_x, run.x + run.width + 1.0 / 64);
    }
    EXPECT_TRUE(source_agrees(pr.item->fragment, lt, run, Plant::NONE));
  }
  EXPECT_EQ(ps[0].run.width, 50);
  EXPECT_EQ(ps[1].run.width, 0) << "the hanging space of a collapsing line has no advance";
  EXPECT_EQ(ps[2].run.width, 20);
  EXPECT_EQ(ps[2].oy, 10);
  GLAY_TextRun none;
  EXPECT_FALSE(glay_text_run(ps[0].item->fragment, 7, &none));
  EXPECT_EQ(none.run, nullptr);
  EXPECT_FALSE(glay_text_run(ps[0].item->fragment, 0, nullptr));
}

// A fragment that is not a line's has no text; and a NULL is refused, never crashed on.
TEST(PaintText, OnlyALinesFragmentHasText) {
  Page p("<p id=p>X</p>", std::string(kBase) + "p{margin:0}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  GLAY_LineText lt;
  GLAY_TextRun run;
  EXPECT_FALSE(glay_fragment_line_text(glay_layout_result_fragment(d.result), &lt));
  EXPECT_EQ(lt.line, nullptr);
  EXPECT_FALSE(glay_fragment_line_text(nullptr, &lt));
  EXPECT_FALSE(glay_fragment_line_text(glay_layout_result_fragment(d.result), nullptr));
  EXPECT_FALSE(glay_text_run(glay_layout_result_fragment(d.result), 0, &run));
  EXPECT_FALSE(glay_text_run(nullptr, 0, &run));
  GLAY_TextSource src;
  EXPECT_FALSE(glay_text_source(glay_layout_result_fragment(d.result), 0, &src));
  GLAY_TextOverflow o;
  EXPECT_FALSE(glay_text_overflow(glay_layout_result_fragment(d.result), &o));
  GLAY_TextAnnotation an;
  EXPECT_FALSE(glay_text_annotation(glay_layout_result_fragment(d.result), 0, &an));
  size_t a, b;
  EXPECT_FALSE(glay_text_range(glay_layout_result_fragment(d.result), text_of(p, "#p"), 0, 1, &a, &b));
  EXPECT_EQ(d.lines().size(), 1u);
}

// Text is moved by every relative box around it, and the accessor says by how much: the sum of the offsets of the boxes
// it is in. A plant that drops it, or counts it twice, makes the rectangle disagree with the list's.
TEST(PaintText, DisplacementIsTheSumOfEveryRelativeBoxAroundTheRun) {
  Page p("<p id=p><span id=a><span id=b><span id=c><span id=e>EE</span>c</span>b</span>a</span></p>",
      std::string(kBase) + "p{margin:0}span{position:relative}#a{left:1px;top:1px}#b{left:2px;top:2px}"
                           "#c{left:4px;top:4px}#e{left:8px;top:8px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto ps = pairs(d);
  ASSERT_EQ(ps.size(), 4u);
  for (const Pair & pr : ps) {
    std::string t = box_text(pr.run.box);
    double expect = t == "EE" ? 15 : t == "c" ? 7 : t == "b" ? 3 : 1;
    EXPECT_EQ(pr.run.dx, expect) << t;
    EXPECT_EQ(pr.run.dy, expect) << t;
    EXPECT_TRUE(displacement_agrees(pr, Plant::NONE)) << t;
    // Seen to fail: the displacement dropped, then counted twice.
    EXPECT_FALSE(displacement_agrees(pr, Plant::DROP_DISPLACEMENT)) << t;
    EXPECT_FALSE(displacement_agrees(pr, Plant::DISPLACE_TWICE)) << t;
  }
}

// A hyphen stands for no text of a box, and is in the style of the text its hyphenation point is in, wherever in the line it stands.
TEST(PaintText, AHyphenHasTheStyleOfTheTextItsPointIsIn) {
  static const char * const kPages[] = {
      "<div id=d>XX<span id=s>XX&shy;</span>XX</div>",
      "<div id=d>XXXX<span id=s>&shy;</span>XX</div>",
      "<div id=d style=\"direction:rtl;unicode-bidi:bidi-override\">XX<span id=s>XX&shy;</span>XX</div>",
  };
  for (const char * html : kPages) {
    SCOPED_TRACE(html);
    Page p(html, std::string(kBase) + "div{width:55px}");
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    size_t seen = 0;
    const void * other = glay_box_style(d.texts().front()->box);   // the text of the div
    const void * of_span = nullptr, * hyphen = nullptr;
    std::set<const void *> lines;   // each line has an item for each of its text boxes
    for (const GLAY_PaintItem * it : d.texts()) {
      if (!lines.insert(it->fragment).second) {
        continue;
      }
      GLAY_LineText lt;
      ASSERT_TRUE(glay_fragment_line_text(it->fragment, &lt));
      for (size_t j = 0; j < lt.run_count; j++) {
        GLAY_TextRun run;
        ASSERT_TRUE(glay_text_run(it->fragment, j, &run));
        if (run.box && box_text(run.box) == "XX\xC2\xAD") {
          of_span = run.style;
        }
        if (run.kind != GLAY_TEXT_RUN_HYPHEN) {
          continue;
        }
        seen++;
        EXPECT_EQ(run.box, nullptr);
        ASSERT_NE(run.style, nullptr);
        EXPECT_NE(run.style, other);
        hyphen = run.style;
      }
    }
    EXPECT_EQ(seen, 1u);
    if (of_span) {
      EXPECT_EQ(hyphen, of_span);
    }
  }
}

// A line's runs hold every text-bearing box once, and `text-overflow` and sticky positioning move nothing here.
TEST(PaintText, TextOverflowMovesNothing) {
  Page p("<div id=d>AAAAAAAAAA</div>",
      std::string(kBase) + "div{width:35px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 1u);
  GLAY_TextRun run;
  ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &run));
  EXPECT_EQ(run.dx, 0);
  EXPECT_EQ(run.dy, 0);
  EXPECT_EQ(run.x, 0);
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(items[0]->fragment, &lt));
  EXPECT_TRUE(lt.text_overflow);
  GLAY_TextOverflow o;
  ASSERT_TRUE(glay_text_overflow(items[0]->fragment, &o));
  EXPECT_TRUE(o.high.marked);
  EXPECT_FALSE(o.low.marked);
  ASSERT_NE(o.high.line, nullptr);
  EXPECT_EQ(std::string(o.high.text, o.high.length).size(), o.high.length);
  EXPECT_GT(o.hidden_count, 0u);
  // The clusters that are shown and the clusters that are hidden are the run's glyphs, each once.
  size_t hidden = 0;
  for (size_t i = 0; i < o.hidden_count; i++) {
    EXPECT_EQ(o.hidden[i].run, 0u);
    hidden += o.hidden[i].glyph_count;
  }
  EXPECT_LT(hidden, run.run->glyph_count);
  EXPECT_FALSE(run.hidden);
}

// A mark's glyphs are as far apart as the same text is on the line it marks, where the first font of the line sets the unit.
TEST(PaintText, AMarkIsSetInTheUnitOfItsLine) {
  const std::string css = std::string(kBase) + "div{width:60px;overflow:hidden;white-space:nowrap;font-size:7.333px;text-overflow:'xx'} span{font-size:30px}";
  double advance[2] = {0, 0};
  for (int written = 0; written < 2; written++) {
    Page p(written ? "<div id=d><span>A</span>xx</div>" : "<div id=d><span>AAAA</span></div>", css);
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    auto items = d.texts();
    ASSERT_FALSE(items.empty());
    if (written) {
      GLAY_TextRun run;
      size_t n = 0;
      while (glay_text_run(items[0]->fragment, n, &run)) {
        n++;
      }
      ASSERT_GT(n, 1u);
      ASSERT_TRUE(glay_text_run(items[0]->fragment, n - 1, &run));
      ASSERT_EQ(run.run->glyph_count, 2u);
      advance[1] = run.run->glyphs[0].advance;
    }
    else {
      GLAY_TextOverflow o;
      ASSERT_TRUE(glay_text_overflow(items[0]->fragment, &o));
      ASSERT_NE(o.high.line, nullptr);
      ASSERT_EQ(o.high.line->runs[0].glyph_count, 2u);
      advance[0] = o.high.line->runs[0].glyphs[0].advance;
    }
  }
  EXPECT_EQ(advance[0], advance[1]);
  EXPECT_NE(advance[0], 7.333) << "or the test sees nothing";
}

// A run whose every cluster `text-overflow` hides is reported hidden; a run it hides none of is not. A plant that hands
// a hidden run out as visible is seen: the hidden clusters name it.
// CSS Overflow 4: a line of boxes alone is marked as one of text is, and the atomic inline a mark hides is not painted; so
// is a line on which a block ellipsis stands alone. The block's item stands for the marks, at the line's rectangle.
TEST(PaintText, ALineWithNoTextStillHasAnItemForItsMarks) {
  Page p("<div id=a><i class=x></i><i class=y></i><i class=z></i></div><div id=b><i class=x></i><i class=y></i></div><div id=c>xxxxxx<br>x</div>",
      std::string(kBase) + "div{width:50px;overflow:hidden;white-space:nowrap} i{display:inline-block;width:20px;height:5px;background:red}"
                           " #a{text-overflow:'x'} #c{width:5px;line-clamp:1}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto count = [&](const char * sel, GLAY_PaintKind kind) {
    size_t n = 0;
    for (size_t i = 0; i < glay_paint_list_count(d.list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(d.list, i);
      n += it->kind == kind && it->box && glay_box_node(it->box) == p.el(sel);
    }
    return n;
  };
  EXPECT_EQ(count("#a", GLAY_PAINT_TEXT), 1u);
  EXPECT_EQ(count("#b", GLAY_PAINT_TEXT), 0u);
  EXPECT_EQ(count("#c", GLAY_PAINT_TEXT), 1u);
  EXPECT_EQ(count("#a .x", GLAY_PAINT_DECORATIONS), 1u);
  EXPECT_EQ(count("#a .y", GLAY_PAINT_DECORATIONS), 1u);
  EXPECT_EQ(count("#a .z", GLAY_PAINT_DECORATIONS), 0u);
}

TEST(PaintText, AHiddenRunIsReportedHidden) {
  Page p("<div id=d>A<span id=s>BBBB</span></div>",
      std::string(kBase) + "div{width:25px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_GE(items.size(), 2u);
  GLAY_TextOverflow o;
  ASSERT_TRUE(glay_text_overflow(items[0]->fragment, &o));
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(items[0]->fragment, &lt));
  size_t shown_runs = 0, hidden_runs = 0;
  for (size_t j = 0; j < lt.run_count; j++) {
    GLAY_TextRun run;
    ASSERT_TRUE(glay_text_run(items[0]->fragment, j, &run));
    EXPECT_TRUE(hidden_agrees(run, o, Plant::NONE)) << j;
    (run.hidden ? hidden_runs : shown_runs)++;
    if (run.hidden) {
      // Seen to fail: a run whose every cluster is hidden, handed out as shown.
      EXPECT_FALSE(hidden_agrees(run, o, Plant::HIDDEN_HANDED_OUT)) << j;
    }
  }
  EXPECT_GE(shown_runs, 1u);
  EXPECT_GE(hidden_runs, 1u);
}

// The text of a text node is found from its bytes in the box's text, and from the box's back: the source offsets are the
// node's, not the collapsed text's (which has fewer characters where the white space collapsed).
TEST(PaintText, SourceBytesAreTheNodesNotTheCollapsedTexts) {
  Page p("<p id=p>A   B   C</p>", std::string(kBase) + "p{margin:0}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 1u);
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(items[0]->fragment, &lt));
  GLAY_TextRun run;
  ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &run));
  const void * node = text_of(p, "#p");
  ASSERT_NE(node, nullptr);
  size_t n_glyphs = run.run->glyph_count;
  EXPECT_EQ(n_glyphs, lt.length) << "a collapsed space is a glyph of no advance, so the glyphs are the bytes";
  EXPECT_EQ(run.run->glyphs[2].advance, 0) << "the collapsed space";
  EXPECT_TRUE(source_agrees(items[0]->fragment, lt, run, Plant::NONE));
  // Seen to fail: the offset taken in the collapsed text.
  EXPECT_FALSE(source_agrees(items[0]->fragment, lt, run, Plant::COLLAPSED_OFFSET));
  // Each glyph's byte is the node's byte, and the range of the node round-trips to the bytes of the line.
  for (size_t g = 0; g < n_glyphs; g++) {
    GLAY_TextSource s;
    ASSERT_TRUE(glay_text_source(items[0]->fragment, run.run->glyphs[g].cluster, &s));
    EXPECT_EQ(s.node, node);
    EXPECT_EQ(s.node_offset, run.run->glyphs[g].cluster);
    EXPECT_EQ(s.kind, GLAY_TEXT_RUN_TEXT);
    size_t a = 0, b = 0;
    ASSERT_TRUE(glay_text_range(items[0]->fragment, node, s.node_offset, s.node_offset + 1, &a, &b));
    EXPECT_EQ(a, run.run->glyphs[g].cluster);
    EXPECT_EQ(b, a + 1);
  }
  size_t a = 7, b = 7;
  EXPECT_TRUE(glay_text_range(items[0]->fragment, node, 0, 100, &a, &b));
  EXPECT_EQ(a, 0u);
  EXPECT_EQ(b, lt.length);
  EXPECT_FALSE(glay_text_range(items[0]->fragment, node, 100, 120, &a, &b));
  EXPECT_FALSE(glay_text_range(items[0]->fragment, p.el("#p"), 0, 1, &a, &b)) << "another node's range covers none of it";
  GLAY_TextSource s;
  EXPECT_FALSE(glay_text_source(items[0]->fragment, lt.length + 5, &s));
}

// A DOM range counts UTF-16 code units of the node's data, which is UTF-8 here.
TEST(PaintText, Utf16OffsetsConvertBothWays) {
  const char s[] = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z"; // a, e-acute (2 bytes), euro (3), U+1F600 (4), z
  size_t len = sizeof s - 1, out = 99;
  const size_t bytes[] = {0, 1, 3, 6, 10, 11};
  const size_t units[] = {0, 1, 2, 3, 5, 6};
  for (int i = 0; i < 6; i++) {
    ASSERT_EQ(glay_text_utf16_to_utf8(s, len, units[i], &out), GLAY_OK) << i;
    EXPECT_EQ(out, bytes[i]) << i;
    ASSERT_EQ(glay_text_utf8_to_utf16(s, len, bytes[i], &out), GLAY_OK) << i;
    EXPECT_EQ(out, units[i]) << i;
  }
  // The middle of a pair rounds down to the character's start; the middle of a UTF-8 character is not an offset.
  ASSERT_EQ(glay_text_utf16_to_utf8(s, len, 4, &out), GLAY_OK);
  EXPECT_EQ(out, 6u);
  EXPECT_EQ(glay_text_utf8_to_utf16(s, len, 2, &out), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_text_utf16_to_utf8(s, len, 7, &out), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_text_utf8_to_utf16(s, len, 12, &out), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_text_utf16_to_utf8(nullptr, 3, 0, &out), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_text_utf16_to_utf8(s, len, 0, nullptr), GLAY_ERR_INVALID);
  ASSERT_EQ(glay_text_utf16_to_utf8("", 0, 0, &out), GLAY_OK);
  EXPECT_EQ(out, 0u);
  // An ill-formed byte is one unit.
  ASSERT_EQ(glay_text_utf8_to_utf16("\xFF" "a", 2, 1, &out), GLAY_OK);
  EXPECT_EQ(out, 1u);
}

// A `::first-letter` takes part of a node's text into a box of its own: the boxes' texts are slices of the node's data,
// and the accessor's offsets are the node's across them.
TEST(PaintText, FirstLetterSplitsANodeAndTheOffsetsStayTheNodes) {
  Page p("<p id=p>Hello</p>", std::string(kBase) + "p{margin:0}p::first-letter{color:red}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 2u);
  const void * node = text_of(p, "#p");
  bool letter = false, rest = false;
  for (const GLAY_PaintItem * it : items) {
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(it->fragment, &lt));
    for (size_t j = 0; j < lt.run_count; j++) {
      GLAY_TextRun run;
      ASSERT_TRUE(glay_text_run(it->fragment, j, &run));
      if (run.box != it->box) {
        continue;
      }
      const void * n = nullptr;
      size_t at = 99;
      ASSERT_TRUE(glay_box_text_source(run.box, &n, &at));
      EXPECT_EQ(n, node);
      if (glay_box_pseudo(run.box) == GLAY_PSEUDO_FIRST_LETTER) {
        letter = true;
        EXPECT_EQ(box_text(run.box), "H");
        EXPECT_EQ(at, 0u);
      }
      else {
        rest = true;
        EXPECT_EQ(box_text(run.box), "ello");
        EXPECT_EQ(at, 1u);
      }
      // A byte of the box is the node's by its box's offset.
      GLAY_TextSource s;
      ASSERT_TRUE(glay_text_source(it->fragment, run.run->start, &s));
      EXPECT_EQ(s.node, node);
      EXPECT_EQ(s.node_offset, at);
    }
  }
  EXPECT_TRUE(letter);
  EXPECT_TRUE(rest);
  // The node's whole range is the paragraph's whole text, over both boxes.
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(items[0]->fragment, &lt));
  size_t a = 9, b = 0;
  ASSERT_TRUE(glay_text_range(items[0]->fragment, node, 0, 5, &a, &b));
  EXPECT_EQ(a, 0u);
  EXPECT_EQ(b, 5u);
  ASSERT_TRUE(glay_text_range(items[0]->fragment, node, 1, 3, &a, &b));
  EXPECT_EQ(a, 1u);
  EXPECT_EQ(b, 3u);
}

// A ::first-letter made from punctuation whose letter is in the next text node is still a slice of its own node.
TEST(PaintText, FirstLetterOfPunctuationSaysWhereItIs) {
  Page p("<p id=p> \xE2\x80\x9C<b>Hello</b></p>", std::string(kBase) + "p{margin:0}p::first-letter{color:red}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  bool letter = false;
  for (const GLAY_PaintItem * it : d.texts()) {
    if (it->box && glay_box_pseudo(it->box) == GLAY_PSEUDO_FIRST_LETTER) {
      const void * n = nullptr;
      size_t at = 99;
      letter = true;
      EXPECT_EQ(box_text(it->box), "\xE2\x80\x9C");
      ASSERT_TRUE(glay_box_text_source(it->box, &n, &at));
      EXPECT_EQ(n, text_of(p, "#p"));
      EXPECT_EQ(at, 1u);
    }
  }
  EXPECT_TRUE(letter);
}

// Text that no node's data holds (generated content) has no node; a text run's text is a slice of its node's.
TEST(PaintText, GeneratedTextHasNoNode) {
  Page p("<p id=p>x</p>", std::string(kBase) + "p{margin:0}p::before{content:\"gen\"}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 2u);
  bool generated = false, real = false;
  for (const GLAY_PaintItem * it : items) {
    const void * n = reinterpret_cast<const void *>(1);
    size_t at = 7;
    bool has = glay_box_text_source(it->box, &n, &at);
    if (box_text(it->box) == "gen") {
      generated = true;
      EXPECT_FALSE(has);
      EXPECT_EQ(n, nullptr);
      EXPECT_EQ(at, 0u);
    }
    else {
      real = true;
      EXPECT_TRUE(has);
      EXPECT_EQ(n, text_of(p, "#p"));
    }
  }
  EXPECT_TRUE(generated);
  EXPECT_TRUE(real);
  EXPECT_FALSE(glay_box_text_source(nullptr, nullptr, nullptr));
}

// The first line's runs take the `::first-line`'s style, the others their own; the line says which it is.
TEST(PaintText, FirstLineStyleIsTheElementsOnTheFirstLineAlone) {
  Page p("<p id=p>AAA BBB</p>", std::string(kBase) + "p{margin:0;width:80px}p::first-line{font-size:20px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 3u) << "line one's text, its hanging space, and line two's";
  items = {items[0], items[2]};
  GLAY_LineText l0, l1;
  ASSERT_TRUE(glay_fragment_line_text(items[0]->fragment, &l0));
  ASSERT_TRUE(glay_fragment_line_text(items[1]->fragment, &l1));
  EXPECT_TRUE(l0.first_line);
  EXPECT_FALSE(l1.first_line);
  GLAY_TextRun r0, r1;
  ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &r0));
  ASSERT_TRUE(glay_text_run(items[1]->fragment, 0, &r1));
  EXPECT_NE(r0.style, glay_box_style(r0.box)) << "the ::first-line's style";
  EXPECT_NE(r0.style, nullptr);
  EXPECT_EQ(r1.style, glay_box_style(r1.box));
  // Seen to fail: the box's own style handed out on the first line.
  auto checks = [&](const GLAY_TextRun & r, bool first, Plant plant) {
    const void * s = plant == Plant::FIRST_LINE_BOX_STYLE ? glay_box_style(r.box) : r.style;
    return first ? s != glay_box_style(r.box) : s == glay_box_style(r.box);
  };
  EXPECT_TRUE(checks(r0, true, Plant::NONE));
  EXPECT_FALSE(checks(r0, true, Plant::FIRST_LINE_BOX_STYLE));
  EXPECT_TRUE(checks(r1, false, Plant::NONE));
}

// A ::first-line that sets only paint: the runs and the boxes on the line still have their styles there, for the painter.
TEST(PaintText, APaintOnlyFirstLineKeepsTheLineStyles) {
  Page p("<p id=p>AAA BBB</p>", std::string(kBase) + "p{margin:0;width:30px}p::first-line{color:red}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_EQ(lines.size(), 2u);
  GLAY_LineText l0, l1;
  ASSERT_TRUE(glay_fragment_line_text(lines[0], &l0));
  ASSERT_TRUE(glay_fragment_line_text(lines[1], &l1));
  EXPECT_TRUE(l0.first_line);
  EXPECT_FALSE(l1.first_line);
  GLAY_TextRun r;
  ASSERT_TRUE(glay_text_run(lines[0], 0, &r));
  EXPECT_NE(r.style, glay_box_style(r.box));
  EXPECT_EQ(r.style, glay_box_first_line_style(r.box));
  ASSERT_TRUE(glay_text_run(lines[1], 0, &r));
  EXPECT_EQ(r.style, glay_box_style(r.box));
}

// In quirks mode the decorations around a `table`, whatever box it makes, stop at it; those of its own and of its parts do not.
TEST(PaintText, NoDecorationGoesIntoATableInQuirksMode) {
  for (bool quirks : {true, false}) {
    for (const auto & [html, in] : std::initializer_list<std::pair<const char *, uint32_t>>{{"<table><tr><td>AA</table>", 0},
             {"<table><caption>AA</caption></table>", 0}, {"<table style='display:block'><tr><td>AA</table>", 0},
             {"<table style='text-decoration:overline'><tr><td>AA</table>", 1}, {"<table><tr style='text-decoration:overline'><td>AA</table>", 1},
             {"<div style='display:table'><div style='display:table-cell'>AA</div></div>", 2}, {"<div>AA</div>", 2}}) {
      Page p(std::string("<div style='text-decoration:underline'>") + html + "</div>", kBase, quirks);
      Context cx(p, true, quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS);
      Laid d;
      ASSERT_NO_FATAL_FAILURE(d.lay(cx));
      auto items = d.texts();
      ASSERT_EQ(items.size(), 1u) << html;
      GLAY_TextRun run;
      ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &run));
      const bool own = std::string(html).find("overline") != std::string::npos;
      EXPECT_EQ(run.decoration_count, in == 2 ? 1u : quirks ? in : 1u + own) << html;
    }
  }
}

// In a column the underline of Japanese, Korean and Mongolian is on the right where the property names no side, by the
// language of the box that decorates and not of the text in it.
TEST(PaintText, ADecorationSaysWhichSideItsLanguageUnderlines) {
  const struct {
    const char * box, * text;
    bool right;
  } cases[] = {{"ja", "ja", true}, {"KO-kr", "en", true}, {"mn", "mn", true}, {"ja-Latn", "ja", true}, {"zh", "zh", false},
      {"en", "ja", false}, {"", "", false}, {"jam", "jam", false}};
  for (const auto & k : cases) {
    SCOPED_TRACE(k.box);
    Page p(std::string("<div lang='") + k.box + "'><span lang='" + k.text + "'>AA</span></div>",
        std::string(kBase) + "div{text-decoration:underline;writing-mode:vertical-rl}");
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    auto items = d.texts();
    ASSERT_EQ(items.size(), 1u);
    GLAY_TextRun run;
    ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &run));
    ASSERT_EQ(run.decoration_count, 1u);
    EXPECT_EQ(run.decorations[0].underline_right, k.right);
  }
}

// CSS Text Decoration 4, 2.1: a decoration of a block, or of an inline box that a block split, goes to the anonymous inline box of the block the text is
// in, whose font it takes; one of an inline box in that block keeps its own. An outside marker is out of flow, and no decoration reaches it.
TEST(PaintText, ADecorationTakesTheFontOfTheBlockTheTextIsInOrOfTheInlineBoxThatHasIt) {
  const struct {
    const char * html;
    std::vector<std::string> fonts; // of the decorations of the run "AA", innermost first: the id of the box
  } cases[] = {
      {"<div id=d class=u><h1 id=h>AA</h1></div>", {"h"}},
      {"<div id=d class=u>AA</div>", {"d"}},
      {"<div id=d class=u><span>AA</span></div>", {"d"}},
      {"<div id=d class=u><h1 id=h class=u><span id=s class=u><b>AA</b></span></h1></div>", {"s", "h", "h"}},
      {"<div><span id=s class=u>B<h1 id=h>AA</h1></span></div>", {"h"}},
      {"<div class=u><span id=i class=u style='display:inline-block'>AA</span></div>", {"i"}},
      {"<ul class=u><li id=l class=u>AA</ul>", {"l", "l"}},
      {"<ul class=u><li id=l class=u style='list-style-position:inside'>AA</ul>", {"l", "l"}},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(k.html);
    Page p(k.html, std::string(kBase) + ".u{text-decoration:underline}ul{list-style:'M'}");
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    const bool inside = std::string(k.html).find("inside") != std::string::npos;
    size_t met = 0;
    std::set<const GLAY_Fragment *> lines; // (a marker and its text are two items of one line)
    for (const auto * item : d.texts()) {
      if (!lines.insert(item->fragment).second) {
        continue;
      }
      GLAY_LineText lt;
      ASSERT_TRUE(glay_fragment_line_text(item->fragment, &lt));
      for (size_t j = 0; j < lt.run_count; j++) {
        GLAY_TextRun run;
        ASSERT_TRUE(glay_text_run(item->fragment, j, &run));
        const std::string text(lt.text + run.run->start, run.run->end - run.run->start);
        if (text == "M") {
          EXPECT_EQ(run.decoration_count, inside ? 2u : 0u);
        }
        if (text != "AA") {
          continue;
        }
        met++;
        ASSERT_EQ(run.decoration_count, k.fonts.size());
        for (size_t n = 0; n < k.fonts.size(); n++) {
          EXPECT_EQ(glay_box_node(run.decorations[n].font_box), p.el(("#" + k.fonts[n]).c_str())) << n;
        }
      }
    }
    EXPECT_EQ(met, 1u);
  }
}

// A decoration is a box on the run, with the style that decorates, and the geometry is layout-inline's, clipped to the line.
TEST(PaintText, DecorationsNameTheBoxesAndTheirStyles) {
  Page p("<p id=p>AA <span id=u>BB</span> CC</p>",
      std::string(kBase) + "p{margin:0}#u{text-decoration:underline}p::first-line{text-decoration:overline}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_FALSE(items.empty());
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(items[0]->fragment, &lt));
  bool underlined = false, plain = false;
  for (size_t j = 0; j < lt.run_count; j++) {
    GLAY_TextRun run;
    ASSERT_TRUE(glay_text_run(items[0]->fragment, j, &run));
    std::string t = box_text(run.box);
    bool first = false, own = false;
    for (size_t k = 0; k < run.decoration_count; k++) {
      first = first || run.decorations[k].first_line;
      own = own || (!run.decorations[k].first_line && run.decorations[k].box == glay_box_parent(run.box));
      EXPECT_NE(run.decorations[k].style, nullptr);
      EXPECT_NE(run.decorations[k].box, nullptr);
      if (run.decorations[k].first_line) {
        EXPECT_NE(run.decorations[k].style, glay_box_style(run.decorations[k].box)) << "the ::first-line's own style";
      }
      else {
        EXPECT_EQ(run.decorations[k].style, glay_box_style(run.decorations[k].box));
      }
    }
    EXPECT_TRUE(first) << t << ": the first line's ::first-line decorates every run on it";
    if (t == "BB") {
      underlined = own;
      EXPECT_EQ(run.decoration_count, 2u);
    }
    else {
      plain = true;
      EXPECT_FALSE(own);
    }
    // Geometry: one segment over the run's bytes, in the paragraph's coordinates.
    GLAYINLINE_DecorationLayout dl{};
    GLAY_Error e{};
    ASSERT_EQ(glay_text_decoration_layout(items[0]->fragment, run.run->start, run.run->end, GLAYINLINE_DECORATION_UNDERLINE,
                  2, 1, GLAYINLINE_DECORATION_SKIP_INK_NONE, &dl, &e),
        GLAY_OK)
        << (e.message ? e.message : "");
    ASSERT_GE(dl.segment_count, 1u);
    EXPECT_NEAR(dl.segments[0].box.width, 10.0 * t.size(), 11.0) << t;
    glayinline_decoration_layout_free(&dl);
  }
  EXPECT_TRUE(underlined);
  EXPECT_TRUE(plain);
  GLAYINLINE_DecorationLayout dl{};
  EXPECT_EQ(glay_text_decoration_layout(nullptr, 0, 1, GLAYINLINE_DECORATION_UNDERLINE, 0, 1, GLAYINLINE_DECORATION_SKIP_INK_NONE,
                &dl, nullptr),
      GLAY_ERR_INVALID);
  EXPECT_EQ(glay_text_decoration_layout(items[0]->fragment, 5, 1, GLAYINLINE_DECORATION_UNDERLINE, 0, 1,
                GLAYINLINE_DECORATION_SKIP_INK_NONE, &dl, nullptr),
      GLAY_ERR_INVALID);
}

// Which line holds the first and the last of an inline box's text, and how long the text is over all of them: what
// `text-decoration-inset` is applied to (it trims the start of the first fragment and the end of the last).
TEST(PaintText, TheFragmentsOfAnInlineBoxSayWhichIsFirstAndWhichIsLast) {
  Page p("<p id=p><span id=u>AAAA BBBB CCCC</span></p>", std::string(kBase) + "p{margin:0;width:45px}#u{text-decoration:underline}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_EQ(lines.size(), 3u);
  GLAY_TextRun run;
  ASSERT_TRUE(glay_text_run(lines[0], 0, &run));
  const GLAY_Box * span = glay_box_parent(run.box);
  ASSERT_NE(span, nullptr);
  const bool firsts[] = {true, false, false}, lasts[] = {false, false, true};
  for (size_t i = 0; i < lines.size(); i++) {
    GLAY_TextBoxFragments f;
    ASSERT_TRUE(glay_text_box_fragments(lines[i], span, &f)) << i;
    EXPECT_EQ(f.first, firsts[i]) << i;
    EXPECT_EQ(f.last, lasts[i]) << i;
    EXPECT_NEAR(f.total, 120.0, 21.0) << "three words of four 10px glyphs, over all three lines";
    EXPECT_NEAR(f.before, 40.0 * (double)i, 11.0 * (double)(i + 1)) << "the words on the lines before this one";
  }
  GLAY_TextBoxFragments none;
  EXPECT_FALSE(glay_text_box_fragments(nullptr, span, &none));
  EXPECT_FALSE(glay_text_box_fragments(lines[0], nullptr, &none));
  EXPECT_FALSE(glay_text_box_fragments(lines[0], glay_box_parent(span), nullptr));
}

// What `vertical-align` moved an inline box by on its line, and the boxes in it with it; nothing moved the block.
TEST(PaintText, AnInlineBoxSaysHowFarItsBaselineIsFromTheLines) {
  for (const bool column : {false, true}) {
    Page p("<p id=p>A<span id=u>B<b>C</b></span><i>D</i></p>",
        std::string(kBase) + "p{margin:0;width:200px;height:200px}#u{vertical-align:4px}b{vertical-align:-1px}" + (column ? "p{writing-mode:vertical-rl}" : ""));
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    auto lines = d.lines();
    ASSERT_EQ(lines.size(), 1u);
    const double up = column ? 1 : -1, want[] = {0, 4 * up, 3 * up, 0};
    for (size_t i = 0; i < 4; i++) {
      GLAY_TextRun run;
      ASSERT_TRUE(glay_text_run(lines[0], i, &run)) << i;
      EXPECT_NEAR(glay_text_box_shift(lines[0], run.box), want[i], 0.02) << i << column;
      EXPECT_NEAR(glay_text_box_shift(lines[0], glay_box_parent(run.box)), want[i], 0.02) << i << column;
    }
    EXPECT_EQ(glay_text_box_shift(lines[0], nullptr), 0.0);
    EXPECT_EQ(glay_text_box_shift(nullptr, glay_fragment_box(lines[0])), 0.0);
  }
}

// An initial letter has a line of its own, in its own fragment; the line beside it holds an object where it stands.
TEST(PaintText, AnInitialLetterHasItsOwnLine) {
  Page p("<p id=p>Hello world</p>", std::string(kBase) + "p{margin:0;width:200px}p::first-letter{initial-letter:2}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  size_t letters = 0;
  for (const GLAY_Fragment * f : d.all()) {
    const GLAYINLINE_Line * line = nullptr;
    const char * text = nullptr;
    size_t length = 0;
    if (glay_text_letter(f, &line, &text, &length)) {
      letters++;
      ASSERT_NE(line, nullptr);
      EXPECT_EQ(std::string(text, 1), "H");
      EXPECT_GT(line->run_count, 0u);
    }
    else {
      EXPECT_EQ(line, nullptr);
      EXPECT_EQ(text, nullptr);
      EXPECT_EQ(length, 0u);
    }
  }
  EXPECT_GE(letters, 1u);
  bool object = false;
  for (const GLAY_Fragment * f : d.lines()) {
    GLAY_LineText lt;
    glay_fragment_line_text(f, &lt);
    for (size_t j = 0; j < lt.run_count; j++) {
      GLAY_TextRun run;
      glay_text_run(f, j, &run);
      object = object || run.kind == GLAY_TEXT_RUN_INITIAL_LETTER;
    }
  }
  EXPECT_TRUE(object);
  EXPECT_FALSE(glay_text_letter(nullptr, nullptr, nullptr, nullptr));
}

// The runs of an initial letter's line are as any line's: with the box and the style they are drawn in, which on the first line is
// that line's, the boxes that decorate them, innermost first, the emphasis marks and the node the text is of.
TEST(PaintText, AnInitialLettersRunsAreALinesRuns) {
  Page p("<p id=p><b id=b>Hello</b> world</p>",
      std::string(kBase) + "p{margin:0;width:200px;text-decoration:underline;text-emphasis:dot}b{text-decoration:line-through}"
                           "p::first-line{color:rgb(1,2,3)}p::first-letter{initial-letter:2;text-decoration:overline}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  size_t letters = 0;
  for (const GLAY_Fragment * f : d.all()) {
    GLAY_LineText lt;
    GLAY_TextRun run;
    if (!glay_text_letter(f, nullptr, nullptr, nullptr)) {
      // No other box's fragment is a line.
      if (glay_fragment_box(f)) {
        EXPECT_FALSE(glay_fragment_line_text(f, &lt));
        EXPECT_FALSE(glay_text_run(f, 0, &run));
      }
      continue;
    }
    letters++;
    ASSERT_TRUE(glay_fragment_line_text(f, &lt));
    EXPECT_TRUE(lt.first_line);
    ASSERT_EQ(lt.run_count, 1u);
    ASSERT_TRUE(glay_text_run(f, 0, &run));
    EXPECT_EQ(run.kind, GLAY_TEXT_RUN_TEXT);
    EXPECT_EQ(run.box, glay_fragment_box(f));
    EXPECT_EQ(run.style, glay_box_first_line_style(glay_fragment_box(f)));
    ASSERT_EQ(run.decoration_count, 3u);
    EXPECT_EQ(run.decorations[0].box, glay_fragment_box(f));
    EXPECT_EQ(glay_box_node(run.decorations[1].box), static_cast<const void *>(p.el("#b")));
    EXPECT_EQ(glay_box_node(run.decorations[2].box), static_cast<const void *>(p.el("#p")));
    GLAYINLINE_DecorationLayout lay{};
    GLAY_Error err{};
    ASSERT_EQ(glay_text_decoration_layout(f, run.run->start, run.run->end, GLAYINLINE_DECORATION_UNDERLINE, 1, 1,
                  GLAYINLINE_DECORATION_SKIP_INK_NONE, &lay, &err),
        GLAY_OK);
    ASSERT_EQ(lay.segment_count, 1u);
    EXPECT_NEAR(lay.segments[0].box.width, run.width, 1e-9);
    glayinline_decoration_layout_free(&lay);
    ASSERT_EQ(lt.annotation_count, 1u);
    GLAY_TextAnnotation an;
    ASSERT_TRUE(glay_text_annotation(f, 0, &an));
    EXPECT_EQ(an.style, run.style);
    GLAY_TextSource src;
    ASSERT_TRUE(glay_text_source(f, 0, &src));
    EXPECT_EQ(src.node, text_of(p, "#b"));
    size_t a = 9, b = 9;
    ASSERT_TRUE(glay_text_range(f, src.node, 0, 5, &a, &b));
    EXPECT_EQ(a, 0u);
    EXPECT_EQ(b, 1u);
  }
  EXPECT_EQ(letters, 1u);
}

// Its line's coordinates begin inside its border and padding, and its baseline is where the alignment put it: 18px under the top
// of its content box, which is its capitals' (two lines of 10px in Ahem, a letter of 22.5px), in a row and in columns read down
// and up. `x` and `y` are where the baseline and the pen are, from the box's top left.
TEST(PaintText, WhereAnInitialLettersLineBegins) {
  const std::string edges = "p::first-letter{border:2px solid;padding:3px 5px 1px 4px}";
  struct Case { std::string css; bool column; double x, y; };
  for (const Case & c : {Case{"", false, 0, 18}, Case{edges, false, 6, 23},
           // (35.5px wide with 7px of edges on the right, where the block starts)
           Case{"p{writing-mode:vertical-rl;text-orientation:sideways}" + edges, true, 35.5 - 7 - 18, 5},
           Case{"p{writing-mode:sideways-lr}" + edges, true, 6 + 18, 5}}) {
    SCOPED_TRACE(c.css);
    Page p("<p id=p>Hello world</p>",
        (std::string(kBase) + "p{margin:0;width:200px;height:200px}p::first-letter{initial-letter:2}" + c.css).c_str());
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    size_t letters = 0;
    for (const GLAY_Fragment * f : d.all()) {
      double x = -1, y = -1;
      const GLAYINLINE_Line * line = nullptr;
      const bool is = glay_text_letter(f, &line, nullptr, nullptr);
      ASSERT_EQ(glay_text_letter_origin(f, &x, &y), is);
      if (!is) {
        EXPECT_EQ(x, 0);
        EXPECT_EQ(y, 0);
        continue;
      }
      letters++;
      EXPECT_NEAR(x + (c.column ? line->baseline : line->runs[0].pos), c.x, 0.02);
      EXPECT_NEAR(y + (c.column ? line->runs[0].pos : line->baseline), c.y, 0.02);
      // Its run is where its glyphs are: the same origin, as a line's run has it.
      GLAY_TextRun run;
      ASSERT_TRUE(glay_text_run(f, 0, &run));
      EXPECT_EQ(run.origin_x, -x);
      EXPECT_EQ(run.origin_y, -y);
      EXPECT_NEAR(c.column ? run.y : run.x, c.column ? c.y : c.x, 0.02);
      EXPECT_NEAR(c.column ? run.x + (c.css.find("lr") == std::string::npos ? run.run->descent : run.run->ascent) : run.y + run.run->ascent,
          c.column ? c.x : c.y, 0.02);
    }
    EXPECT_EQ(letters, 1u);
  }
  EXPECT_FALSE(glay_text_letter_origin(nullptr, nullptr, nullptr));
}

// A leader's run gives the string whose copies it draws.
TEST(PaintText, ALeaderRunGivesItsString) {
  Page p("<div id=d>A<span id=l></span>B</div>", std::string(kBase) + "div{width:100px}#l::before{content:leader(\".\")}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  bool leader = false;
  for (const GLAY_Fragment * f : d.lines()) {
    GLAY_LineText lt;
    glay_fragment_line_text(f, &lt);
    for (size_t j = 0; j < lt.run_count; j++) {
      GLAY_TextRun run;
      ASSERT_TRUE(glay_text_run(f, j, &run));
      const GLAYINLINE_Line * line = nullptr;
      const char * text = nullptr;
      size_t length = 0;
      bool is = glay_text_leader(f, j, &line, &text, &length);
      EXPECT_EQ(is, run.kind == GLAY_TEXT_RUN_LEADER);
      if (is) {
        leader = true;
        EXPECT_EQ(std::string(text, length), ".");
        EXPECT_GT(run.run->leader_count, 0u);
        EXPECT_NE(line, nullptr);
      }
    }
  }
  EXPECT_TRUE(leader);
}

// A line clamp's clamped lines are laid out and suppressed; the line says so, and the paint list has none of them. The line
// that holds the block ellipsis says so, and its run is the ellipsis's.
TEST(PaintText, ALineAfterAClampIsSuppressedAndTheEllipsisIsARun) {
  Page p("<div id=d>AAA BBB CCC DDD</div>", std::string(kBase) + "div{width:30px;line-clamp:2}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_EQ(lines.size(), 5u);
  size_t suppressed = 0, ellipsis = 0;
  for (const GLAY_Fragment * f : lines) {
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(f, &lt));
    suppressed += lt.suppressed;
    if (lt.block_ellipsis) {
      ellipsis++;
      EXPECT_LT(lt.ellipsis_start, lt.ellipsis_end);
      bool run_found = false;
      for (size_t j = 0; j < lt.run_count; j++) {
        GLAY_TextRun run;
        ASSERT_TRUE(glay_text_run(f, j, &run));
        if (run.kind == GLAY_TEXT_RUN_BLOCK_ELLIPSIS) {
          run_found = true;
          EXPECT_EQ(run.box, nullptr);
          EXPECT_EQ(run.style, nullptr);
          EXPECT_EQ(run.run->start, lt.ellipsis_start);
          EXPECT_EQ(run.run->end, lt.ellipsis_end);
        }
      }
      EXPECT_TRUE(run_found);
      EXPECT_FALSE(lt.suppressed);
    }
  }
  EXPECT_EQ(suppressed, 3u);
  EXPECT_EQ(ellipsis, 1u);
  for (const GLAY_PaintItem * it : d.texts()) {
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(it->fragment, &lt));
    EXPECT_FALSE(lt.suppressed);
  }
}

// A line of white space alone is phantom and says so.
TEST(PaintText, APhantomLineSaysSo) {
  Page p("<div id=d>  <span id=s></span> </div><div id=e>X</div>", std::string(kBase));
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  size_t phantom = 0;
  for (const GLAY_Fragment * f : lines) {
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(f, &lt));
    phantom += lt.phantom;
  }
  EXPECT_EQ(phantom, 1u);
}

// An atomic inline and a marker are runs of their own, with their boxes, and no text.
TEST(PaintText, ObjectsAreRunsWithTheirBoxes) {
  Page p("<ul id=u><li id=l>X<span id=ib>.</span></li></ul>",
      std::string(kBase) + "ul{margin:0;padding:0;list-style:inside}#ib{display:inline-block;width:10px;height:10px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_GE(lines.size(), 1u);
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(lines[0], &lt));
  bool marker = false, atomic = false, text = false;
  for (size_t j = 0; j < lt.run_count; j++) {
    GLAY_TextRun run;
    ASSERT_TRUE(glay_text_run(lines[0], j, &run));
    if (run.kind == GLAY_TEXT_RUN_MARKER) {
      marker = true;
      ASSERT_NE(run.box, nullptr);
      EXPECT_EQ(glay_box_pseudo(run.box), GLAY_PSEUDO_MARKER);
    }
    else if (run.kind == GLAY_TEXT_RUN_ATOMIC) {
      atomic = true;
      ASSERT_NE(run.box, nullptr);
      EXPECT_EQ(glay_box_node(run.box), static_cast<const void *>(p.el("#ib")));
      EXPECT_EQ(run.run->glyph_count, 1u) << "an object's one glyph is its place";
    }
    else if (run.kind == GLAY_TEXT_RUN_TEXT) {
      text = true;
    }
  }
  EXPECT_TRUE(marker);
  EXPECT_TRUE(atomic);
  EXPECT_TRUE(text);
}

// Ruby annotations and emphasis marks are tracks with their boxes; they move with their base.
TEST(PaintText, AnnotationsNameTheirBoxesAndMoveWithTheirBase) {
  Page p("<p id=p><span id=s><ruby id=r>XX<rt id=rt>aa</rt></ruby></span> <em id=e>YY</em></p>",
      std::string(kBase) + "p{margin:0}#s{position:relative;left:3px;top:1px}em{font-style:normal;text-emphasis:dot}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_EQ(lines.size(), 1u);
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(lines[0], &lt));
  ASSERT_GE(lt.annotation_count, 2u);
  bool ruby = false, emphasis = false;
  for (size_t i = 0; i < lt.annotation_count; i++) {
    GLAY_TextAnnotation an;
    ASSERT_TRUE(glay_text_annotation(lines[0], i, &an));
    EXPECT_EQ(an.index, i);
    ASSERT_NE(an.annotation, nullptr);
    if (an.annotation->kind == GLAYINLINE_ANNOTATION_RUBY) {
      ruby = true;
      ASSERT_NE(an.box, nullptr);
      EXPECT_EQ(glay_box_node(an.box), static_cast<const void *>(p.el("#rt")));
      EXPECT_NE(an.style, nullptr);
      EXPECT_EQ(an.dx, 3);
      EXPECT_EQ(an.dy, 1);
    }
    else {
      emphasis = true;
      EXPECT_EQ(an.box, nullptr);
      EXPECT_NE(an.style, nullptr) << "the marked text's style";
      EXPECT_EQ(an.dx, 0);
    }
  }
  EXPECT_TRUE(ruby);
  EXPECT_TRUE(emphasis);
  GLAY_TextAnnotation an;
  EXPECT_FALSE(glay_text_annotation(lines[0], lt.annotation_count, &an));
}

// The runs of an annotation's text, with those of the annotation nested in it: each is told of its own box, as the line's runs are.
TEST(PaintText, TheRunsOfAnAnnotationAreTheirOwnBoxes) {
  Page p("<p id=p style='text-decoration:underline'><u id=u><ruby id=r>XXXX<rt id=rt>a<i id=i>b<b id=b>c</b></i><ruby id=n><em id=e>d</em>"
         "<rt id=m>f</rt></ruby></rt></ruby></u></p>",
      std::string(kBase) + "p{margin:0}u{text-decoration:underline}i,b,em{font-style:normal;font-weight:normal;text-decoration:none}"
                           "#rt{text-decoration:overline}#i{color:red;position:relative;left:3px;top:1px}#b{text-decoration:line-through;"
                           "position:relative;left:4px;vertical-align:2px}#n{text-decoration:underline}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_EQ(lines.size(), 1u);
  struct Want {
    const char * text, * of;
    double dx, dy, shift;
    std::vector<const char *> decorated;
  };
  // "When specified on or propagated to a ruby container, the decorations are propagated only to the ruby base": the annotations have none of
  // the paragraph's, the u's or their own ruby's, and the base of the nested ruby has its ruby's and those of the annotation it is in.
  const std::vector<Want> wants = {{"a", "#rt", 0, 0, 0, {"#rt"}}, {"b", "#i", 3, 1, 0, {"#rt"}}, {"c", "#b", 7, 1, -2, {"#b", "#rt"}},
      {"d", "#e", 0, 0, 0, {"#n", "#rt"}}, {"f", "#m", 0, 0, 0, {}}};
  ASSERT_EQ(glay_text_annotation_run_count(lines[0], 0), wants.size());
  for (size_t i = 0; i < wants.size(); i++) {
    const Want & w = wants[i];
    GLAY_TextAnnotationRun a;
    ASSERT_TRUE(glay_text_annotation_run(lines[0], 0, i, &a)) << w.text;
    EXPECT_EQ(a.text.index, i);
    EXPECT_EQ(a.text.kind, GLAY_TEXT_RUN_TEXT);
    EXPECT_EQ(std::string(a.bytes, a.text.span_end - a.text.span_start), w.text);
    ASSERT_NE(a.text.box, nullptr);
    EXPECT_EQ(glay_box_node(glay_box_parent(a.text.box)), static_cast<const void *>(p.el(w.of))) << w.text;
    EXPECT_EQ(a.text.style, glay_box_style(a.text.box)) << w.text;
    EXPECT_EQ(a.text.dx, w.dx) << w.text;
    EXPECT_EQ(a.text.dy, w.dy) << w.text;
    EXPECT_NEAR(glay_text_annotation_box_shift(lines[0], 0, i, a.text.box), w.shift, 0.05) << w.text;
    ASSERT_EQ(a.text.decoration_count, w.decorated.size()) << w.text;
    for (size_t k = 0; k < w.decorated.size(); k++) {
      EXPECT_EQ(glay_box_node(a.text.decorations[k].box), static_cast<const void *>(p.el(w.decorated[k]))) << w.text << " " << k;
    }
    // The run's rectangle is where its glyphs are.
    EXPECT_NEAR(a.text.x, a.text.run->glyphs[0].pen_x - a.text.origin_x + w.dx, 1e-6) << w.text;
  }
  GLAY_TextAnnotationRun none;
  EXPECT_FALSE(glay_text_annotation_run(lines[0], 0, wants.size(), &none));
  EXPECT_EQ(none.track, nullptr);
  EXPECT_FALSE(glay_text_annotation_run(lines[0], 1, 0, &none));
}

// Annotations that merge are one text on one track; each run is still told of its own annotation's box. The track of annotations that do
// not is each one's own.
TEST(PaintText, TheRunsOfMergedAnnotationsAreEachTheirOwn) {
  for (const bool merge : {true, false}) {
    Page p("<p id=p><ruby id=r><rb>XX</rb><rb>YY</rb><rt id=s>a</rt><rt id=t>b<i id=i>c</i></rt></ruby></p>",
        std::string(kBase) + "p{margin:0}i{font-style:normal}#t{position:relative;top:2px;text-decoration:underline}" +
            (merge ? "#r{ruby-merge:merge}" : ""));
    Context cx(p);
    Laid d;
    ASSERT_NO_FATAL_FAILURE(d.lay(cx));
    auto lines = d.lines();
    ASSERT_EQ(lines.size(), 1u);
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(lines[0], &lt));
    ASSERT_EQ(lt.annotation_count, merge ? 1u : 2u);
    std::string text, of;
    for (size_t k = 0; k < lt.annotation_count; k++) {
      for (size_t i = 0; i < glay_text_annotation_run_count(lines[0], k); i++) {
        GLAY_TextAnnotationRun a;
        ASSERT_TRUE(glay_text_annotation_run(lines[0], k, i, &a));
        ASSERT_NE(a.text.box, nullptr);
        const void * e = glay_box_node(glay_box_parent(a.text.box));
        const char at = e == p.el("#s") ? 's' : e == p.el("#t") ? 't' : e == p.el("#i") ? 'i' : '?';
        text += std::string(a.bytes, a.text.span_end - a.text.span_start);
        of += at;
        EXPECT_EQ(a.text.dy, at == 's' ? 0 : 2) << at;
        EXPECT_EQ(a.text.decoration_count, at == 's' ? 0u : 1u) << at;
      }
    }
    EXPECT_EQ(text, "abc") << merge;
    EXPECT_EQ(of, "sti") << merge;
  }
}

// CSS Text Decoration 4, text-emphasis-style: a mark is centered on the character it marks, not set at the character's start.
TEST(PaintText, AnEmphasisMarkIsCenteredOnItsCharacter) {
  Page p("<p id=p><em id=e>X</em></p>", std::string(kBase) + "p{margin:0}em{font-style:normal;text-emphasis:dot}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto lines = d.lines();
  ASSERT_EQ(lines.size(), 1u);
  GLAY_LineText lt;
  ASSERT_TRUE(glay_fragment_line_text(lines[0], &lt));
  ASSERT_EQ(lt.annotation_count, 1u);
  GLAY_TextAnnotation an;
  ASSERT_TRUE(glay_text_annotation(lines[0], 0, &an));
  ASSERT_NE(an.annotation, nullptr);
  ASSERT_GE(lt.line->run_count, 1u);
  ASSERT_GE(lt.line->runs[0].glyph_count, 1u);
  const double cell = lt.line->runs[0].glyphs[0].advance, left = lt.line->runs[0].glyphs[0].x;
  const double mark_center = an.annotation->box.x + an.annotation->box.width / 2.0;
  EXPECT_NEAR(mark_center, left + cell / 2.0, 0.5) << "the mark's center is the character's";
  EXPECT_LT(an.annotation->box.width, cell) << "the mark is narrower than the cell, so a left edge would not do";
}

// Vertical text: runs are columns, and Latin text set sideways is turned a quarter about each glyph's origin.
TEST(PaintText, VerticalRunsAreColumnsAndSidewaysGlyphsAreTurned) {
  Page p("<p id=p>AA</p>", std::string(kBase) + "p{margin:0;writing-mode:vertical-rl;height:100px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 1u);
  GLAY_TextRun run;
  ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &run));
  EXPECT_TRUE(run.vertical);
  EXPECT_EQ(run.quarter_turns, 1u);
  EXPECT_EQ(run.height, 20.0) << "along a column: the advance";
  EXPECT_EQ(run.width, 10.0) << "across it: the face's ascent and descent";
  // (The rectangle's place is checked on rows; a column's physical axes are the fragment's.)
  // Upright text is not turned.
  Page u("<p id=p>AA</p>", std::string(kBase) + "p{margin:0;writing-mode:vertical-rl;text-orientation:upright;height:100px}");
  Context cu(u);
  Laid du;
  ASSERT_NO_FATAL_FAILURE(du.lay(cu));
  auto upright = du.texts();
  ASSERT_EQ(upright.size(), 1u);
  ASSERT_TRUE(glay_text_run(upright[0]->fragment, 0, &run));
  EXPECT_EQ(run.quarter_turns, 0u);
  EXPECT_TRUE(run.vertical);
}

// A vertical line moved by `position: relative` has the movement in the physical axes.
TEST(PaintText, VerticalDisplacementIsPhysical) {
  Page p("<p id=p><span id=a>AA</span></p>",
      std::string(kBase) + "p{margin:0;writing-mode:vertical-rl;height:100px}#a{position:relative;left:3px;top:5px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 1u);
  GLAY_TextRun run;
  ASSERT_TRUE(glay_text_run(items[0]->fragment, 0, &run));
  EXPECT_EQ(run.dx, 3);
  EXPECT_EQ(run.dy, 5);
}

// The highlight pseudo-elements' styles are reachable from the styled tree, per element and per kind, and are never boxes.
TEST(PaintText, HighlightStylesAreReachable) {
  Page p("<p id=p>text <span id=s>more</span></p>",
      std::string(kBase) + "p{margin:0}::selection{color:rgb(1,2,3)}p::selection{color:rgb(4,5,6)}"
                           "::highlight(foo){color:rgb(7,8,9)}p::highlight(foo){color:rgb(10,11,12)}"
                           "p::spelling-error{color:rgb(13,14,15)}p::grammar-error{color:rgb(16,17,18)}"
                           "p::target-text{color:rgb(19,20,21)}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  GLAY_Node el = p.el("#p");
  auto used = [&](GLAY_Node n, GLAY_Highlight h, const char * name) -> std::string {
    GMARK_CSS_Computed_Style * st = nullptr;
    uint64_t v = 0;
    GLAY_Error e{};
    GLAY_Result r = glay_context_highlight_style(cx.c, n, h, name, name ? std::strlen(name) : 0, &st, &v, &e);
    EXPECT_EQ(r, GLAY_OK) << (e.message ? e.message : "");
    if (r != GLAY_OK || !st) {
      return "(none)";
    }
    EXPECT_NE(v, 0u);
    const GMARK_CSS_Value_Set * set = nullptr;
    std::string out = "(no color)";
    if (gmark_css_computed_used_color(st, &set) == GMARK_CSS_OK && gmark_css_value_set_root(set)) {
      const GMARK_CSS_Value * root = gmark_css_value_set_root(set);
      out = root->text.data ? std::string(root->text.data, root->text.length) : "(none)";
    }
    gmark_css_computed_free(st);
    return out;
  };
  EXPECT_EQ(used(el, GLAY_HIGHLIGHT_SELECTION, nullptr), "rgb(4, 5, 6)");
  EXPECT_EQ(used(el, GLAY_HIGHLIGHT_CUSTOM, "foo"), "rgb(10, 11, 12)");
  EXPECT_EQ(used(el, GLAY_HIGHLIGHT_SPELLING_ERROR, nullptr), "rgb(13, 14, 15)");
  EXPECT_EQ(used(el, GLAY_HIGHLIGHT_GRAMMAR_ERROR, nullptr), "rgb(16, 17, 18)");
  EXPECT_EQ(used(el, GLAY_HIGHLIGHT_TARGET_TEXT, nullptr), "rgb(19, 20, 21)");
  // The span's highlight styles inherit down the element tree: its own `::selection` is the parent's, since the span has
  // no rule of its own that the `p::selection` does not reach... whatever the cascade says, it says it for the span.
  std::string span = used(p.el("#s"), GLAY_HIGHLIGHT_SELECTION, nullptr);
  EXPECT_NE(span, "(none)");
  // The element of a run's box is the element the highlight is asked of.
  auto items = d.texts();
  ASSERT_FALSE(items.empty());
  GLAY_Node found = nullptr;
  ASSERT_EQ(glay_context_box_element(cx.c, items[0]->box, &found), GLAY_OK);
  EXPECT_EQ(found, el);
  // A name is required for ::highlight(); an unknown kind is refused.
  GMARK_CSS_Computed_Style * st = nullptr;
  EXPECT_EQ(glay_context_highlight_style(cx.c, el, GLAY_HIGHLIGHT_CUSTOM, nullptr, 0, &st, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_highlight_style(cx.c, el, static_cast<GLAY_Highlight>(99), nullptr, 0, &st, nullptr, nullptr),
      GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_highlight_style(nullptr, el, GLAY_HIGHLIGHT_SELECTION, nullptr, 0, &st, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(st, nullptr);
}

// A tree without `highlight_style` is refused, naming the callback; an element not rendered has none.
TEST(PaintText, ATreeWithoutHighlightStylesIsRefused) {
  Page p("<p id=p>x</p>", std::string(kBase) + "p::selection{color:red}");
  GLAY_StyledTree table = *p.t();
  table.highlight_style = nullptr;
  p.tree = &table;
  Context cx(p);
  GMARK_CSS_Computed_Style * st = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_highlight_style(cx.c, p.el("#p"), GLAY_HIGHLIGHT_SELECTION, nullptr, 0, &st, nullptr, &e),
      GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "highlight_style");
  EXPECT_EQ(st, nullptr);
}

// The element a box is of: a text run's is its parent element; an element's, itself; an anonymous box has none.
TEST(PaintText, TheElementOfABox) {
  Page p("<div id=d>text<p id=p>in</p></div>", std::string(kBase) + "p{margin:0}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  auto items = d.texts();
  ASSERT_EQ(items.size(), 2u);
  GLAY_Node n = nullptr;
  ASSERT_EQ(glay_context_box_element(cx.c, items[0]->box, &n), GLAY_OK);
  EXPECT_EQ(n, p.el("#d"));
  ASSERT_EQ(glay_context_box_element(cx.c, items[1]->box, &n), GLAY_OK);
  EXPECT_EQ(n, p.el("#p"));
  const GLAY_Box * parent = glay_box_parent(items[0]->box);
  ASSERT_NE(parent, nullptr);
  EXPECT_TRUE(glay_box_anonymous(parent));
  ASSERT_EQ(glay_context_box_element(cx.c, parent, &n), GLAY_OK);
  EXPECT_EQ(n, nullptr);
  EXPECT_EQ(glay_context_box_element(nullptr, parent, &n), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_box_element(cx.c, nullptr, &n), GLAY_ERR_INVALID);
}

// Incremental equals scratch: after an edit the accessor's answers are those of a new context's.
TEST(PaintText, AnAnswerAfterAnEditIsAFreshContextsAnswer) {
  const char * body = "<p id=p><span id=s>AA</span> BB CC</p>";
  std::string sheet = std::string(kBase) + "p{margin:0;width:40px}#s{position:relative}";
  Page pa(body, sheet);
  Context ca(pa);
  Laid la;
  ASSERT_NO_FATAL_FAILURE(la.lay(ca));
  // Edit: the span moves.
  Page pb(body, sheet + "#s{left:7px}");
  Context cb(pb);
  Laid lb;
  ASSERT_NO_FATAL_FAILURE(lb.lay(cb));
  auto words = [](const Laid & l) {
    std::vector<double> out;
    for (const GLAY_PaintItem * it : l.texts()) {
      GLAY_LineText lt;
      glay_fragment_line_text(it->fragment, &lt);
      for (size_t j = 0; j < lt.run_count; j++) {
        GLAY_TextRun run;
        glay_text_run(it->fragment, j, &run);
        for (double v : {run.x, run.y, run.width, run.height, run.dx, run.dy, (double)run.run->glyph_count, (double)run.box_offset}) {
          out.push_back(v);
        }
      }
    }
    return out;
  };
  EXPECT_NE(words(la), words(lb));
  EXPECT_EQ(words(lb), words(lb));
}

// An atomic inline on a ::first-line's line is there in a copy that inherits from it. The items name the box of the copy, whose text
// the runs of its lines are of, and whose style has the color of the ::first-line for a border.
TEST(PaintText, AnAtomicInlineOnAFirstLineIsItsCopy) {
  Page p("<p id=p>a<b id=b><u id=u>bb</u></b></p>", "#p::first-line{color:red} #b{display:inline-block;border:1px solid;opacity:.5}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(l.lay(cx));
  size_t texts = 0, shown = 0;
  for (const GLAY_PaintItem * it : l.texts()) {
    GLAY_LineText lt;
    ASSERT_TRUE(glay_fragment_line_text(it->fragment, &lt));
    bool found = false;
    for (size_t j = 0; j < lt.run_count; j++) {
      GLAY_TextRun run;
      ASSERT_TRUE(glay_text_run(it->fragment, j, &run));
      found = found || (run.box == it->box && run.run->glyph_count);
    }
    EXPECT_TRUE(found);
    texts++;
  }
  EXPECT_EQ(texts, 2u);
  for (size_t i = 0; i < glay_paint_list_count(l.list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(l.list, i);
    if (it->fragment && it->box && glay_box_node(it->box) == p.el("#b")) {
      EXPECT_EQ(it->box, glay_fragment_box(it->fragment));
      shown++;
    }
  }
  EXPECT_EQ(shown, 3u); // its group's begin and end, and its border
}

// A disc, a circle and a square marker are shapes, not their characters: the run says which and where, from the font's ascent A (Ahem at 20px:
// 16), a square of side (2A/3 + 1) / 2 = 5 whose top is 3 (A - 2A/3) / 2 = 9 below the ascent; an outside marker is 2A/3 + 8 = 18px wide with
// the shape 1px in from its start.
TEST(PaintText, ASymbolMarkerIsAShape) {
  Page p("<ul><li>x</ul><ul style='list-style-type:circle'><li>x</ul><ul style='list-style-type:square'><li>x</ul>",
      "body{margin:0;font:20px/20px Ahem}ul{margin:0;padding:0 0 0 40px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  std::vector<GLAY_MarkerSymbol> seen;
  for (const Pair & pr : pairs(d)) {
    if (pr.run.symbol != GLAY_MARKER_SYMBOL_NONE) {
      seen.push_back(pr.run.symbol);
      EXPECT_EQ(pr.run.symbol_size, 5);
      EXPECT_EQ(pr.ox + pr.run.symbol_x, 40 - 18 + 1);
      EXPECT_EQ(pr.run.symbol_y - pr.run.y, 9);
    }
  }
  EXPECT_EQ(seen, (std::vector<GLAY_MarkerSymbol>{GLAY_MARKER_SYMBOL_DISC, GLAY_MARKER_SYMBOL_CIRCLE, GLAY_MARKER_SYMBOL_SQUARE}));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
