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

// `text-align` by a string in a table's columns (CSS Text 4, "Character-based Alignment in a Table Column"). No browser has it, so the
// values are worked by hand: Ahem at 10px, where every character is 10px wide, and `X` the character to align by.

#include "table_pages.h"

#include <random>

using namespace table_pages;

namespace {

const char * const kSheet =
    "body{margin:0;font:10px/10px Ahem}table{border-spacing:0;text-align:'X'}td,th{padding:0}b,i{font:inherit}.w{width:100px}.f{table-layout:fixed}";

struct Want {
  const char * id;
  double x; // or y in a vertical page
};

void check(const std::string & body, const std::vector<Want> & want, const std::string & sheet = "", bool vertical = false) {
  Page page(body, kSheet + sheet);
  Laid laid(page);
  ASSERT_EQ(laid.result, GLAY_OK) << body << laid.said;
  EXPECT_TRUE(laid.refused.empty()) << body << (laid.refused.empty() ? "" : laid.refused[0]);
  for (const Want & w : want) {
    const auto at = laid.rects.find(page.el((std::string("#") + w.id).c_str()));
    ASSERT_NE(at, laid.rects.end()) << body << w.id;
    if (std::string(w.id) == "t") {
      EXPECT_EQ((vertical ? at->second.h : at->second.w) / 64.0, w.x) << body << " the table's size";
    }
    else {
      EXPECT_EQ((vertical ? at->second.y : at->second.x) / 64.0, w.x) << body << " " << w.id;
    }
  }
}

} // namespace

// "the alignment character of each such cell in the column is centered along a single column-parallel axis", and the column has room for
// the most on each side of it.
TEST(TableCharacter, TheCharactersOfAColumnAreOnOneAxis) {
  check("<table id=t><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>", {{"t", 60}, {"a", 30}, {"c", 30}});
  // Each column has its own.
  check("<table id=t><tr><td>1<b id=a>X</b>22<td><b id=d>X</b>1<tr><td>333<b id=c>X</b>4<td>1<b id=e>X</b></table>",
      {{"t", 90}, {"a", 30}, {"c", 30}, {"d", 70}, {"e", 70}});
  // A header by a keyword is no part of it.
  check("<table id=t><tr><th style='text-align:left'><i id=h>7777777</i><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>",
      {{"t", 70}, {"h", 0}, {"a", 40}, {"c", 40}});
  // The strings need not be the same.
  check("<table id=t><tr><td>1<b id=a>X</b>22<tr><td style='text-align:\"Y\"'>3X3<b id=c>Y</b>4</table>", {{"t", 60}, {"a", 30}, {"c", 30}});
}

// The centers, where the characters are of two sizes: 5px and 10px of it to each side.
TEST(TableCharacter, TheirCentersAre) {
  check("<table id=t><tr><td>1<b id=a>X</b>2<tr><td>3<b id=c style='font-size:20px;line-height:10px'>X</b>4</table>",
      {{"t", 40}, {"a", 15}, {"c", 10}});
}

TEST(TableCharacter, TheFirstInstanceCounts) {
  check("<table id=t><tr><td>1<b id=a>X</b>2X3<tr><td>333<b id=c>X</b></table>", {{"t", 70}, {"a", 30}, {"c", 30}});
}

// "the string is aligned as if the alignment character had been inserted at the end of its contents".
TEST(TableCharacter, ACellWithoutItIsAlignedByItsEnd) {
  check("<table id=t><tr><td>1<b id=a>X</b>22<tr><td><i id=n>55</i></table>", {{"t", 50}, {"a", 20}, {"n", 0}});
  // The room of the character stays empty, in a column that has none too.
  check("<table id=t><tr><td><i id=m>1</i><tr><td><i id=n>55</i></table>", {{"t", 30}, {"m", 10}, {"n", 0}});
  // An empty string takes none.
  check("<table id=t style='text-align:\"\"'><tr><td><i id=m>1</i><tr><td><i id=n>55</i></table>", {{"t", 20}, {"m", 10}, {"n", 0}});
}

// "slide the position of the character-aligned contents to match the keyword alignment", which is `right`.
TEST(TableCharacter, AWideColumnSlidesThemToTheRight) {
  for (const char * dir : {"ltr", "rtl"}) {
    const std::string d = std::string("dir=") + dir;
    check("<table id=t class=w " + d + "><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>", {{"t", 100}, {"a", 70}, {"c", 70}},
        "table{direction:inherit}[dir=rtl]{direction:rtl;margin-left:0;margin-right:700px}");
  }
  check("<table id=t class='w f'><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>", {{"t", 100}, {"a", 70}, {"c", 70}});
}

// Its padding and borders are between a cell's text and the column's edge.
TEST(TableCharacter, PaddingCounts) {
  check("<table id=t><tr><td style='padding-right:7px'>1<b id=a>X</b>2<tr><td style='padding-left:3px'>1<b id=c>X</b>22</table>",
      {{"t", 43}, {"a", 13}, {"c", 13}});
  check("<table id=t><tr><td style='padding-right:27px'>1<b id=a>X</b>2<tr><td style='border-left:3px solid'>1<b id=c>X</b>22</table>",
      {{"t", 60}, {"a", 13}, {"c", 13}});
}

// "This operates based on all segments of text between forced breaks", and "when the text wraps" the keyword is used.
TEST(TableCharacter, EachLineBetweenForcedBreaks) {
  check("<table id=t><tr><td>1<b id=a>X</b>22<br>333<b id=c>X</b>4<br><i id=n>5</i></table>", {{"t", 60}, {"a", 30}, {"c", 30}, {"n", 20}});
  check("<table id=t class='w f'><tr><td>1<b id=a>X</b>22<br><i id=m>7777777</i> <i id=n>3X</i>4</table>",
      {{"a", 70}, {"m", 30}, {"n", 70}});
}

// A narrower column than they need has them as far on the axis as they stay in their cells.
TEST(TableCharacter, ANarrowColumnKeepsThemInTheirCells) {
  check("<table id=t class=f style='width:50px'><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>", {{"t", 50}, {"a", 20}, {"c", 30}});
  // And no further, for a line that fits its cell is not broken to reach the axis.
  check("<table id=t class=f style='width:50px'><tr><td><b id=a>X</b>222<tr><td><i id=n>33</i> <b id=c>X</b></table>",
      {{"t", 50}, {"a", 10}, {"n", 0}, {"c", 30}});
}

// "the rightmost column for `right`".
TEST(TableCharacter, ASpanningCellAlignsInItsRightmostColumn) {
  check("<table id=t><tr><td style='width:40px'>0<td>1<b id=a>X</b>22<tr><td colspan=2>333<b id=c>X</b>4</table>", {{"t", 80}, {"a", 50}, {"c", 50}});
  check("<div style='width:80px'><table id=t style='direction:rtl'><tr><td>1<b id=a>X</b>22<td style='width:40px'>0<tr><td colspan=2>333<b id=c>X</b>4</table></div>",
      {{"t", 80}, {"a", 50}, {"c", 50}});
}

// In boxes that are not cells, in blocks inside a cell among them, the keyword counts.
TEST(TableCharacter, ElsewhereItIsRight) {
  check("<div class=w style='text-align:\"X\"'>1<b id=a>X</b>22</div>", {{"a", 70}});
  check("<table id=t class=w><tr><td>1<b id=a>X</b>22<tr><td><p style='margin:0'>333<b id=c>X</b>4</p></table>", {{"a", 70}, {"c", 80}});
}

// Along columns: down, and up in `sideways-lr`, whose right is at the top.
TEST(TableCharacter, InVerticalTables) {
  check("<table id=t><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>", {{"t", 60}, {"a", 30}, {"c", 30}}, "html{writing-mode:vertical-rl}", true);
  check("<table id=t><tr><td>1<b id=a>X</b>22<tr><td>333<b id=c>X</b>4</table>", {{"t", 60}, {"a", 20}, {"c", 20}},
      "table{writing-mode:sideways-lr}", true);
}

// A cell whose lines cross the table's is not on the axis of its column.
TEST(TableCharacter, ACellAcrossTheTableIsNotInIt) {
  check("<table id=t><tr><td>1<b id=a>X</b>22<tr><td style='writing-mode:vertical-rl'>33333X444<tr><td>333<b id=c>X</b>4</table>",
      {{"t", 60}, {"a", 30}, {"c", 30}});
}

// A cell whose own boxes did not change is laid out again when its column's axis has moved. (An edit of text, or of a style of the
// table's parts, makes all boxes anew, with nothing kept; the style of a block in an inline-block does not.)
TEST(TableCharacter, AnotherCellMovesTheAxis) {
  Page live("<table class='w f'><tr><td>1<b id=a>X</b>22<tr><td>3X<span style='display:inline-block'><div id=c style='width:20px;height:5px'></div></span></table>",
      kSheet);
  Laid inc(live);
  ASSERT_EQ(inc.result, GLAY_OK) << inc.said;
  EXPECT_EQ(inc.rects.at(live.el("#a")).x / 64.0, 70);
  for (const auto & [style, x] : {std::pair<std::string, double>{"width:40px;height:5px", 50}, {"width:40px;height:6px", 50}, {"width:10px;height:5px", 70}}) {
    ASSERT_EQ(gmark_tree_element_set_attribute(live.el("#c"), nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
    const GLAY_Change ch = {live.el("#c"), GLAY_CHANGE_STYLE};
    live.sync();
    ASSERT_EQ(glay_context_changed(inc.context.c, &ch, 1, nullptr), GLAY_OK);
    inc.again();
    ASSERT_EQ(inc.result, GLAY_OK) << inc.said;
    EXPECT_EQ(inc.rects.at(live.el("#a")).x / 64.0, x) << style;
  }
}

// Styles, texts and the string change: what is laid out after each edit is what a new context lays out.
TEST(TableCharacter, EditsEqualScratch) {
  std::mt19937 rnd(11);
  const char * styles[] = {"", "text-align:'X'", "text-align:'Y'", "text-align:left", "padding-right:9px", "padding:0 10%", "font-size:20px",
      "width:30px", "width:90px", "direction:rtl", "table-layout:fixed;width:120px", "writing-mode:vertical-rl", "display:none",
      "border:3px solid", "border-collapse:collapse;border:4px solid", "visibility:collapse"};
  const char * texts[] = {"1X22", "333", "4Y5X6", "77 7X7", "X", "88888888X"};
  Page live("<table id=t><tr id=r><td id=a>1X2<td id=b>33X<tr id=q><td id=c>4X5<td id=d>6<br><b id=e>7X7</b><tr><td id=f colspan=2>888X8</table>", kSheet);
  const char * ids[] = {"#t", "#r", "#q", "#a", "#b", "#c", "#d", "#e", "#f"};
  Laid inc(live);
  size_t moved = 0;
  std::string was = placed(live, inc);
  for (int step = 0; step < 300; step++) {
    GLAY_Change ch{};
    if (rnd() % 3 == 0) {
      GMARK_Tree_Node * t = gmark_tree_node_first_child(live.el(ids[3 + rnd() % 6]));
      const std::string text = texts[rnd() % (sizeof texts / sizeof *texts)];
      ASSERT_EQ(gmark_tree_node_set_data(t, text.data(), text.size()), GMARK_TREE_OK);
      ch = {t, GLAY_CHANGE_TEXT};
    }
    else {
      GMARK_Tree_Node * e = live.el(ids[rnd() % (sizeof ids / sizeof *ids)]);
      const std::string style = styles[rnd() % (sizeof styles / sizeof *styles)];
      ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
      ch = {e, GLAY_CHANGE_STYLE};
    }
    live.sync();
    ASSERT_EQ(glay_context_changed(inc.context.c, &ch, 1, nullptr), GLAY_OK);
    inc.again();
    Laid scratch(live);
    const std::string got = placed(live, inc);
    ASSERT_EQ(inc.result, GLAY_OK) << inc.said;
    ASSERT_EQ(got, placed(live, scratch)) << "step " << step;
    moved += got != was;
    was = got;
  }
  EXPECT_GT(moved, 100u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
