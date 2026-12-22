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

// What a later slice builds has its files, its modes and its entry already, and each refuses by the slice's name: nothing
// is laid out as something else. A slice that builds one of these takes its line out.

#include "../test_helpers.h"

#include <string>
#include <utility>
#include <vector>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/break_internal.h"
#include "../../src/flow/frameset_internal.h"
#include "../../src/flow/math_internal.h"
#include "../../src/flow/multicol_internal.h"
#include "../../src/flow/page_internal.h"
#include "../../src/flow/table_internal.h"
}

namespace {

// What laying a box of `mode` out fails with, as "feature: message".
std::string refusal(const GLAY_Mode * mode) {
  GLAY_BoxTree * tree = nullptr;
  GLAY_Box * box = nullptr;
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_BoxInit init{};
  init.anonymous = true;
  init.mode = mode;
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  s.available_inline = {GLAY_SIZE_DEFINITE, glay_unit_from_raw(6400, nullptr)};
  EXPECT_EQ(glay_box_tree_create(nullptr, nullptr, &tree, nullptr), GLAY_OK);
  EXPECT_EQ(glay_box_tree_append(tree, nullptr, &init, &box, nullptr), GLAY_OK);
  EXPECT_EQ(glay_layout(box, &s, nullptr, nullptr, &res, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_EQ(res, nullptr);
  glay_box_tree_destroy(tree);
  return std::string(e.field ? e.field : "") + ": " + (e.message ? e.message : "");
}

std::string said(const GLAY_Error & e) {
  return std::string(e.field ? e.field : "") + ": " + (e.message ? e.message : "");
}

} // namespace

TEST(Unbuilt, EveryModeRefusesByItsSlice) {
  GLAY_BlockModeData base{};
  GLAY_TableModes table;
  GLAY_MulticolModes multicol;
  GLAY_FramesetModes frameset;
  GLAY_PageModes page;
  GLAY_MathModes math;
  glay__table_modes_init(&table, &base);
  glay__multicol_modes_init(&multicol, &base);
  glay__frameset_modes_init(&frameset, &base);
  glay__page_modes_init(&page, &base);
  glay__math_modes_init(&math, &base);
  EXPECT_EQ(refusal(&table.grid), "layout of a table: Slice 7.T3 builds this");
  EXPECT_EQ(refusal(&table.part), "layout of a part of a table: Slice 7.T3 builds this");
  EXPECT_EQ(refusal(&table.wrapper), "layout of a table with its captions: Slice 7.T5 builds this");
  EXPECT_EQ(refusal(&multicol.container), "layout of a multi-column container: Slice 7.M1 builds this");
  EXPECT_EQ(refusal(&frameset.frameset), "layout of a frameset: Slice 7.T8 builds this");
  EXPECT_EQ(refusal(&page.page), "layout of a page: Slice 7.P1 builds this");
  EXPECT_EQ(refusal(&math.row), "layout of a row of a formula: Slice 8.7 builds this");
  EXPECT_EQ(refusal(&math.token), "layout of a token of a formula: Slice 8.7 builds this");
  EXPECT_EQ(refusal(&math.op), "layout of a math operator: Slice 8.8 builds this");
  EXPECT_EQ(refusal(&math.space), "layout of a space of a formula: Slice 8.9 builds this");
  EXPECT_EQ(refusal(&math.fraction), "layout of a fraction: Slice 8.9 builds this");
  EXPECT_EQ(refusal(&math.radical), "layout of a radical: Slice 8.9 builds this");
  EXPECT_EQ(refusal(&math.scripts), "layout of scripts: Slice 8.10 builds this");
  EXPECT_EQ(refusal(&math.table), "layout of a table of a formula: Slice 8.12 builds this");
}

// The part a display value makes a box is what sends it to the table's box generation; the refusal it meets there names
// the same feature and slice as any other, so only the part itself shows that it was read.
TEST(Unbuilt, EveryTableDisplayHasItsPart) {
  const std::vector<std::pair<std::string, GLAY_TableRole>> cases = {
      {"table", GLAY_TABLE_ROLE_TABLE},
      {"block table", GLAY_TABLE_ROLE_TABLE},
      {"inline-table", GLAY_TABLE_ROLE_INLINE_TABLE},
      {"inline table", GLAY_TABLE_ROLE_INLINE_TABLE},
      {"run-in table", GLAY_TABLE_ROLE_TABLE},
      {"table-row-group", GLAY_TABLE_ROLE_ROW_GROUP},
      {"table-header-group", GLAY_TABLE_ROLE_HEADER_GROUP},
      {"table-footer-group", GLAY_TABLE_ROLE_FOOTER_GROUP},
      {"table-row", GLAY_TABLE_ROLE_ROW},
      {"table-cell", GLAY_TABLE_ROLE_CELL},
      {"table-column-group", GLAY_TABLE_ROLE_COLUMN_GROUP},
      {"table-column", GLAY_TABLE_ROLE_COLUMN},
      {"table-caption", GLAY_TABLE_ROLE_CAPTION},
      {"block", GLAY_TABLE_ROLE_NONE},
      {"grid-lanes", GLAY_TABLE_ROLE_NONE},
      {"run-in flex", GLAY_TABLE_ROLE_NONE},
  };
  GLAY_FlowProps props;
  ASSERT_EQ(glay__flow_props_init(&props, registry(), nullptr), GLAY_OK);
  for (const auto & [display, role] : cases) {
    Page p("<div id=a></div>", "#a{display:" + display + "}");
    GMARK_CSS_Computed_Style * style = nullptr;
    uint64_t version = 0;
    ASSERT_EQ(p.t()->style(p.t()->user, p.el("#a"), GLAY_PSEUDO_NONE, &style, &version, nullptr), GLAY_OK);
    GLAY_DisplayRead read{};
    EXPECT_EQ(glay__read_display(&props, style, &read, nullptr), GLAY_OK) << display;
    EXPECT_EQ(read.table, role) << display;
    gmark_css_computed_free(style);
  }
}

// What step 8 refuses, by the element: under a root laid out as a block, each makes no box and names its slice.
TEST(Unbuilt, EveryMathMLElementNamesItsSlice) {
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"mrow", "display: block math (8.7)"},
      {"mstyle", "display: block math (8.7)"},
      {"unheard-of", "display: block math (8.7)"},
      {"mi", "display: block math (8.7)"},
      {"mtext", "display: block math (8.7)"},
      {"mo", "MathML mo (8.8)"},
      {"mspace", "MathML mspace (8.9)"},
      {"mpadded", "MathML mpadded (8.9)"},
      {"mfrac", "MathML mfrac (8.9)"},
      {"msqrt", "MathML msqrt (8.9)"},
      {"mroot", "MathML mroot (8.9)"},
      {"msub", "MathML msub (8.10)"},
      {"msup", "MathML msup (8.10)"},
      {"msubsup", "MathML msubsup (8.10)"},
      {"munder", "MathML munder (8.10)"},
      {"mover", "MathML mover (8.10)"},
      {"munderover", "MathML munderover (8.10)"},
      {"mmultiscripts", "MathML mmultiscripts (8.10)"},
      {"mtable", "a table of MathML (8.12)"},
      {"mtr", "a table of MathML (8.12)"},
      {"mtd", "a table of MathML (8.12)"},
      {"mi style='display:table'", "a table of MathML (8.12)"},
  };
  for (const auto & [tag, want] : cases) {
    const std::string name = tag.substr(0, tag.find(' '));
    Page p("<math id=m style='display:block'><" + tag + " id=t>x</" + name + "></math>", "#m,#t{math-style:normal;math-shift:normal}", false, true);
    Context cx(p, false);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
    EXPECT_EQ(cx.refused.features, std::vector<std::string>{want}) << tag;
    glay_layout_result_unref(res);
  }
}

// An element's box takes its layout from its name, and a formula's two inherited properties are read where they are set.
TEST(Unbuilt, MathMLIsRead) {
  EXPECT_EQ(glay__math_element("mn"), GLAY_MATH_ELEMENT_TOKEN);
  EXPECT_EQ(glay__math_element("munder"), GLAY_MATH_ELEMENT_UNDER);
  EXPECT_EQ(glay__math_element("math"), GLAY_MATH_ELEMENT_ROW);
  EXPECT_EQ(glay__math_element("MN"), GLAY_MATH_ELEMENT_ROW) << "MathML's names are case-sensitive";
  GLAY_FlowProps props;
  ASSERT_EQ(glay__flow_props_init(&props, registry(), nullptr), GLAY_OK);
  struct Case {
    const char * id;
    bool math, inline_math, style, shift;
  };
  Page p("<math id=i><mi id=t style='math-shift:compact'>x</mi></math><math id=b display=block><mi id=n>x</mi></math><p id=p>x</p>", "",
      false, true);
  for (const Case & k : {Case{"#i", true, true, true, false}, Case{"#t", true, false, true, true}, Case{"#b", true, false, false, false},
           Case{"#n", true, false, false, false}, Case{"#p", false, false, false, false}}) {
    GMARK_CSS_Computed_Style * style = nullptr;
    uint64_t version = 0;
    ASSERT_EQ(p.t()->style(p.t()->user, p.el(k.id), GLAY_PSEUDO_NONE, &style, &version, nullptr), GLAY_OK);
    GLAY_DisplayRead read{};
    EXPECT_EQ(glay__read_display(&props, style, &read, nullptr), GLAY_OK) << k.id;
    EXPECT_EQ(read.math, k.math) << k.id;
    EXPECT_EQ(read.inline_math, k.inline_math) << k.id;
    EXPECT_EQ(glay__math_style_compact(&props, style), k.style) << k.id;
    EXPECT_EQ(glay__math_shift_compact(&props, style), k.shift) << k.id;
    gmark_css_computed_free(style);
  }
}

TEST(Unbuilt, ABoxResumedAfterABreakIsRefused) {
  GLAY_Error e{};
  EXPECT_EQ(glay__block_resume(nullptr, nullptr, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_EQ(said(e), "fragmentation of a block box: Slice 7.B1 builds this");
  EXPECT_EQ(glay__monolith_resume(nullptr, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_EQ(said(e), "fragmentation of a replaced element: Slice 7.B3 builds this");
}

// A frameset laid out as the block its display says would put its frames one under the other.
TEST(Unbuilt, AFramesetIsRefusedAndMakesNoBox) {
  Page p("", "", false, false, nullptr, nullptr, nullptr, nullptr,
      "<!DOCTYPE html><html><frameset id=f cols='50%,*'><frame id=a><frame id=b></frameset></html>");
  Context cx(p, false);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
  ASSERT_EQ(cx.refused.features.size(), 1u);
  EXPECT_EQ(cx.refused.features[0], "frameset (7.T8)");
  const GLAY_Fragment * root = glay_fragment_child(glay_layout_result_fragment(res), 0);
  ASSERT_NE(root, nullptr);
  EXPECT_EQ(glay_box_node(glay_fragment_box(root)), p.el("html"));
  EXPECT_EQ(glay_fragment_child_count(root), 0u);
  glay_layout_result_unref(res);
}

// The entry for pages holds its caller to the contract it documents, and then refuses.
TEST(Unbuilt, PagesCheckTheirInputAndAreRefused) {
  Page p("<div>X</div>");
  GLAY_StyledTree paged = *p.t();
  Context plain(p);
  EXPECT_FALSE(glay_styled_tree_has(&paged, GLAY_STYLED_CB_PAGE_STYLE));
  paged.page_style = [](void *, const GMARK_CSS_Page_Context *, GLAY_Pseudo, const GMARK_CSS_Computed_Style *,
                         GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error *) {
    *out = nullptr;
    *version = 0;
    return GLAY_OK;
  };
  p.tree = &paged;
  Context cx(p);
  GLAY_Environment env = viewport();
  GLAY_PageInput in{};
  GLAY_Page page{};
  in.size = sizeof in;
  page.size = sizeof page;
  in.number = 1;
  in.width = glay_unit_from_raw(64 * 600, nullptr);
  in.height = glay_unit_from_raw(64 * 800, nullptr);
  auto fails = [&](GLAY_Context * c, const GLAY_PageInput & input, GLAY_Result want) {
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout_page(c, &input, &env, &page, &e), want);
    EXPECT_EQ(page.result, nullptr);
    return std::string(e.field ? e.field : "");
  };
  EXPECT_EQ(fails(cx.c, in, GLAY_ERR_UNSUPPORTED), "layout in pages");
  EXPECT_EQ(fails(plain.c, in, GLAY_ERR_UNSUPPORTED), "page_style");
  EXPECT_EQ(fails(nullptr, in, GLAY_ERR_INVALID), "context");
  GLAY_PageInput bad = in;
  bad.size = 1;
  EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "size");
  bad = in;
  bad.width = glay_unit_zero();
  EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "width");
  bad = in;
  bad.height = glay_unit_from_raw(-1, nullptr);
  EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "height");
  for (uint32_t number : {0u, 2u}) {
    bad = in;
    bad.number = number;
    EXPECT_EQ(fails(cx.c, bad, GLAY_ERR_INVALID), "number") << number << " without a token";
  }
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout_page(cx.c, nullptr, &env, &page, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "input");
  EXPECT_EQ(glay_context_layout_page(cx.c, &in, nullptr, &page, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "environment");
  EXPECT_EQ(glay_context_layout_page(cx.c, &in, &env, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "out");
  EXPECT_TRUE(glay_context_pages_settled(cx.c));
  glay_page_release(&page);
  glay_page_release(nullptr);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
