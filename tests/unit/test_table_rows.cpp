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

// The rows of tables, laid out: their heights and the table's, where a cell has its content, the cells that are laid out
// twice, and where the parts lie. The arithmetic behind it has its own tests (test_table_height.cpp).

#include "table_pages.h"

#include <ghoti.io/layout/paint.h>

#include <random>

using namespace table_pages;

namespace {

const char * const kSheet =
    "body{margin:0;font:10px/10px Ahem}.t{width:300px;margin:0 0 4px}table{border-spacing:0;box-sizing:content-box}"
    "td{padding:0;vertical-align:top}i{display:block;width:20px;height:20px}b{display:block;width:20px}"
    "s{display:inline-block;width:10px;height:10px;text-decoration:none}";

} // namespace

// One thing at a time: what each height, alignment and percentage does to the cells, the rows, their groups and the table, and
// the browsers' answers, or where they differ the reading that was chosen.
TEST(TableRows, OneThingAtATime) {
  compare_file("tests/data/tables/heights.txt", kSheet, false, 1690);
}

// The captions: the widths they ask of the table and have in it, their margins and heights, the side of the grid they are on in
// every writing mode, their own writing mode, and their offsets.
TEST(TableRows, Captions) {
  compare_file("tests/data/tables/captions.txt", kSheet, false, 860);
}

// Positioned tables, and tables and parts of tables that contain positioned boxes.
TEST(TableRows, Positioned) {
  compare_file("tests/data/tables/positioned.txt", kSheet, false, 830);
}

// Rows and columns that are `visibility: collapse`, what spans them, and what is around the table.
TEST(TableRows, Collapsed) {
  compare_file("tests/data/tables/tracks.txt", kSheet, false, 465);
}

// Nothing is drawn of a cell that begins in a collapsed row or whose columns are all collapsed, whatever its own `visibility`
// is, and it adds nothing to what can be scrolled to; a cell that spans on into other columns, or down, is drawn whole.
TEST(TableRows, ACellInCollapsedTracksIsNotDrawn) {
  const std::string b = "<b style='width:90px;height:90px;background:red'></b>", c = "visibility:collapse", v = "visibility:visible";
  const struct {
    std::string body;
    bool drawn, wide, high; // the cell and what is in it; whether 90px of it can be scrolled to
  } cases[] = {
      {"<tr><td><i></i><tr style='" + c + "'><td id=x style='" + v + ";background:red'>" + b, false, true, false},
      {"<tr><td><i></i><tbody style='" + c + "'><tr><td id=x style='" + v + ";background:red'>" + b, false, true, false},
      {"<tr style='" + c + "'><td id=x rowspan=2 style='" + v + ";background:red'>" + b + "<tr><td><i></i>", false, true, true}, // (the second row's height)
      {"<col><col style='" + c + "'><tr><td><i></i><td id=x style='background:red'>" + b, false, false, true},
      {"<col><col style='" + c + "'><tr><td id=x colspan=2 style='background:red'>" + b, true, true, true},
      {"<tr><td id=x rowspan=2 style='background:red'>" + b + "<tr style='" + c + "'><td>", true, true, true},
      {"<tr><td style='visibility:collapse;background:red' id=x>" + b, true, true, true}, // hidden, but there
  };
  for (const auto & k : cases) {
    Page page("<div id=s style='overflow:hidden;width:30px;height:30px'><table id=t>" + k.body + "</table></div>", kSheet);
    Context context(page, false);
    const GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    GLAY_PaintList * list = nullptr;
    ASSERT_EQ(glay_context_layout(context.c, &env, &res, nullptr), GLAY_OK);
    ASSERT_EQ(glay_context_paint_list(context.c, res, &list, nullptr), GLAY_OK);
    bool drawn = false;
    double wide = 0, high = 0;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      const void * node = it->box ? glay_box_node(it->box) : nullptr;
      drawn = drawn || node == page.el("#x") || node == page.el("b");
    }
    glay_paint_list_destroy(list);
    std::vector<const GLAY_Fragment *> all{glay_layout_result_fragment(res)};
    for (size_t i = 0; i < all.size(); i++) {
      const GLAY_Fragment * f = all[i];
      GLAY_LogicalRect area{};
      if (glay_fragment_box(f) && glay_box_node(glay_fragment_box(f)) == page.el("#s") && glay_fragment_scrolling_area(f, &area)) {
        wide = glay_unit_to_px(area.size.inline_size);
        high = glay_unit_to_px(area.size.block_size);
      }
      for (size_t n = 0; n < glay_fragment_child_count(f); n++) {
        all.push_back(glay_fragment_child(f, n));
      }
    }
    glay_layout_result_unref(res);
    EXPECT_EQ(drawn, k.drawn) << k.body;
    EXPECT_EQ(wide >= 90, k.wide) << k.body << " " << wide;
    EXPECT_EQ(high >= 90, k.high) << k.body << " " << high;
  }
}

// Many things at once (GLAY_ROWS names another file of such tables, and GLAY_ROWS_VERTICAL says they are vertical).
TEST(TableRows, ManyTables) {
  if (const char * other = std::getenv("GLAY_ROWS")) {
    compare_file(other, kSheet, std::getenv("GLAY_ROWS_VERTICAL") != nullptr, 1);
    return;
  }
  compare_file("tests/data/tables/rows.txt", kSheet, false, 230);
  compare_file("tests/data/tables/rows_vertical.txt", kSheet, true, 90);
  compare_file("tests/data/tables/parts.txt", kSheet, false, 170);
}

// What is not built yet is refused by its name, and the rest of the page is laid out.
TEST(TableRows, RefusesWhatIsNotBuilt) {
  for (const auto & [body, want] : std::vector<std::pair<std::string, std::string>>{
           {"<table style='position:relative'><tr><td>x</table>", ""},
           {"<table><tr><td style='position:relative'>x<b style='position:absolute'></b></table>", ""},
           {"<table><tr style='position:sticky;top:0'><td>x</table>", ""},
           {"<table><thead style='position:sticky;top:0'><tr><td>x</table>", ""},
           {"<table style='position:relative'><tr><td>x<b style='position:absolute'></b></table>", ""},
           {"<table><tr style='position:relative'><td>x<b style='position:absolute'></b></table>", ""},
           {"<table><tbody style='transform:scale(2)'><tr><td>x<b style='position:absolute'></b></table>", ""},
           {"<table><col style='visibility:collapse'><tr style='visibility:collapse'><td>x</table>", ""},
           {"<table style='position:absolute'><tr><td>x</table>", ""},
           {"<table><tr><td><b style='float:left'></b></table>", "a float in an intrinsic size (7.F4)"}}) {
    Page page(body + "<p id=after>x</p>", kSheet);
    Laid laid(page);
    EXPECT_EQ(laid.result, GLAY_OK) << body << laid.said;
    EXPECT_EQ(laid.refused.empty(), want.empty()) << body;
    for (const std::string & f : laid.refused) {
      EXPECT_EQ(f, want) << body;
    }
    EXPECT_EQ(laid.rects.count(page.el("#after")), 1u) << body;
  }
}

// A cell across the table has its own inline size along the table's block axis, and percentages of its padding there are of
// the row's width (Chromium's: the table's, which differ only by the spacing).
TEST(TableRows, PercentagePaddingOfACellAcross) {
  EXPECT_EQ(compare({{"<table id=@t style='width:300px'><tr><td id=@a style='writing-mode:vertical-rl;padding:10% 0'><i style='height:30px'></i></table>", "t:0+300,0+90 a:0+300,0+90"},
                        {"<table id=@t style='width:300px;border-spacing:20px'><tr><td id=@a style='writing-mode:vertical-rl;padding:10% 0'><i style='height:30px'></i></table>", "t:0+300,0+122 a:20+260,20+82"},
                        {"<table id=@t style='width:300px'><tr><td id=@a style='writing-mode:vertical-rl;padding:10% 0;height:50px'></table>", "t:0+300,0+110 a:0+300,0+110"},
                        {"<table id=@t style='width:300px'><tr><td id=@a style='writing-mode:vertical-rl;padding:10% 0;box-sizing:border-box;height:50px'></table>", "t:0+300,0+60 a:0+300,0+60"},
                        {"<table id=@t style='width:300px'><tr><td id=@a style='writing-mode:vertical-rl;padding:10% 0;box-sizing:border-box;height:80px'></table>", "t:0+300,0+80 a:0+300,0+80"}},
                kSheet, false),
      0u);
}

// A cell is laid out up to three times. In a table in a table in a table that is no power of three: the answers a box keeps
// are asked for again.
TEST(TableRows, TheWorkGrowsWithTheTable) {
  auto rows = [](int n) {
    std::string s = "<table style='height:5000px'>";
    for (int i = 0; i < n; i++) {
      s += "<tr><td rowspan=3 style='height:20%'><i style='height:50%'></i><td style='vertical-align:baseline'>x<td style='vertical-align:middle'>x";
    }
    return s + "</table>";
  };
  EXPECT_LT(work(rows(200), kSheet), 4.4 * work(rows(50), kSheet));
  for (const char * table : {"", "height:100%", "height:50px"}) {
    for (const char * cell : {"", "height:100%", "height:10%;vertical-align:baseline", "height:30px;vertical-align:baseline",
             "vertical-align:baseline;overflow:auto", "vertical-align:middle"}) {
      for (const char * beside : {"", "<td style='height:90px'>", "<td style='padding-top:50px;vertical-align:baseline'>x"}) {
        for (const char * around : {"", "<div style='height:100%'>", "<div style='height:70%;overflow:auto'>"}) {
          auto nested = [&](int n) {
            std::string s, e;
            for (int i = 0; i < n; i++) {
              s += std::string("<table style='") + table + "'><tr><td style='" + cell + "'>" + around;
              e = std::string(*around ? "</div>" : "") + beside + "</table>" + e;
            }
            return s + "x" + e;
          };
          EXPECT_LT(work(nested(14), kSheet), 2.8 * work(nested(7), kSheet)) << table << "; " << cell << "; " << beside << around;
        }
      }
    }
  }
}

// Cells that each span another range of many rows: the steps are counted, and past the limit it fails by name.
TEST(TableRows, HostileSpansAreBounded) {
  std::string body = "<table>";
  for (int i = 0; i < 40; i++) {
    body += "<tr>";
    for (int k = 0; k < 8; k++) {
      body += "<td rowspan=" + std::to_string(2 + (i * 7 + k * 13) % 50) + ">";
    }
  }
  Page page(body + "</table>", kSheet);
  for (const uint64_t steps : {uint64_t{1000}, uint64_t{10000000}}) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    GLAY_Limits limits = {};
    limits.max_table_steps = steps;
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const GLAY_Environment env = viewport();
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e), steps == 1000 ? GLAY_ERR_LIMIT : GLAY_OK) << (e.message ? e.message : "");
    if (steps == 1000) {
      EXPECT_STREQ(e.field, "max_table_steps");
    }
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// Heights as large as the unit has them are clamped and overflow nothing.
TEST(TableRows, HugeHeightsClamp) {
  for (const char * style : {"height:9e30px", "min-height:9e30px", "padding:9e30px 0", "height:9e30%", "border-spacing:9e30px",
           "height:9e30px;vertical-align:baseline", "height:9e30px;vertical-align:bottom", "margin:9e30px 0", "border:9e30px solid"}) {
    for (const char * table : {"", "height:300px", "height:9e30px"}) {
      const std::string s = style;
      Page page("<table style='" + s + ";" + table + "'><tbody style='" + s + "'><tr style='" + s + "'><td style='" + s +
              "'>x<td rowspan=3 style='" + s + "'>x<tr><td style='" + s + "'><i style='" + s + "'></i><tr><td></table>", kSheet);
      Laid laid(page);
      EXPECT_EQ(laid.result, GLAY_OK) << s << table << laid.said;
    }
  }
}

// Every allocation of the layout of rows, failed in its turn: the failure is said and nothing leaks.
TEST(TableRows, EveryAllocationMayFail) {
  Page page("<table style='height:200px;border-spacing:3px'><colgroup><col><tbody style='height:50%'><tr style='height:20%'><td rowspan=2 "
            "style='vertical-align:middle'><i style='height:50%'></i><td style='vertical-align:baseline'>x<tr><td style='vertical-align:"
            "baseline;height:20%'><table style='height:100%'><tr><td style='vertical-align:bottom'>x</table><tfoot><tr style='transform:"
            "scale(2)'><td style='position:relative;overflow:hidden'><b style='position:absolute'></b></table><table style='height:stretch;"
            "position:relative'><col><col style='visibility:collapse'><caption style='position:relative'><b style='position:absolute'></b>x<caption style='caption-side:bottom'>"
            "x<tr style='position:relative'><td>x<b style='position:absolute'></b><td>x<tr style='visibility:collapse'><td>x</table>"
            "<table style='position:absolute;inset:4px'><tbody style='position:sticky;top:0'><tr><td>x</table>", kSheet);
  long made = 0, kept = 0;
  for (long at = 0;; at++) {
    Budget b;
    b.fail_at = at;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    o.allocator = &b.a;
    Refused ignored;
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &ignored;
    GLAY_Context * c = nullptr;
    GLAY_Result r = glay_context_create(&o, &c, nullptr);
    if (r == GLAY_OK) {
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Environment env = viewport();
      r = glay_context_layout(c, &env, &res, nullptr);
      glay_layout_result_unref(res);
    }
    glay_context_destroy(c);
    ASSERT_EQ(b.live, 0) << "allocation " << at;
    if (b.count <= at) {
      ASSERT_EQ(r, GLAY_OK);
      made = at;
      break;
    }
    // (a second answer that a box could keep is not kept, which is no failure)
    kept += r == GLAY_OK;
    ASSERT_TRUE(r == GLAY_ERR_OOM || r == GLAY_OK) << "allocation " << at;
  }
  EXPECT_GT(made, 100);
  EXPECT_LT(kept, made / 10);
}

// Styles of a table, its parts, what is in its cells and what is around it change: what is laid out after each edit is what a
// context that never saw the page before lays out.
TEST(TableRows, EditsEqualScratch) {
  std::mt19937 rnd(7);
  const char * styles[] = {"", "height:50%", "height:120px", "min-height:90px", "max-height:30px", "padding:10% 0", "height:30px",
      "vertical-align:baseline", "vertical-align:middle", "vertical-align:bottom;height:20%", "border-spacing:7px 3px", "border:4px solid",
      "box-sizing:border-box;height:100px;padding:8px 0", "height:calc(10% + 20px)", "display:none", "overflow:auto;height:50%",
      "writing-mode:vertical-rl", "height:100%", "vertical-align:baseline;padding-top:20px", "position:relative;top:5px",
      "visibility:hidden", "visibility:collapse", "visibility:collapse", "visibility:visible", "position:sticky;top:3px",
      "position:absolute", "position:absolute;inset:3px", "transform:scale(2)", "font-size:30px;line-height:40px", "caption-side:bottom", "caption-side:top;margin:5px auto;width:50px",
      "height:stretch", "min-height:stretch;margin:4px"};
  Page live("<div id=o style='height:400px'><div id=w><table id=t><caption id=u>x<caption id=v>xx x</caption><colgroup id=g><col id=c><col></colgroup><thead id=y><tr id=r><td id=a>"
            "<i id=i style='height:40px'></i><td id=b rowspan=2><b id=j></b>x<u id=x style='position:absolute;inset:1px'></u></thead><tbody id=z><tr id=q><td id=k>x<td><tr><td id=d colspan=2>"
            "<table id=n><tr id=m><td id=e><i style='height:50%'></i><td id=f>x</table><td id=h rowspan=0>x</table></div></div>", kSheet);
  const char * ids[] = {"#o", "#w", "#t", "#u", "#v", "#g", "#c", "#y", "#r", "#a", "#i", "#b", "#j", "#x", "#z", "#q", "#k", "#d", "#n", "#m", "#e", "#f", "#h"};
  Laid inc(live);
  size_t moved = 0;
  std::string was = placed(live, inc);
  for (int step = 0; step < 400; step++) {
    GMARK_Tree_Node * e = live.el(ids[rnd() % (sizeof ids / sizeof *ids)]);
    const std::string style = styles[rnd() % (sizeof styles / sizeof *styles)];
    ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
    live.sync();
    const GLAY_Change ch{e, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.context.c, &ch, 1, nullptr), GLAY_OK);
    inc.again();
    Laid scratch(live);
    const std::string got = placed(live, inc);
    ASSERT_EQ(inc.result, scratch.result) << inc.said << scratch.said;
    ASSERT_EQ(inc.refused, scratch.refused) << "step " << step << " " << style;
    ASSERT_EQ(got, placed(live, scratch)) << "step " << step << " " << style;
    moved += got != was;
    was = got;
  }
  EXPECT_GT(moved, 120u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
