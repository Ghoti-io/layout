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

// The tables of a formula: which boxes an `mtable`, an `mtr` and an `mtd` make, the axis a table stands on and how the row in a
// cell is placed (design.md, section 20). The browsers' answers to more of them are the corpus's, math-table-*.

#include "../test_helpers.h"

#include <ghoti.io/layout/math.h>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/core/box_math.h"
// (box_internal.h has a flexible array member, which C++ has none of)
GLAY_BoxMath * glay__box_math(const GLAY_Box * box);
}

#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../math_fonts.h"

namespace {

using Numbers = std::vector<double>;

double Px(GLAY_Unit u) {
  return static_cast<double>(glay_unit_to_raw(u)) / 64;
}

GLAY_Result match(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static std::map<std::string, const GFNT_Face *> kept;
  const std::string family = query->family_count ? query->families[0] : "";
  const GFNT_Face *& face = kept[family.find('.') == std::string::npos ? "" : family];
  if (!face) {
    face = family.find('.') == std::string::npos ? glay_test_ahem() : math_fonts::pinned("../" + family);
  }
  out->faces = &face;
  out->variations = nullptr;
  out->count = face ? 1 : 0;
  return GLAY_OK;
}

const GLAY_Fonts * fonts() {
  static GLAY_Fonts t{};
  t.size = sizeof t;
  t.match = &match;
  return &t;
}

struct MathPage : Page {
  MathPage(const std::string & body, const std::string & sheet, bool user_agent)
      : Page(body, sheet, false, user_agent, fonts(), nullptr, nullptr, nullptr, nullptr, user_agent) {
    EXPECT_EQ(gmark_cssom_document_register_mathml_presentational_hints(doc, nullptr), GMARK_CSS_OK);
    sync();
  }
};

struct Fragments {
  MathPage page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  explicit Fragments(const std::string & body, const std::string & sheet, bool user_agent = true)
      : page(body, sheet, user_agent), context(page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts()) {
    again();
  }
  void again() {
    glay_layout_result_unref(result);
    result = nullptr;
    const GLAY_Environment env = viewport(4000, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  }
  ~Fragments() {
    glay_layout_result_unref(result);
  }
  // The fragment of an element, and where its first child stands in it.
  const GLAY_Fragment * at(const char * selector) const {
    const GMARK_Tree_Node * node = page.el(selector);
    std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(result));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      const GLAY_Box * b = glay_fragment_box(f);
      if (b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        return f;
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    ADD_FAILURE() << selector;
    return nullptr;
  }
  Numbers child(const char * selector, size_t i) const {
    const GLAY_LogicalOffset o = glay_fragment_child_offset(at(selector), i);
    return {Px(o.inline_offset), Px(o.block_offset)};
  }
};

// Its axis is 0.258em above the baseline: 64.5px.
const char * const kFont = "body{font:20px/1 Ahem}math{font-family:'STIXTwoMath-Regular.otf';font-size:250px}mtd{padding:0}";

std::string space(int width, int height, const char * id = "") {
  return "<mspace " + std::string(id) + " width=" + std::to_string(width) + "px height=" + std::to_string(height) + "px></mspace>";
}

// Every fragment: its box's element, its size, its baselines and where it stands.
std::vector<int64_t> flatten(const Fragments & f) {
  std::vector<int64_t> out;
  std::map<const void *, int> names;
  for (int i = 0; i < 16; i++) {
    names[f.page.el(("#e" + std::to_string(i)).c_str())] = i;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(f.result));
  while (!todo.empty()) {
    const GLAY_Fragment * g = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(g);
    const auto at = names.find(b ? glay_box_node(b) : nullptr);
    const GLAY_Baselines lines = glay_fragment_baselines(g);
    out.insert(out.end(), {at == names.end() ? -1 : at->second, glay_unit_to_raw(glay_fragment_size(g).inline_size),
                              glay_unit_to_raw(glay_fragment_size(g).block_size), lines.has_first ? glay_unit_to_raw(lines.first) : -1});
    for (size_t i = 0; i < glay_fragment_child_count(g); i++) {
      out.push_back(glay_unit_to_raw(glay_fragment_child_offset(g, i).inline_offset));
      out.push_back(glay_unit_to_raw(glay_fragment_child_offset(g, i).block_offset));
      todo.push_back(glay_fragment_child(g, i));
    }
  }
  return out;
}

const GLAY_BoxMath * math_of(const Fragments & f, const char * selector) {
  return glay__box_math(glay_fragment_box(f.at(selector)));
}

} // namespace

TEST(MathTable, TheBoxesAreThoseOfATableWithARowInEachCell) {
  Fragments f("<math id=m><mtable id=t><mtr id=r><mtd id=d>" + space(10, 10) + space(10, 10) + "</mtd></mtr></mtable><mrow id=o style='display:inline-table'>" +
          space(10, 10) + "</mrow></math>",
      kFont);
  EXPECT_TRUE(f.context.refused.features.empty());
  ASSERT_NE(math_of(f, "#t"), nullptr);
  EXPECT_EQ(math_of(f, "#t")->element, GLAY_MATH_ELEMENT_TABLE);
  EXPECT_EQ(math_of(f, "#t")->embellishment.core, nullptr);
  EXPECT_EQ(math_of(f, "#r"), nullptr);
  EXPECT_EQ(math_of(f, "#d"), nullptr);
  EXPECT_EQ(math_of(f, "#o"), nullptr) << "a table that is no mtable";
  const GLAY_Box * row = glay_box_first_child(glay_fragment_box(f.at("#d")));
  ASSERT_NE(row, nullptr);
  EXPECT_TRUE(glay_box_anonymous(row));
  EXPECT_EQ(glay_box_next_sibling(row), nullptr);
  ASSERT_NE(glay__box_math(row), nullptr);
  EXPECT_EQ(glay__box_math(row)->element, GLAY_MATH_ELEMENT_ROW);
  EXPECT_NE(glay_box_next_sibling(glay_box_first_child(row)), nullptr);
}

TEST(MathTable, TheCenterIsOnTheAxisOfItsOwnFont) {
  const struct {
    const char * style;
    double table, mark; // from the top of the formula, whose mark has no size and is on the baseline
  } cases[] = {
      {"", 0, 20 + 64.5},
      {"font-size:500px", 0, 20 + 129},
      {"height:101px", 0, 50.5 + 64.5},
      {"border:solid;border-width:10px 0 30px", 0, 40 + 64.5},
      {"margin:10px 0 40px", 10, 10 + 20 + 64.5},
      {"vertical-align:top", 0, 20 + 64.5},
      {"contain:layout", 0, 40}, // it has no baseline of its own, and stands on the parent's
  };
  for (const auto & c : cases) {
    Fragments f("<math id=m>" + space(0, 0) + "<mtable style='" + c.style + "'><mtr><mtd>" + space(30, 40) + "</mtd></mtr></mtable></math>", kFont);
    EXPECT_EQ(f.child("#m", 0)[1], c.mark) << c.style;
    EXPECT_EQ(f.child("#m", 1)[1], c.table) << c.style;
  }
  // One that is no mtable is on the baseline of its first row.
  Fragments f("<math id=m>" + space(0, 0) + "<mrow style='display:inline-table'>" + space(30, 40) + "</mrow></math>", kFont);
  EXPECT_EQ(f.child("#m", 0)[1], 40);
}

// The user-agent sheet makes every formula horizontal with `!important`, so only a document without it has one in a column. The axis
// is above the baseline there too, which in `vertical-lr` alone is toward the block's end.
TEST(MathTable, TheAxisIsOnTheLineOverSideInAColumn) {
  const std::string sheet = std::string(kFont) + "html,body{display:block}head{display:none}math,mspace{display:block math}mtable{display:inline-table}" +
      "mtr{display:table-row}mtd{display:table-cell}";
  const std::string body = "<math id=m><mspace></mspace><mtable><mtr><mtd><mspace style='inline-size:30px;block-size:40px'></mspace></mtd></mtr></mtable></math>";
  const struct {
    const char * mode;
    double mark, table; // from the block's start; the formula is 84.5 across
  } cases[] = {{"horizontal-tb", 84.5, 0}, {"vertical-rl", 84.5, 0}, {"sideways-rl", 84.5, 0}, {"sideways-lr", 84.5, 0}, {"vertical-lr", 0, 44.5}};
  for (const auto & c : cases) {
    Fragments f(body, sheet + "math{writing-mode:" + c.mode + "}", false);
    EXPECT_TRUE(f.context.refused.features.empty()) << c.mode;
    EXPECT_EQ(Px(glay_fragment_size(f.at("#m")).block_size), 84.5) << c.mode;
    EXPECT_EQ(f.child("#m", 0)[1], c.mark) << c.mode;
    EXPECT_EQ(f.child("#m", 1)[1], c.table) << c.mode;
  }
}

// The table made around a row that is in none is sized as one an author wrote: a percentage of a cell's makes it wider than its
// content, up to what there is.
TEST(MathTable, ATableMadeForARowIsSizedAsATable) {
  const std::string row = "<mtr id=r><mtd id=d style='width:20%'>" + space(20, 10) + "</mtd><mtd>" + space(80, 10) + "</mtd></mtr>";
  const struct {
    int room;
    double table, cell;
  } cases[] = {{1000, 100, 20}, {60, 100, 20}};
  for (const auto & c : cases) {
    for (const std::string & body : {row, "<mtable>" + row + "</mtable>"}) {
      Fragments f("<div style='width:" + std::to_string(c.room) + "px'><math display=block>" + body + "</math></div>", kFont);
      EXPECT_EQ(Px(glay_fragment_size(f.at("#r")).inline_size), c.table) << c.room << body;
      EXPECT_EQ(Px(glay_fragment_size(f.at("#d")).inline_size), c.cell) << c.room << body;
    }
  }
  const std::string wide = "<mtr id=r><mtd id=d style='width:50%'>" + space(20, 10) + "</mtd><mtd>" + space(80, 10) + "</mtd></mtr>";
  for (const std::string & body : {wide, "<mtable>" + wide + "</mtable>"}) {
    Fragments f("<math display=block>" + body + "</math>", kFont);
    EXPECT_EQ(Px(glay_fragment_size(f.at("#r")).inline_size), 160) << body;
    EXPECT_EQ(Px(glay_fragment_size(f.at("#d")).inline_size), 80) << body;
  }
}

TEST(MathTable, TextAlignPlacesTheRowOfACell) {
  const struct {
    const char * style;
    double x;
  } cases[] = {{"", 40}, {"text-align:left", 0}, {"text-align:right", 80}, {"text-align:center", 40}, {"text-align:end", 80}, {"text-align:justify", 0},
      {"text-align:right;text-align-last:left", 0}, {"text-align:left;text-align-last:right", 80}, {"text-align:left;text-align-last:center", 40},
      {"text-align:right;text-align-last:start", 0}, {"text-align:left;text-align-last:end", 80}, {"direction:rtl;text-align:left", 80},
      {"direction:rtl;text-align:right", 0}, {"direction:rtl", 40}, {"width:10px;text-align:right", 80}};
  for (const auto & c : cases) {
    Fragments f("<math><mtable><mtr><mtd id=d style='" + std::string(c.style) + "'>" + space(20, 10) + "</mtd></mtr><mtr><mtd>" + space(100, 10) +
            "</mtd></mtr></mtable></math>",
        kFont);
    const GLAY_Fragment * row = glay_fragment_child(f.at("#d"), 0);
    EXPECT_EQ(Px(glay_fragment_child_offset(row, 0).inline_offset), c.x) << c.style;
  }
  // What is wider than its cell is at the start, whatever the value.
  Fragments f("<math><mtable style='table-layout:fixed;width:30px'><mtr><mtd id=d style='text-align:right'>" + space(100, 10) + "</mtd></mtr></mtable></math>", kFont);
  EXPECT_EQ(Px(glay_fragment_child_offset(glay_fragment_child(f.at("#d"), 0), 0).inline_offset), 0);
}

// A string aligns the cells of a column by a character in their text (CSS Text 4). An `mtd` has no text of its own, whatever its
// tokens have, so its row ends where the character would begin: in Ahem at 10px, 10px before its end and 5px before its center.
// No browser has it; the values are worked by hand.
TEST(MathTable, AStringAlignsTheRowOfACellByItsEnd) {
  const std::string sheet = std::string(kFont) + "mtd{font:10px/1 Ahem;text-align:'X'}";
  const auto x = [](const Fragments & f, const char * cell) {
    const GLAY_Fragment * row = glay_fragment_child(f.at(cell), 0);
    return Px(glay_fragment_child_offset(f.at(cell), 0).inline_offset) + Px(glay_fragment_child_offset(row, 0).inline_offset);
  };
  const struct {
    const char * table, * a, * b;
    double width, xa, xb;
  } cases[] = {{"", "", "", 110, 80, 0}, // each row ends on the axis, and the character's 10px stay empty
      {"width:200px", "", "", 200, 170, 90},
      {"width:60px;table-layout:fixed", "", "", 60, 30, 0},  // no further than its cell goes
      {"width:105px;table-layout:fixed", "", "", 105, 75, 0},
      {"", "padding-right:7px", "", 117, 80, 0}, // the axis is 12px from the right for both
      {"", "", "padding-left:7px", 117, 87, 7},
      {"", "text-align:right", "", 110, 90, 0},
      {"", "text-align:''", "", 110, 85, 0},                 // of no width: it ends on the axis itself
      {"direction:rtl", "", "", 110, 10, 10}};
  for (const auto & c : cases) {
    Fragments f("<math><mtable id=t style='" + std::string(c.table) + "'><mtr><mtd id=a style=\"" + c.a + "\">" + space(20, 10) + "</mtd></mtr><mtr><mtd id=b style=\"" + c.b +
            "\">" + space(100, 10) + "</mtd></mtr></mtable></math>",
        sheet);
    const std::string what = std::string(c.table) + "|" + c.a + "|" + c.b;
    EXPECT_TRUE(f.context.refused.features.empty()) << what;
    EXPECT_EQ(Px(glay_fragment_size(f.at("#a")).inline_size), c.width) << what;
    EXPECT_EQ(x(f, "#a"), c.xa) << what;
    EXPECT_EQ(x(f, "#b"), c.xb) << what;
  }
  // The character in a token is not looked for, and a cell with nothing in it asks for no room.
  Fragments token("<math><mtable><mtr><mtd id=a><mtext id=n style='font:10px/1 Ahem'>1X22</mtext></mtd></mtr><mtr><mtd id=b></mtd></mtr></mtable></math>", sheet);
  EXPECT_EQ(Px(glay_fragment_size(token.at("#a")).inline_size), 50);
  EXPECT_EQ(x(token, "#a"), 0);
  Fragments empty("<math><mtable><mtr><mtd id=b></mtd></mtr></mtable></math>", sheet);
  EXPECT_EQ(Px(glay_fragment_size(empty.at("#b")).inline_size), 0);
  // Beside a cell that has text, the row ends where that text's character begins, and is moved when the axis is: the block in the
  // inline-block is restyled in place, so every box is kept.
  const std::string cell = "<mtext id=c style=\"display:table-cell;padding:0;font:10px/1 Ahem;text-align:'X'\">1X<span style='display:inline-block'><div id=w style='width:20px;height:5px'></div></span></mtext>";
  Fragments mixed("<math><mtable style='table-layout:fixed;width:100px'><mtr><mtd id=a>" + space(20, 10) + "</mtd></mtr><mtr>" + cell + "</mtr></mtable></math>", sheet);
  EXPECT_TRUE(mixed.context.refused.features.empty());
  EXPECT_EQ(x(mixed, "#a"), 50); // the center is 25px from the right
  GMARK_Tree_Node * w = mixed.page.el("#w");
  ASSERT_EQ(gmark_tree_element_set_attribute(w, nullptr, nullptr, "style", "width:40px;height:5px", 21), GMARK_TREE_OK);
  mixed.page.sync();
  const GLAY_Change change{w, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(mixed.context.c, &change, 1, nullptr), GLAY_OK);
  mixed.again();
  EXPECT_EQ(x(mixed, "#a"), 30);
}

TEST(MathTable, WhatIsNotBuiltIsRefusedByName) {
  // The table needs a font for its axis; without one the formula is refused and no table made.
  Page p("<math style='display:block'><mtable id=t><mtr><mtd></mtd></mtr></mtable></math>", "", false, true);
  Context bare(p, false, GLAY_DOCUMENT_NO_QUIRKS, nullptr);
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(bare.c, &env, &res, nullptr), GLAY_OK);
  EXPECT_EQ(bare.refused.features, std::vector<std::string>{"a formula (no fonts given) (-)"});
  glay_layout_result_unref(res);
}

// A changed style gives what a layout from scratch does: the row shares its cell's style, and the axis its table's font.
TEST(MathTable, ChangesGiveWhatALayoutFromScratchDoes) {
  const std::string body = "<math id=e0>" + space(5, 5, "id=e1") + "<mtable id=e2><mtr id=e3><mtd id=e4>" + space(20, 10, "id=e5") + "<mo id=e6>(</mo></mtd><mtd id=e7>" +
      space(30, 60, "id=e8") + "</mtd></mtr><mtr id=e9><mtd id=e10 columnspan=2>" + space(150, 20, "id=e11") + "</mtd></mtr></mtable></math>";
  const char * const styles[] = {"", "text-align:right", "text-align:left", "text-align:'X'", "text-align:'YY'", "font-size:100px", "padding:7px 3px", "display:none", "display:inline-table", "display:block",
      "display:table-cell", "position:relative;top:5px", "vertical-align:top", "contain:layout", "width:200px", "direction:rtl", "border:3px solid"};
  std::mt19937 random(12);
  Fragments live(body, kFont);
  for (int step = 0; step < 100 && !HasFailure(); step++) {
    const std::string id = "#e" + std::to_string(random() % 12), style = styles[random() % (sizeof styles / sizeof styles[0])];
    GMARK_Tree_Node * e = live.page.el(id.c_str());
    ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
    live.page.sync();
    const GLAY_Change change{e, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(live.context.c, &change, 1, nullptr), GLAY_OK);
    live.again();
    std::vector<int64_t> fresh;
    {
      Context scratch(live.page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
      const GLAY_Environment env = viewport(4000, 600);
      GLAY_LayoutResult * res = nullptr;
      ASSERT_EQ(glay_context_layout(scratch.c, &env, &res, nullptr), GLAY_OK);
      std::swap(res, live.result);
      fresh = flatten(live);
      std::swap(res, live.result);
      glay_layout_result_unref(res);
    }
    EXPECT_EQ(flatten(live), fresh) << "step " << step << ": " << id << " " << style;
  }
}

// A table in a cell of a table, each between parentheses that are stretched to it: twice as deep is twice the work, or little more.
TEST(MathTable, NestedTablesAreMeasuredOnce) {
  const auto work = [](int depth) {
    std::string inner = space(10, 10);
    for (int i = 0; i < depth; i++) {
      inner = "<mo>(</mo><mtable><mtr><mtd>" + inner + "</mtd><mtd>" + space(5, 5) + "</mtd></mtr></mtable><mo>)</mo>";
    }
    Page p("<math>" + inner + "</math>", kFont, false, true, fonts());
    return glay_test_work(Context(p, false, GLAY_DOCUMENT_NO_QUIRKS, fonts()), viewport(4000, 600));
  };
  glay_test_expect_linear(work(7), work(14), 2, "nested tables of a formula");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
