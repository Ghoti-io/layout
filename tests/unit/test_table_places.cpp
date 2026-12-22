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

// Tables where they are not blocks in flow: as floats, beside floats, in lines, and as the items of flex and grid containers.

#include "table_pages.h"

#include <sstream>

using namespace table_pages;

namespace {

const char * const kSheet =
    "body{margin:0;font:10px/10px Ahem}.t{width:300px;margin:0 0 4px}table{border-spacing:0;box-sizing:content-box}"
    "td{padding:0;vertical-align:top}i{display:block;width:20px;height:20px}b{display:block;width:20px}"
    "s{display:inline-block;width:10px;height:10px;text-decoration:none}";

} // namespace

// Tables that float and tables in lines, one property at a time and then together.
// (GLAY_PLACES: other files to compare with, separated by spaces.)
TEST(TablePlaces, FloatsAndLines) {
  if (const char * others = std::getenv("GLAY_PLACES")) {
    std::istringstream names(others);
    for (std::string name; names >> name;) {
      compare_file(name, kSheet, false, 1);
    }
    return;
  }
  compare_file("tests/data/tables/places.txt", kSheet, false, 361);
}

// Tables beside floats go below those they do not fit beside, and are as wide as what is left beside those they do.
TEST(TablePlaces, BesideFloats) { compare_file("tests/data/tables/beside.txt", kSheet, false, 410); }

// Tables as flex items, in rows and columns, with captions, collapsed tracks and across their container's writing mode.
TEST(TablePlaces, FlexItems) { compare_file("tests/data/tables/flex.txt", kSheet, false, 471); }

// Tables as grid items, in fixed and automatic tracks, aligned, collapsed and across the grid's writing mode.
TEST(TablePlaces, GridItems) { compare_file("tests/data/tables/grid.txt", kSheet, false, 590); }

// The baseline synthesized for a table that has none.
TEST(TablePlaces, Baselines) { compare_file("tests/data/tables/baselines.txt", kSheet, false, 138); }

// Content that does not fit its cell, whose rows are collapsed.
TEST(TablePlaces, ContentThatDoesNotFit) { compare_file("tests/data/tables/unfit.txt", kSheet, false, 32); }

// Tables in documents in quirks mode (the sheets begin with `/*quirks*/`).
TEST(TablePlaces, Quirks) { compare_file("tests/data/tables/quirks.txt", kSheet, false, 345); }

// The same `nowrap` cell is as wide as its content in any other document, and takes its width when it gets the attribute.
TEST(TablePlaces, NowrapComesAndGoes) {
  for (bool quirks : {true, false}) {
    Page page("<div style='width:10px'><table><tr><td id=a style='width:50px'>XX XXX</table></div>",
        "body{font:10px/10px Ahem}table{border-spacing:0;font:inherit}td{padding:0;white-space:normal!important}", quirks);
    Laid laid(page, quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS);
    GMARK_Tree_Node * a = page.el("#a");
    EXPECT_EQ(laid.rects[a].w, 30 * 64);
    ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "nowrap", "", 0), GMARK_TREE_OK);
    page.sync();
    GLAY_Change change{a, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(laid.context.c, &change, 1, nullptr), GLAY_OK);
    laid.again();
    EXPECT_EQ(laid.rects[a].w, (quirks ? 50 : 30) * 64);
  }
}

// A root element that is a table is as wide as its content and is placed in the viewport as a block is: how far `o`, at the start of the
// initial containing block, lies from the content is what the browsers answer (Chromium alone, where a root is aligned or floats).
TEST(TablePlaces, Root) {
  const struct {
    const char * sheet;
    bool cell; // the body element is a cell of it, and else a block in one
    const char * at;
  } pages[] = {
      {"html{display:table;}", true, "0+1,0+1"},
      {"html{display:table;width:100%;height:100%}", true, "0+1,0+1"},
      {"html{display:table;margin:0 auto}", true, "-565+1,0+1"},
      {"html{display:table;width:300px;margin:10px auto 0 auto}", true, "-490+1,-10+1"},
      {"html{display:table;justify-self:center}", true, "-565+1,0+1"},
      {"html{display:table;justify-self:stretch}", true, "0+1,0+1"},
      {"html{display:table;border:5px solid;border-spacing:3px;padding:2px}", true, "-10+1,-10+1"},
      {"html{display:table;min-width:500px}", true, "0+1,0+1"},
      {"html{display:table;float:right}", true, "-1130+1,0+1"},
      {"html{display:table;position:absolute;right:10px;top:5px}", true, "0+1,0+1"},
      {"html{display:table;position:relative;left:7px}", true, "0+1,0+1"},
      {"html{display:table;margin:0 auto;border-collapse:collapse;border:4px solid}", true, "-565+1,-4+1"},
      {"html{display:table;writing-mode:vertical-rl}", true, "-1130+1,0+1"},
      {"html{display:table;direction:rtl}", true, "-1130+1,0+1"},
      {"html{display:table;width:min-content}", true, "0+1,0+1"},
      {"html{display:table;max-width:50px}", true, "0+1,0+1"},
      {"html{display:table;height:50%;width:50%}", true, "0+1,0+1"},
      {"html{display:table;width:stretch}", true, "0+1,0+1"},
      {"html{display:table;margin:0 auto}", false, "-565+1,0+1"},
      {"html{display:inline-table;margin:0 auto}", false, "-565+1,0+1"},
      {"html{display:table;margin:0 auto}head{display:table-caption;height:9px;width:200px}", false, "-540+1,-9+1"},
      {"html{display:table;margin:0 auto}head{display:table-column;visibility:collapse}html::before{content:'';display:table-cell;width:40px}", true, "-640+1,0+1"},
      {"html{display:table;float:right}head{display:table-column;visibility:collapse}html::before{content:'';display:table-cell;width:40px}", true, "-1280+1,0+1"},
  };
  for (const auto & p : pages) {
    const std::string sheet = std::string(p.cell ? "body{display:table-cell;" : "body{") + "margin:0;font:10px/10px Ahem}.t{margin:0 0 4px}" + p.sheet;
    const std::vector<Table> one = {{"<div id=@w style='width:150px;height:20px'>XX XX XX XX</div><b id=@o style='position:absolute;left:0;top:0;width:1px;height:1px'></b>",
        std::string("w:0+150,0+20 o:") + p.at}};
    EXPECT_EQ(compare(one, sheet, false, 12), 0u) << p.sheet;
  }
  // Its body's writing mode is the principal one, so the root's: of all of the table, and of the anonymous cell round a block body.
  for (const char * display : {"block", "table-cell"}) {
    for (bool rl : {true, false}) {
      const std::string sheet = std::string("html{display:table}body{margin:0;font:10px/10px Ahem;display:") + display +
                                ";writing-mode:" + (rl ? "vertical-rl" : "vertical-lr") + "}";
      const std::vector<Table> one = {{"<div id=@w style='width:150px;height:20px'>XX XX XX XX</div>XX XX", rl ? "w:10+150,0+20" : "w:0+150,0+20"}};
      EXPECT_EQ(compare(one, sheet, false, 12), 0u) << sheet;
    }
  }
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
