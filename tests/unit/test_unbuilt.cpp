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

// What a later slice builds is known by its name already, and nothing is laid out as something else.

#include "../test_helpers.h"

#include <string>
#include <utility>
#include <vector>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/break_internal.h"
#include "../../src/flow/math_internal.h"
#include "../../src/flow/table_internal.h"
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

TEST(Unbuilt, ABoxThatDoesNotBreakIsNeverResumed) {
  GLAY_Error e{};
  EXPECT_EQ(glay__monolith_resume(nullptr, &e), GLAY_ERR_INTERNAL);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
