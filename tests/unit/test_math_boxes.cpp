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

// Formulas: what box generation makes of MathML, what a row and a token tell of their ink and slant, that an edit of a
// formula lays out as from scratch, and that a deep or a long one costs what its size does. Where the boxes stand is the
// corpus's (tools/corpus/cases/math-*).

#include "../small_stack.h"
#include "../test_helpers.h"

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/flow_internal.h"
#include "../../src/flow/math_internal.h"
// (gen_internal.h has a flexible array member, which C++ has none of)
GLAY_Result glay__gen_math_anonymous_row(GLAY_Context * c, GLAY_Box * parent, GLAY_Box ** out, GLAY_Error * error);
}

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

const char * const kBody = "body{font:20px/1 Ahem}math{font-family:Ahem}";

const GLAY_Box * find(const GLAY_Box * b, const void * node) {
  std::vector<const GLAY_Box *> todo(1, b);
  while (!todo.empty()) {
    b = todo.back();
    todo.pop_back();
    if (glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      return b;
    }
    for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
      todo.push_back(k);
    }
  }
  return nullptr;
}

struct Laid {
  Page page;
  Context context;
  GLAY_ContextView view{};
  GLAY_LayoutResult * result = nullptr;
  explicit Laid(const std::string & body, const std::string & sheet = "") : page(body, kBody + sheet, false, true), context(page, false) {
    again();
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  void again() {
    const GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    glay_layout_result_unref(result);
    result = nullptr;
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
    glay__context_view(context.c, &view);
  }
  const GLAY_Box * box(const char * selector) const {
    return find(glay_box_tree_root(view.boxes), page.el(selector));
  }
};

// Every fragment: its box's place among the elements, its size and where it stands.
std::vector<int64_t> flatten(const Page & p, GLAY_Context * c) {
  std::vector<int64_t> out;
  std::map<const void *, int> names;
  for (int i = 0; i < 16; i++) {
    names[p.el(("#e" + std::to_string(i)).c_str())] = i;
  }
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  if (!res) {
    return out;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    const auto at = names.find(b ? glay_box_node(b) : nullptr);
    out.push_back(at == names.end() ? -1 : at->second);
    out.push_back(glay_unit_to_raw(glay_fragment_size(f).inline_size));
    out.push_back(glay_unit_to_raw(glay_fragment_size(f).block_size));
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      out.push_back(glay_unit_to_raw(glay_fragment_child_offset(f, i).inline_offset));
      out.push_back(glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset));
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

GMARK_Tree_Node * append(Page & p, GMARK_Tree_Node * parent, const char * name) {
  GMARK_Tree_Node * n = nullptr;
  EXPECT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_MATHML, nullptr, name, &n), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_append_child(parent, n), GMARK_TREE_OK);
  return n;
}

void append_text(Page & p, GMARK_Tree_Node * parent, const char * text) {
  GMARK_Tree_Node * n = nullptr;
  EXPECT_EQ(gmark_tree_create_text(p.markup, text, std::strlen(text), &n), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_append_child(parent, n), GMARK_TREE_OK);
}

// `depth` elements of `names` in turn, each in the last, the innermost a token; built through the tree, as a script would.
void nest(Page & p, const std::vector<const char *> & names, size_t depth) {
  GMARK_Tree_Node * n = append(p, p.el("body"), "math");
  for (size_t i = 0; i < depth; i++) {
    n = append(p, n, names[i % names.size()]);
  }
  append_text(p, append(p, n, "mi"), "X");
  p.sync();
}

double seconds(Page & p) {
  double best = 0;
  for (int i = 0; i < 3; i++) {
    Context cx(p);
    const GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
    glay_layout_result_unref(res);
    best = i ? std::min(best, took) : took;
  }
  return best;
}

} // namespace

TEST(MathBoxes, EachBoxSaysWhatItIsOfTheFormula) {
  Laid l("<math id=e0 display=block><mrow id=e1><mi id=e2>X</mi><mtext id=e3>X</mtext></mrow><foo id=e4></foo></math>"
         "<math id=e5><mstyle id=e6></mstyle></math><p id=e8 style='display:block math'>X</p>"
         "<math id=e9 style='display:block'><mi id=e10>X</mi></math>");
  const struct {
    const char * id;
    int element; // -1: none
    GLAY_MathBoxKind kind;
    bool centered, space_like;
  } want[] = {{"#e0", GLAY_MATH_ELEMENT_ROW, GLAY_MATH_BOX_GROUP, true, false}, {"#e1", GLAY_MATH_ELEMENT_ROW, GLAY_MATH_BOX_GROUP, false, false},
      {"#e2", GLAY_MATH_ELEMENT_TOKEN, GLAY_MATH_BOX_OTHER, false, false}, {"#e3", GLAY_MATH_ELEMENT_TOKEN, GLAY_MATH_BOX_SPACE, false, true},
      {"#e5", GLAY_MATH_ELEMENT_ROW, GLAY_MATH_BOX_GROUP, false, true}, {"#e8", -1, GLAY_MATH_BOX_OTHER, false, false},
      {"#e9", -1, GLAY_MATH_BOX_OTHER, false, false}, {"#e10", GLAY_MATH_ELEMENT_TOKEN, GLAY_MATH_BOX_OTHER, false, false}};
  EXPECT_TRUE(l.context.refused.features.empty());
  for (const auto & w : want) {
    const GLAY_Box * b = l.box(w.id);
    ASSERT_NE(b, nullptr) << w.id;
    const GLAY_BoxMath * m = glay__box_math(b);
    ASSERT_EQ(m != nullptr, w.element >= 0) << w.id;
    if (m) {
      EXPECT_EQ(m->element, w.element) << w.id;
      EXPECT_EQ(m->centered, w.centered) << w.id;
      EXPECT_EQ(m->embellishment.space_like, w.space_like) << w.id;
      if (std::strcmp(w.id, "#e0") != 0 && std::strcmp(w.id, "#e5") != 0) {
        EXPECT_EQ(m->kind, w.kind) << w.id;
      }
    }
  }
}

// `annotation` and `annotation-xml` are laid out as `mtext` is, once a style sheet shows them: a row would drop their text.
TEST(MathBoxes, AnAnnotationIsAToken) {
  Laid l("<math><semantics><mrow></mrow><annotation id=e1>XX</annotation></semantics></math>"
         "<math><semantics><mrow></mrow><annotation-xml id=e2>XX</annotation-xml></semantics></math>",
      "semantics > :first-child { display: none; } annotation, annotation-xml { display: block math; } math { font-family: Ahem; }");
  Context fresh(l.page, false);
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(fresh.c, &env, &res, nullptr), GLAY_OK);
  size_t seen = 0;
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    if (b && !glay_box_anonymous(b) && (glay_box_node(b) == l.page.el("#e1") || glay_box_node(b) == l.page.el("#e2"))) {
      seen++;
      ASSERT_NE(glay__box_math(b), nullptr);
      EXPECT_EQ(glay__box_math(b)->element, GLAY_MATH_ELEMENT_TOKEN);
      EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(f).inline_size), 64 * 40);
      EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(f).block_size), 64 * 20);
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  EXPECT_EQ(seen, 2u);
  glay_layout_result_unref(res);
}

// What the parser takes out of a row a script can put there: a box of the row like any other. Text there makes none, and
// `annotation-xml` is a token, whose element children are in its lines. A `br` and bare text make no box, and nothing floats.
TEST(MathBoxes, AnElementOfHtmlInARowIsABoxOfIt) {
  Laid l("<b id=e1>XX</b><i id=e2>X</i><br id=e8><math id=e3><mrow id=e4><mi>X</mi></mrow></math>"
         "<math><semantics><mrow></mrow><annotation-xml id=e5 encoding='text/html'><b id=e6>X</b><i id=e7>X</i></annotation-xml></semantics></math>",
      "semantics > :first-child { display: none; } annotation-xml { display: block math; } math { font-family: Ahem; } #e2 { float: left; }");
  for (const char * id : {"#e1", "#e2", "#e8"}) {
    ASSERT_EQ(gmark_tree_append_child(l.page.el("#e4"), l.page.el(id)), GMARK_TREE_OK);
  }
  append_text(l.page, l.page.el("#e4"), "XXXXX");
  l.page.sync();
  Context fresh(l.page, false);
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_ContextView view{};
  ASSERT_EQ(glay_context_layout(fresh.c, &env, &res, nullptr), GLAY_OK);
  glay__context_view(fresh.c, &view);
  const GLAY_Box * row = find(glay_box_tree_root(view.boxes), l.page.el("#e4"));
  size_t children = 0;
  for (const GLAY_Box * k = glay_box_first_child(row); k; k = glay_box_next_sibling(k)) {
    children++;
  }
  EXPECT_EQ(children, 3u);
  const GLAY_Box * note = find(glay_box_tree_root(view.boxes), l.page.el("#e5"));
  ASSERT_NE(glay__box_math(note), nullptr);
  EXPECT_EQ(glay__box_math(note)->element, GLAY_MATH_ELEMENT_TOKEN);
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    if (glay_fragment_box(f) == row) {
      EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(f).inline_size), 64 * 80) << "four letters of 20px";
    }
    else if (glay_fragment_box(f) == note) {
      EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(f).inline_size), 64 * 40) << "two, in a line";
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
}

// A row is as wide under a constraint as it is laid out: its children in line, a negative margin taken off.
TEST(MathBoxes, ANegativeMarginNarrowsARow) {
  Laid l("<math id=e0><mrow id=e1><mtext style='margin-left:-24px'>X</mtext><mtext>X</mtext></mrow></math>", "math { font-family: Ahem; }");
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(l.result));
  int seen = 0;
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    if (glay_fragment_box(f) == l.box("#e0") || glay_fragment_box(f) == l.box("#e1")) {
      EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(f).inline_size), 64 * 16);
      seen++;
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  EXPECT_EQ(seen, 2);
}

// A styled tree that names no element cannot say which of MathML's a box is.
TEST(MathBoxes, WithoutElementNamesAFormulaIsRefused) {
  Page p("<math><mi>X</mi></math>", kBody, false, true);
  GLAY_StyledTree t = *p.t();
  t.element_name = nullptr;
  p.tree = &t;
  Context cx(p, false);
  const GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
  EXPECT_EQ(cx.refused.features, std::vector<std::string>{"a formula in a styled tree without element_name (-)"});
  glay_layout_result_unref(res);
}

// The anonymous row that msqrt, mpadded and mtd put their children in.
TEST(MathBoxes, AnAnonymousRowIsARowOfNoElement) {
  Laid l("<math id=e0><mi id=e1>X</mi></math>");
  GLAY_Box * row = nullptr;
  GLAY_Box * in = const_cast<GLAY_Box *>(l.box("#e0"));
  ASSERT_EQ(glay__gen_math_anonymous_row(l.context.c, in, &row, nullptr), GLAY_OK);
  ASSERT_NE(glay__box_math(row), nullptr);
  EXPECT_EQ(glay__box_math(row)->element, GLAY_MATH_ELEMENT_ROW);
  EXPECT_EQ(glay__box_math(row)->kind, GLAY_MATH_BOX_GROUP);
  EXPECT_TRUE(glay_box_anonymous(row));
  EXPECT_EQ(glay_box_node(row), nullptr);
  EXPECT_EQ(glay_box_parent(row), in);
}

// One edit after another of a formula and of what is around it, against a context made from the page as it is.
TEST(MathBoxes, AnEditedFormulaIsLaidOutAsFromScratch) {
  const char * const body = "<div id=e0>XX <math id=e1><mrow id=e2><mi id=e3>X</mi><mtext id=e4>p</mtext></mrow><mn id=e5>&Eacute;</mn>"
                            "<mstyle id=e6><mtext id=e7>X<span id=e8>p</span></mtext></mstyle></math> XX</div>"
                            "<math id=e9 display=block><mrow id=e10><mi id=e11>X</mi></mrow><semantics id=e12><mrow id=e13></mrow>"
                            "<annotation-xml encoding='text/html' id=e14><b id=e15>X</b></annotation-xml></semantics></math>";
  const char * const styles[] = {"", "display:none", "display:contents", "display:block", "display:inline", "display:inline-block",
      "display:block math", "display:inline math", "display:flex", "font-size:10px", "font-size:33px", "width:70px", "width:5px",
      "min-width:30%", "height:9px", "padding:3px 5px", "border:2px solid", "margin:-3px 4px 5px 6px", "margin:auto", "direction:rtl",
      "position:absolute", "position:relative;left:3px", "float:left", "vertical-align:5px", "writing-mode:vertical-rl", "overflow:hidden",
      "overflow:scroll", "contain:layout", "contain:size", "white-space:pre", "math-style:normal", "math-style:compact",
      "math-shift:compact", "math-depth:3;font-size:math", "opacity:.5", "text-indent:7px", "letter-spacing:2px"};
  const char * const texts[] = {"X", "p", "XX XX", "", " ", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX"};
  std::mt19937 rng(20261221);
  size_t hits = 0, compared = 0;
  for (int seq = 0; seq < 25; seq++) {
    Page live(body, kBody, false, true, glay_test_fonts(true)), shadow(body, kBody, false, true, glay_test_fonts(true));
    Context cx(live, false); // the reporting form: a float of a block container is refused still
    flatten(live, cx.c);
    for (int step = 0; step < 16; step++) {
      GLAY_Change change{};
      std::string said;
      if (rng() % 4 == 0) {
        const char * const sel = std::vector<const char *>{"#e3", "#e4", "#e5", "#e8", "#e11", "#e15"}[rng() % 6];
        const char * const text = texts[rng() % (sizeof texts / sizeof texts[0])];
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_node_set_data(gmark_tree_node_first_child(p->el(sel)), text, std::strlen(text)), GMARK_TREE_OK);
          p->sync();
        }
        change = {gmark_tree_node_first_child(live.el(sel)), GLAY_CHANGE_TEXT};
        said = std::string(sel) + " text " + text;
      }
      else {
        const std::string sel = "#e" + std::to_string(rng() % 16);
        std::string style = styles[rng() % (sizeof styles / sizeof styles[0])];
        if (rng() % 2) {
          style += std::string(";") + styles[rng() % (sizeof styles / sizeof styles[0])];
        }
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel.c_str()), nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
          p->sync();
        }
        change = {live.el(sel.c_str()), GLAY_CHANGE_STYLE};
        said = sel + " " + style;
      }
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      const uint64_t before = glay_context_stats(cx.c).cache_hits;
      const std::vector<int64_t> got = flatten(live, cx.c);
      hits += glay_context_stats(cx.c).cache_hits > before;
      Context fresh(shadow, false);
      ASSERT_EQ(got, flatten(shadow, fresh.c)) << "sequence " << seq << " step " << step << ": " << said;
      compared++;
    }
  }
  EXPECT_EQ(compared, 400u);
  EXPECT_GT(hits, 10u); /* (most of these styles make the boxes again, with nothing cached) */
}

TEST(MathBoxes, ADeepFormulaTakesNoStack) {
  for (const std::vector<const char *> & names : {std::vector<const char *>{"mrow"}, {"mtext"}, {"mtext", "math"}, {"mstyle", "mi", "math"}}) {
    Page p("", kBody, false, true);
    nest(p, names, 1500);
    Context cx(p);
    EXPECT_TRUE(RunOnSmallStack(64 * 1024, [&] {
      const GLAY_Environment env = viewport(800, 600);
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Result r = glay_context_layout(cx.c, &env, &res, nullptr);
      glay_layout_result_unref(res);
      return r == GLAY_OK;
    })) << names[0];
  }
}

// Eight times the formula costs about eight times as much (twice that is allowed), deep or long.
TEST(MathBoxes, LayoutTimeGrowsAsTheFormulaDoes) {
  for (const std::vector<const char *> & names : {std::vector<const char *>{"mrow"}, {"mtext"}, {"mtext", "math"}}) {
    double took[2];
    for (int i = 0; i < 2; i++) {
      Page p("", kBody, false, true);
      nest(p, names, i ? 1200 : 150);
      took[i] = seconds(p);
    }
    EXPECT_LT(took[1], 16 * took[0]) << names[0] << ": " << took[0] << " s at the shallow end";
  }
  double took[2];
  for (int i = 0; i < 2; i++) {
    Page p("", kBody, false, true);
    GMARK_Tree_Node * row = append(p, append(p, p.el("body"), "math"), "mrow");
    for (int k = 0; k < (i ? 2000 : 250); k++) {
      append_text(p, append(p, row, "mi"), "X");
    }
    p.sync();
    took[i] = seconds(p);
  }
  EXPECT_LT(took[1], 16 * took[0]) << took[0] << " s for the short row";
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
