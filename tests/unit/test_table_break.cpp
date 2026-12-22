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

// Tables broken across fragmentainers (CSS Tables 3, "Fragmentation"; design.md section 16).

#include "fragments.h"

#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace fragments;

namespace {

const char * const kTables = "body{font:10px/10px Ahem} table{border-spacing:0;font:inherit} td,th{padding:0;vertical-align:top;text-align:left}";
const std::string kSized = "contain:size;width:20px;";

std::string mono(int high, const std::string & id = "", const std::string & style = "") {
  return "<div" + (id.empty() ? "" : " id=" + id) + " style='height:" + std::to_string(high) + "px;" + style + "'></div>";
}

const std::string kEnd = mono(10, "e");

// Row `n`, `rN`, of one cell, `cN`, that holds a monolith, `mN`.
std::string row(int n, int high, const std::string & style = "", const std::string & cell = "") {
  const std::string i = std::to_string(n);
  return "<tr id=r" + i + " style='" + style + "'><td id=c" + i + " style='" + cell + "'>" + mono(high, "m" + i, kSized) + "</td></tr>";
}

std::string three(int high) {
  return row(1, high) + row(2, high) + row(3, high);
}

std::string lines(int n) {
  return "X" + times("<br>X", n - 1);
}

std::string line_row(int n, int count, const std::string & style = "") {
  const std::string i = std::to_string(n);
  return "<tr id=r" + i + " style='" + style + "'><td id=c" + i + ">" + lines(count) + "</td></tr>";
}

std::string group(int n, const std::string & rows, const std::string & style = "", const std::string & tag = "tbody") {
  return "<" + tag + " id=g" + std::to_string(n) + " style='" + style + "'>" + rows + "</" + tag + ">";
}

std::string table(const std::string & rows, const std::string & style = "") {
  return "<table id=tab style='" + style + "'>" + rows + "</table>";
}

// Where each box that `like` names is, as `fragmentainer:start+height`. A table's is its wrapper box's.
std::string places(const Flow & f, const Broken & b, const std::string & like) {
  std::map<const void *, std::string> ids;
  std::map<std::string, std::string> at;
  std::vector<std::string> names;
  std::istringstream in(like);
  for (std::string word; in >> word;) {
    if (names.empty() || names.back().empty()) {
      if (names.empty()) {
        names.emplace_back();
      }
      names.back() = word;
      ids[f.p.el(("#" + word).c_str())] = word;
    }
    else if (word == "|") {
      names.emplace_back();
    }
  }
  for (size_t i = 0; i < b.pieces.size(); i++) {
    struct At { const GLAY_Fragment * f; int32_t y; const void * parent; };
    std::vector<At> todo{{glay_layout_result_fragment(b.pieces[i]), 0, nullptr}};
    while (!todo.empty()) {
      const At g = todo.back();
      todo.pop_back();
      const void * node = glay_fragment_box(g.f) ? glay_box_node(glay_fragment_box(g.f)) : nullptr;
      auto it = node && node != g.parent ? ids.find(node) : ids.end();
      if (it != ids.end()) {
        std::string & s = at[it->second];
        const GMARK_CSS_Flow * flow = glay_fragment_flow(g.f);
        const GLAY_LogicalSize size = glay_fragment_size(g.f);
        s += (s.empty() ? "" : " ") + std::to_string(i) + ":" + px(g.y) + "+" +
            px(glay_unit_to_raw(flow->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB ? size.block_size : size.inline_size));
      }
      for (size_t k = 0; k < glay_fragment_child_count(g.f); k++) {
        todo.push_back({glay_fragment_child(g.f, k), g.y + glay_unit_to_raw(glay_fragment_child_offset(g.f, k).block_offset), node});
      }
    }
  }
  std::string out;
  for (const std::string & n : names) {
    out += (out.empty() ? "" : " | ") + n + " " + at[n];
  }
  return out;
}

struct Case {
  const char * name;
  std::string body;
  const char * want;
};

void compare(const Case & k) {
  Flow f(k.body, kTables);
  ASSERT_NE(f.root, nullptr) << k.name;
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
  EXPECT_EQ(places(f, b, k.want), k.want) << k.name;
  EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
}

// As Chromium lays them out in columns 100px wide and high. (Firefox moves a table whole there.)
TEST(TableBreak, BetweenRowsAndInThem) {
  const Case rows[] = {
      {"three of 30 after 50", mono(50) + table(three(30)) + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+30 | c1 0:50+30 | m1 0:50+30 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:60+10"},
      {"three of 30 after 80 (none fits)", mono(80) + table(three(30)) + kEnd,
          "tab 1:0+90 | r1 1:0+30 | c1 1:0+30 | m1 1:0+30 | r2 1:30+30 | c2 1:30+30 | m2 1:30+30 | r3 1:60+30 | c3 1:60+30 | m3 1:60+30 | e 1:90+10"},
      {"three of 40 from the top", table(three(40)) + kEnd,
          "tab 0:0+100 1:0+40 | r1 0:0+40 | c1 0:0+40 | m1 0:0+40 | r2 0:40+40 | c2 0:40+40 | m2 0:40+40 | r3 1:0+40 | c3 1:0+40 | m3 1:0+40 | e 1:40+10"},
      {"spacing 10 after 50", mono(50) + table(three(30), "border-spacing:10px") + kEnd,
          "tab 0:50+50 1:0+80 | r1 0:60+30 | c1 0:60+30 | m1 0:60+30 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:40+30 | c3 1:40+30 | m3 1:40+30 | e 1:80+10"},
      {"spacing 10, second ends 5 short", mono(35) + table(three(20), "border-spacing:10px") + kEnd,
          "tab 0:35+65 1:0+30 | r1 0:45+20 | c1 0:45+20 | m1 0:45+20 | r2 0:75+20 | c2 0:75+20 | m2 0:75+20 | r3 1:0+20 | c3 1:0+20 | m3 1:0+20 | e 1:30+10"},
      {"spacing 10, exact end", mono(30) + table(three(20), "border-spacing:10px") + kEnd,
          "tab 0:30+70 1:0+30 | r1 0:40+20 | c1 0:40+20 | m1 0:40+20 | r2 0:70+20 | c2 0:70+20 | m2 0:70+20 | r3 1:0+20 | c3 1:0+20 | m3 1:0+20 | e 1:30+10"},
      {"table border 10 after 50", mono(50) + table(three(30), "border:10px solid") + kEnd,
          "tab 0:50+50 1:0+70 | r1 0:60+30 | c1 0:60+30 | m1 0:60+30 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:70+10"},
      {"table border and padding, end has no room", table(three(30), "border:10px solid;padding:5px") + kEnd,
          "tab 0:0+100 1:0+45 | r1 0:15+30 | c1 0:15+30 | m1 0:15+30 | r2 0:45+30 | c2 0:45+30 | m2 0:45+30 | r3 1:0+30 | c3 1:0+30 | m3 1:0+30 | e 1:45+10"},
      {"row of a monolith of 150", mono(50) + table(row(1, 150) + row(2, 20)) + kEnd,
          "tab 1:0+150 2:0+20 | r1 1:0+150 | c1 1:0+150 | m1 1:0+150 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"row of 12 lines", mono(50) + table(line_row(1, 12) + line_row(2, 2)) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | r2 1:70+20 | c2 1:70+20 | e 1:90+10"},
      {"4 lines, 30 left", mono(70) + table(line_row(1, 4) + line_row(2, 2)) + kEnd,
          "tab 0:70+30 1:0+40 | r1 0:70+30 1:0+20 | c1 0:70+30 1:0+20 | r2 1:20+20 | c2 1:20+20 | e 1:40+10"},
      {"row 1 fits, row 2 of 4 lines, 30 left", mono(50) + table(line_row(1, 2) + line_row(2, 4) + line_row(3, 2)) + kEnd,
          "tab 0:50+50 1:0+40 | r1 0:50+20 | c1 0:50+20 | r2 0:70+30 1:0+20 | c2 0:70+30 1:0+20 | r3 1:20+20 | c3 1:20+20 | e 1:40+10"},
      {"row 1 fits, row 2 of 6 lines, 30 left", mono(50) + table(line_row(1, 2) + line_row(2, 6) + line_row(3, 2)) + kEnd,
          "tab 0:50+50 1:0+50 | r1 0:50+20 | c1 0:50+20 | r2 0:70+30 1:0+30 | c2 0:70+30 1:0+30 | r3 1:30+20 | c3 1:30+20 | e 1:50+10"},
      {"row 1 fits, row 2 of 12 lines, 30 left", mono(50) + table(line_row(1, 2) + line_row(2, 12) + line_row(3, 2)) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+20 | c1 0:50+20 | r2 0:70+30 1:0+90 | c2 0:70+30 1:0+90 | r3 2:0+20 | c3 2:0+20 | e 2:20+10"},
      {"row height 150, no content", mono(50) + table(std::string("<tr id=r1 style='height:150px'><td id=c1></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"cell height 150, one line", mono(50) + table(std::string("<tr id=r1><td id=c1 style='height:150px'>X</td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"second row height 60, no content, 30 left", mono(50) + table(row(1, 20) + "<tr id=r2 style='height:60px'><td id=c2></td></tr>" + row(3, 20)) + kEnd,
          "tab 0:50+50 1:0+50 | r1 0:50+20 | c1 0:50+20 | m1 0:50+20 | r2 0:70+30 1:0+30 | c2 0:70+30 1:0+30 | r3 1:30+20 | c3 1:30+20 | m3 1:30+20 | e 1:50+10"},
      {"table height 250", mono(50) + table(row(1, 20) + row(2, 20), "height:250px") + kEnd,
          "tab 0:50+50 1:0+100 2:0+100 | r1 0:50+50 1:0+75 | c1 0:50+50 1:0+75 | m1 0:50+20 | r2 1:75+25 2:0+100 | c2 1:75+25 2:0+100 | m2 1:75+20 | e 3:0+10"},
      {"table height 60, content 90", mono(50) + table(three(30), "height:60px") + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+30 | c1 0:50+30 | m1 0:50+30 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:60+10"},
      {"margin 20 after the break", mono(90) + table(three(20), "margin:20px 0") + kEnd,
          "tab 1:0+60 | r1 1:0+20 | c1 1:0+20 | m1 1:0+20 | r2 1:20+20 | c2 1:20+20 | m2 1:20+20 | r3 1:40+20 | c3 1:40+20 | m3 1:40+20 | e 1:80+10"},
      {"two cells, 4 lines and a monolith of 60, 30 left", mono(70) + table(std::string("<tr id=r1><td id=c1>X<br>X<br>X<br>X</td><td id=c2>" + mono(60, "m", kSized) + "</td></tr>" + row(3, 20))) + kEnd,
          "tab 1:0+80 | r1 1:0+60 | c1 1:0+60 | c2 1:0+60 | m 1:0+60 | r3 1:60+20 | c3 1:60+20 | m3 1:60+20 | e 1:80+10"},
      {"two cells, 12 lines and 2 lines", mono(70) + table(std::string("<tr id=r1><td id=c1>" + lines(12) + "</td><td id=c2>X<br>X</td></tr>" + row(3, 20))) + kEnd,
          "tab 0:70+30 1:0+100 2:0+20 | r1 0:70+30 1:0+90 | c1 0:70+30 1:0+90 | c2 0:70+30 1:0+90 | r3 2:0+20 | c3 2:0+20 | m3 2:0+20 | e 2:20+10"},
      {"row 1 fits, row 2 two cells 12 lines and mono 60", mono(50) + table(row(1, 20) + "<tr id=r2><td id=c2>" + lines(12) + "</td><td id=c3>" + mono(60, "m", kSized) + "</td></tr>") + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+20 | c1 0:50+20 | m1 0:50+20 | r2 1:0+100 2:0+20 | c2 1:0+100 2:0+20 | c3 1:0+100 2:0+20 | m 1:0+60 | e 2:20+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Avoided breaks, captions, `vertical-align`, and the edges of a cell that breaks, likewise. (A table whose rows all move away
// from under its caption fills its column, by the text; Chromium ends it with the caption.)
TEST(TableBreak, AvoidedBreaksCaptionsAndCells) {
  const Case rows[] = {
      {"table break-inside avoid", mono(50) + table(three(30), "break-inside:avoid") + kEnd,
          "tab 1:0+90 | r1 1:0+30 | c1 1:0+30 | m1 1:0+30 | r2 1:30+30 | c2 1:30+30 | m2 1:30+30 | r3 1:60+30 | c3 1:60+30 | m3 1:60+30 | e 1:90+10"},
      {"group avoid", mono(50) + table(group(1, row(1, 20)) + group(2, row(2, 30) + row(3, 30), "break-inside:avoid")) + kEnd,
          "tab 0:50+50 1:0+60 | g1 0:50+20 | r1 0:50+20 | c1 0:50+20 | m1 0:50+20 | g2 1:0+60 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:60+10"},
      {"row avoid, 6 lines, 30 left", mono(50) + table(line_row(1, 2) + line_row(2, 6, "break-inside:avoid")) + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+20 | c1 0:50+20 | r2 1:0+60 | c2 1:0+60 | e 1:60+10"},
      {"row avoid, 12 lines", mono(50) + table(line_row(1, 2) + line_row(2, 12, "break-inside:avoid")) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+20 | c1 0:50+20 | r2 1:0+100 2:0+20 | c2 1:0+100 2:0+20 | e 2:20+10"},
      {"cell avoid, 6 lines", mono(50) + table(line_row(1, 2) + "<tr id=r2><td id=c2 style='break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X</td></tr>") + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+20 | c1 0:50+20 | r2 1:0+60 | c2 1:0+60 | e 1:60+10"},
      {"row 3 break-before avoid", mono(20) + table(row(1, 30) + row(2, 30) + row(3, 30, "break-before:avoid")) + kEnd,
          "tab 0:20+80 1:0+60 | r1 0:20+30 | c1 0:20+30 | m1 0:20+30 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:60+10"},
      {"row 2 after avoid", mono(20) + table(row(1, 30) + row(2, 30, "break-after:avoid") + row(3, 30)) + kEnd,
          "tab 0:20+80 1:0+60 | r1 0:20+30 | c1 0:20+30 | m1 0:20+30 | r2 1:0+30 | c2 1:0+30 | m2 1:0+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:60+10"},
      {"caption top of 30, row of 30, 40 left", mono(60) + table(std::string("<caption id=k>" + mono(30) + "</caption>" + three(30))) + kEnd,
          "tab 0:60+40 1:0+90 | k 0:60+30 | r1 1:0+30 | c1 1:0+30 | m1 1:0+30 | r2 1:30+30 | c2 1:30+30 | m2 1:30+30 | r3 1:60+30 | c3 1:60+30 | m3 1:60+30 | e 1:90+10"},
      {"caption top of 30, exact", mono(70) + table(std::string("<caption id=k>" + mono(30) + "</caption>" + three(30))) + kEnd,
          "tab 0:70+30 1:0+90 | k 0:70+30 | r1 1:0+30 | c1 1:0+30 | m1 1:0+30 | r2 1:30+30 | c2 1:30+30 | m2 1:30+30 | r3 1:60+30 | c3 1:60+30 | m3 1:60+30 | e 1:90+10"},
      {"caption of 12 lines", mono(50) + table(std::string("<caption id=k>" + lines(12) + "</caption>" + row(1, 30))) + kEnd,
          "tab 0:50+50 1:0+100 | k 0:50+50 1:0+70 | r1 1:70+30 | c1 1:70+30 | m1 1:70+30 | e 2:0+10"},
      {"caption bottom, no room", mono(10) + table(std::string("<caption id=k style='caption-side:bottom'>" + mono(30) + "</caption>" + row(1, 30) + row(2, 30))) + kEnd,
          "tab 0:10+90 | k 0:70+30 | r1 0:10+30 | c1 0:10+30 | m1 0:10+30 | r2 0:40+30 | c2 0:40+30 | m2 0:40+30 | e 1:0+10"},
      {"caption with break-after avoid", mono(60) + table(std::string("<caption id=k style='break-after:avoid'>" + mono(30) + "</caption>" + three(30))) + kEnd,
          "tab 1:0+100 2:0+30 | k 1:0+30 | r1 1:30+30 | c1 1:30+30 | m1 1:30+30 | r2 1:60+30 | c2 1:60+30 | m2 1:60+30 | r3 2:0+30 | c3 2:0+30 | m3 2:0+30 | e 2:30+10"},
      {"top, tall cell beside 12 lines", mono(50) + table(std::string("<tr id=r1><td id=c1>" + lines(12) + "</td><td id=c4 style='vertical-align:top'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | c2 1:70+20 | m 0:50+20 | r2 1:70+20 | m2 1:70+20 | e 1:90+10"},
      {"middle, tall cell beside 12 lines", mono(50) + table(std::string("<tr id=r1><td id=c1>" + lines(12) + "</td><td id=c4 style='vertical-align:middle'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | c2 1:70+20 | m 0:50+20 | r2 1:70+20 | m2 1:70+20 | e 1:90+10"},
      {"bottom, tall cell beside 12 lines", mono(50) + table(std::string("<tr id=r1><td id=c1>" + lines(12) + "</td><td id=c4 style='vertical-align:bottom'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | c2 1:70+20 | m 0:50+20 | r2 1:70+20 | m2 1:70+20 | e 1:90+10"},
      {"row height 150, top", mono(50) + table(std::string("<tr id=r1 style='height:150px'><td id=c1 style='vertical-align:top'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | m 0:50+20 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"row height 150, middle", mono(50) + table(std::string("<tr id=r1 style='height:150px'><td id=c1 style='vertical-align:middle'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | m 0:50+20 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"row height 150, bottom", mono(50) + table(std::string("<tr id=r1 style='height:150px'><td id=c1 style='vertical-align:bottom'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | m 0:50+20 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"row height 150, baseline", mono(50) + table(std::string("<tr id=r1 style='height:150px'><td id=c1 style='vertical-align:baseline'><div id=m style='height:20px;contain:size;width:20px;'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | m 0:50+20 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"padding 20 in a cell that breaks", mono(50) + table(std::string("<tr id=r1><td id=c1 style='padding:20px 0'>" + lines(8) + "</td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | r2 1:70+20 | c2 1:70+20 | m2 1:70+20 | e 1:90+10"},
      {"border 5 on a cell that breaks", mono(50) + table(std::string("<tr id=r1><td id=c1 style='border:5px solid'>" + lines(8) + "</td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+65 | r1 0:50+50 1:0+45 | c1 0:50+50 1:0+45 | r2 1:45+20 | c2 1:45+20 | m2 1:45+20 | e 1:65+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Cells moved to a baseline, the table's end edges, percentages in a cell that breaks, and tables without rows, likewise. Where
// the end edges alone go on, the rows' fragment fills its column all the same (CSS Fragmentation 3, 5.1; Chromium ends it with
// the rows). In a row that does not break, the shift to the baseline is Firefox's: Chromium leaves it out in a column.
TEST(TableBreak, BaselinesEndEdgesAndPercentages) {
  const Case rows[] = {
      {"baseline, 3 lines, no break", table("<tr id=r1><td id=c1 style='vertical-align:baseline'><div id=i>X<br>X<br>X</div></td><td id=c2 style='vertical-align:baseline;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>") + kEnd,
          "tab 0:0+38 | r1 0:0+38 | c1 0:0+38 | i 0:8+30 | c2 0:0+38 | j 0:0+20 | e 0:38+10"},
      {"baseline, 12 lines, breaks", mono(50) + table("<tr id=r1><td id=c1 style='vertical-align:baseline'><div id=i>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></td><td id=c4 style='vertical-align:baseline;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:50+50 1:0+98 | r1 0:50+50 1:0+78 | c1 0:50+50 1:0+78 | i 0:50+50 1:0+70 | c2 1:78+20 | j 0:50+20 | r2 1:78+20 | m2 1:78+20 | e 1:98+2 2:0+8"},
      {"top, 12 lines, breaks", mono(50) + table("<tr id=r1><td id=c1 style='vertical-align:top'><div id=i>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></td><td id=c4 style='vertical-align:top;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | i 0:50+50 1:0+70 | c2 1:70+20 | j 0:50+20 | r2 1:70+20 | m2 1:70+20 | e 1:90+10"},
      {"baseline, 4 lines, 45 left (fits but for the shift)", mono(55) + table("<tr id=r1><td id=c1 style='vertical-align:baseline'><div id=i>X<br>X<br>X<br>X</div></td><td id=c4 style='vertical-align:baseline;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:55+45 1:0+23 | r1 0:55+45 1:0+3 | c1 0:55+45 1:0+3 | i 0:55+40 | c2 1:3+20 | j 0:55+20 | r2 1:3+20 | m2 1:3+20 | e 1:23+10"},
      {"baseline, 5 lines, 55 left", mono(45) + table("<tr id=r1><td id=c1 style='vertical-align:baseline'><div id=i>X<br>X<br>X<br>X<br>X</div></td><td id=c4 style='vertical-align:baseline;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:45+55 1:0+23 | r1 0:45+55 1:0+3 | c1 0:45+55 1:0+3 | i 0:45+50 | c2 1:3+20 | j 0:45+20 | r2 1:3+20 | m2 1:3+20 | e 1:23+10"},
      {"top, 5 lines, 55 left", mono(45) + table("<tr id=r1><td id=c1 style='vertical-align:top'><div id=i>X<br>X<br>X<br>X<br>X</div></td><td id=c4 style='vertical-align:top;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:45+55 1:0+20 | r1 0:45+50 | c1 0:45+50 | i 0:45+50 | c2 1:0+20 | j 0:45+20 | r2 1:0+20 | m2 1:0+20 | e 1:20+10"},
      {"baseline, both long", mono(50) + table("<tr id=r1><td id=c1 style='vertical-align:baseline'><div id=i>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></td><td id=c4 style='vertical-align:baseline;font-size:20px;line-height:20px'><div id=j>X<br>X<br>X<br>X<br>X<br>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:50+50 1:0+100 | r1 0:50+50 1:0+80 | c1 0:50+50 1:0+80 | i 0:50+50 1:0+70 | c2 1:80+20 | j 0:50+50 1:0+80 | r2 1:80+20 | m2 1:80+20 | e 2:0+10"},
      {"baseline, row height 150", mono(50) + table("<tr id=r1 style='height:150px'><td id=c1 style='vertical-align:baseline'><div id=i>X<br>X</div></td><td id=c4 style='vertical-align:baseline;font-size:20px;line-height:20px'><div id=j>X</div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | i 0:50+20 | c2 2:0+20 | j 0:50+20 | r2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"end border 10, rows fill 95", mono(5) + table(row(1, 30) + row(2, 30) + row(3, 30), "border-bottom:10px solid") + kEnd,
          "tab 0:5+95 1:0+40 | r1 0:5+30 | c1 0:5+30 | m1 0:5+30 | r2 0:35+30 | c2 0:35+30 | m2 0:35+30 | r3 1:0+30 | c3 1:0+30 | m3 1:0+30 | e 1:40+10"},
      {"end border 10, one row fills 95", mono(5) + table(row(1, 90), "border-bottom:10px solid") + kEnd,
          "tab 1:0+100 | r1 1:0+90 | c1 1:0+90 | m1 1:0+90 | e 2:0+10"},
      {"end border 10, one row of lines fills 95", mono(5) + table(line_row(1, 9), "border-bottom:10px solid") + kEnd,
          "tab 1:0+100 | r1 1:0+90 | c1 1:0+90 | e 2:0+10"},
      {"end spacing 10, rows fill 95", mono(5) + table(row(1, 35) + row(2, 35), "border-spacing:10px") + kEnd,
          "tab 0:5+95 | r1 0:15+35 | c1 0:15+35 | m1 0:15+35 | r2 0:60+35 | c2 0:60+35 | m2 0:60+35 | e 1:0+10"},
      {"end spacing 10 exactly, then border", mono(10) + table(row(1, 30) + row(2, 30), "border-spacing:10px;border-bottom:5px solid") + kEnd,
          "tab 0:10+90 | r1 0:20+30 | c1 0:20+30 | m1 0:20+30 | r2 0:60+30 | c2 0:60+30 | m2 0:60+30 | e 1:0+10"},
      {"table at the top, end border no room", table(row(1, 95), "border-bottom:10px solid") + kEnd,
          "tab 0:0+100 1:0+10 | r1 0:0+95 | c1 0:0+95 | m1 0:0+95 | e 1:10+10"},
      {"table at the top, end border no room, lines", table(line_row(1, 9), "border-bottom:20px solid") + kEnd,
          "tab 0:0+100 1:0+20 | r1 0:0+90 | c1 0:0+90 | e 1:20+10"},
      {"row of lines breaks, end border 10", mono(50) + table(line_row(1, 8), "border-bottom:10px solid") + kEnd,
          "tab 0:50+50 1:0+40 | r1 0:50+50 1:0+30 | c1 0:50+50 1:0+30 | e 1:40+10"},
      {"table height 95, rows of 20, end border 10", mono(5) + table(row(1, 20) + row(2, 20), "height:95px;border-bottom:10px solid;box-sizing:content-box") + kEnd,
          "tab 0:5+95 1:0+57.5 | r1 0:5+47.5 | c1 0:5+47.5 | m1 0:5+20 | r2 1:0+47.5 | c2 1:0+47.5 | m2 1:0+20 | e 1:57.5+10"},
      {"start border 60, row 50", mono(50) + table(row(1, 20), "border-top:60px solid") + kEnd,
          "tab 1:0+80 | r1 1:60+20 | c1 1:60+20 | m1 1:60+20 | e 1:80+10"},
      {"percent height child of 40%, cell 150", mono(50) + table(std::string("<tr id=r1><td id=c1 style='height:150px'><div id=p style='height:40%'></div><div id=q style='height:10px'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | p 0:50+50 1:0+10 | q 1:10+10 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"percent height child of 100% of an auto cell, row 150", mono(50) + table(std::string("<tr id=r1 style='height:150px'><td id=c1><div id=p style='height:100%'></div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | p 0:50+0 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"percent height child with lines", mono(50) + table(std::string("<tr id=r1><td id=c1 style='height:150px'><div id=p style='height:100%'>" + lines(12) + "</div></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+100 2:0+20 | r1 0:50+50 1:0+100 | c1 0:50+50 1:0+100 | p 0:50+50 1:0+100 | r2 2:0+20 | c2 2:0+20 | m2 2:0+20 | e 2:20+10"},
      {"no rows, border and spacing", mono(50) + table("", "height:150px;border:10px solid;border-spacing:10px") + kEnd,
          "tab 0:50+50 1:0+100 | e 2:0+10"},
      {"no rows, 60 with 50 left", mono(50) + table("", "height:60px") + kEnd,
          "tab 0:50+50 1:0+10 | e 1:10+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// What no break divides moves with its row, and overflows the row's first fragment.
TEST(TableBreak, CellsThatStayWhole) {
  const Case rows[] = {
      {"hidden cell, 7 lines", mono(50) + table("<tr id=r1 style=''><td id=c1 style='overflow:hidden'>X<br>X<br>X<br>X<br>X<br>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 1:0+90 | r1 1:0+70 | c1 1:0+70 | r3 1:70+20 | c3 1:70+20 | m3 1:70+20 | e 1:90+10"},
      {"hidden cell, 12 lines", mono(50) + table("<tr id=r1 style=''><td id=c1 style='overflow:hidden'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 1:0+100 2:0+40 | r1 1:0+100 2:0+20 | c1 1:0+120 | r3 2:20+20 | c3 2:20+20 | m3 2:20+20 | e 2:40+10"},
      {"hidden cell of 2 lines beside 12 lines", mono(50) + table("<tr id=r1 style=''><td id=c1 style='overflow:hidden'>X<br>X</td><td id=c2 style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 1:0+100 2:0+40 | r1 1:0+100 2:0+20 | c1 1:0+120 | c2 1:0+100 2:0+20 | r3 2:20+20 | c3 2:20+20 | m3 2:20+20 | e 2:40+10"},
      {"hidden cell of 7 lines beside 12 lines", mono(50) + table("<tr id=r1 style=''><td id=c1 style='overflow:hidden'>X<br>X<br>X<br>X<br>X<br>X<br>X</td><td id=c2 style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 1:0+100 2:0+40 | r1 1:0+100 2:0+20 | c1 1:0+120 | c2 1:0+100 2:0+20 | r3 2:20+20 | c3 2:20+20 | m3 2:20+20 | e 2:40+10"},
      {"contain size cell in a row of 70", mono(50) + table("<tr id=r1 style='height:70px'><td id=c1 style='contain:size'>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 0:50+50 1:0+40 | r1 0:50+50 1:0+20 | c1 0:50+50 1:0+20 | r3 1:20+20 | c3 1:20+20 | m3 1:20+20 | e 1:40+10"},
      {"vertical cell, 7 em", mono(50) + table("<tr id=r1 style=''><td id=c1 style='writing-mode:vertical-rl'>XXXXXXX</td></tr>" + row(3, 20)) + kEnd,
          "tab 1:0+90 | r1 1:0+70 | c1 1:0+70 | r3 1:70+20 | c3 1:70+20 | m3 1:70+20 | e 1:90+10"},
      {"vertical cell beside 12 lines", mono(50) + table("<tr id=r1 style=''><td id=c1 style='writing-mode:vertical-rl'>XXXXXXX</td><td id=c2 style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 1:0+100 2:0+40 | r1 1:0+100 2:0+20 | c1 1:0+120 | c2 1:0+100 2:0+20 | r3 2:20+20 | c3 2:20+20 | m3 2:20+20 | e 2:40+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Forced breaks: on rows, on groups, on cells and what begins them, in a cell, and at the ends of a table.
// (Beside a forced break in a cell, one with nothing left goes on with the row, as beside an unforced one; not so in Chromium.)
TEST(TableBreak, ForcedBreaks) {
  const Case rows[] = {
      {"row 2 break-before column", table(row(1, 20) + row(2, 20, "break-before:column") + row(3, 20)) + kEnd,
          "tab 0:0+100 1:0+40 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | r2 1:0+20 | c2 1:0+20 | m2 1:0+20 | r3 1:20+20 | c3 1:20+20 | m3 1:20+20 | e 1:40+10"},
      {"row 1 break-after column", table(row(1, 20, "break-after:column") + row(2, 20) + row(3, 20)) + kEnd,
          "tab 0:0+100 1:0+40 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | r2 1:0+20 | c2 1:0+20 | m2 1:0+20 | r3 1:20+20 | c3 1:20+20 | m3 1:20+20 | e 1:40+10"},
      {"cell break-before column", table(row(1, 20) + row(2, 20, "", "break-before:column") + row(3, 20)) + kEnd,
          "tab 0:0+100 1:0+40 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | r2 1:0+20 | c2 1:0+20 | m2 1:0+20 | r3 1:20+20 | c3 1:20+20 | m3 1:20+20 | e 1:40+10"},
      {"block in a cell, break-before", table(row(1, 20) + "<tr id=r2><td id=c2>" + mono(20, "m2", kSized + "break-before:column") + "</td></tr>" + row(3, 20)) + kEnd,
          "tab 0:0+100 1:0+40 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | r2 1:0+20 | c2 1:0+20 | m2 1:0+20 | r3 1:20+20 | c3 1:20+20 | m3 1:20+20 | e 1:40+10"},
      {"second block in a cell, break-before", table(row(1, 20) + "<tr id=r2><td id=c2>" + mono(20, "m2", kSized) + mono(20, "m4", kSized + "break-before:column") + "</td><td id=c4>X<br>X<br>X</td></tr>" + row(3, 20)) + kEnd,
          "tab 0:0+100 1:0+40 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | r2 0:20+80 1:0+20 | c2 0:20+80 1:0+20 | m2 0:20+20 | m4 1:0+20 | c4 0:20+80 1:0+20 | r3 1:20+20 | c3 1:20+20 | m3 1:20+20 | e 1:40+10"},
      {"first row break-before", mono(20) + table(row(1, 20, "break-before:column") + row(2, 20)) + kEnd,
          "tab 1:0+40 | r1 1:0+20 | c1 1:0+20 | m1 1:0+20 | r2 1:20+20 | c2 1:20+20 | m2 1:20+20 | e 1:40+10"},
      {"last row break-after", mono(20) + table(row(1, 20) + row(2, 20, "break-after:column")) + kEnd,
          "tab 0:20+40 | r1 0:20+20 | c1 0:20+20 | m1 0:20+20 | r2 0:40+20 | c2 0:40+20 | m2 0:40+20 | e 1:0+10"},
      {"first group break-before", mono(20) + table(group(1, row(1, 20), "break-before:column") + row(2, 20)) + kEnd,
          "tab 1:0+40 | g1 1:0+20 | r1 1:0+20 | c1 1:0+20 | m1 1:0+20 | r2 1:20+20 | c2 1:20+20 | m2 1:20+20 | e 1:40+10"},
      {"group 1 break-after", table(group(1, row(1, 20), "break-after:column") + group(2, row(2, 20))) + kEnd,
          "tab 0:0+100 1:0+20 | g1 0:0+20 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | g2 1:0+20 | r2 1:0+20 | c2 1:0+20 | m2 1:0+20 | e 1:20+10"},
      {"in a caption's end and before the first row",
          table("<caption id=k style='break-after:column'>" + mono(20) + "</caption>" + row(1, 20)) + kEnd,
          "tab 0:0+100 1:0+20 | k 0:0+20 | r1 1:0+20 | e 1:20+10"},
      {"after the footer, which is before the body in the tree",
          table("<tfoot style='break-after:column'>" + row(2, 20) + "</tfoot>" + group(1, row(1, 20))) + kEnd, "tab 0:0+40 | r1 0:0+20 | r2 0:20+20 | e 1:0+10"},
      {"before a table in the second cell", mono(20) + table("<tr id=r1><td>X</td><td><table><tr style='break-before:column'><td>X</td></tr></table></td></tr>"),
          "tab 1:0+10 | r1 1:0+10"},
      {"for pages alone", table(row(1, 20) + row(2, 20, "break-before:page")), "tab 0:0+40 | r1 0:0+20 | r2 0:20+20"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Rows of several cells, of a percentage height, collapsed, moved and empty, and a table in a cell. (A collapsed row takes no room
// after a break either: Firefox and the text. In Chromium it does.)
TEST(TableBreak, RowsOfManyKinds) {
  const Case rows[] = {
      {"three cells, 3, 8 and 13 lines", mono(50) + table(std::string("<tr id=r1><td id=c1>" + lines(3) + "</td><td id=c2>" + lines(8) + "</td><td id=c3>" + lines(13) + "</td></tr>" + row(4, 20))) + kEnd,
          "tab 0:50+50 1:0+100 | r1 0:50+50 1:0+80 | c1 0:50+50 1:0+80 | c2 0:50+50 1:0+80 | c3 0:50+50 1:0+80 | r4 1:80+20 | c4 1:80+20 | m4 1:80+20 | e 2:0+10"},
      {"table in a cell", mono(50) + table(std::string("<tr id=r1><td id=c1><table id=u><tr><td id=d1><div  style='height:30px;'></div></td></tr><tr><td id=d2><div  style='height:30px;'></div></td></tr><tr><td id=d3><div  style='height:30px;'></div></td></tr></table></td></tr>" + row(2, 20))) + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+50 1:0+40 | c1 0:50+50 1:0+40 | u 0:50+50 1:0+40 | d1 0:50+30 | d2 0:80+20 1:0+10 | d3 1:10+30 | r2 1:40+20 | c2 1:40+20 | m2 1:40+20 | e 1:60+10"},
      {"percentages of the table height, broken", mono(50) + table("<tr id=r1 style='height:50%'><td id=c1></td></tr><tr id=r2 style='height:50%'><td id=c2></td></tr>", "height:200px") + kEnd,
          "tab 0:50+50 1:0+100 2:0+50 | r1 0:50+50 1:0+50 | c1 0:50+50 1:0+50 | r2 1:50+50 2:0+50 | c2 1:50+50 2:0+50 | e 2:50+10"},
      {"collapsed row before the break", mono(50) + table(row(1, 30) + "<tr id=r2 style='visibility:collapse'><td id=c2>" + mono(30) + "</td></tr>" + row(3, 30) + row(4, 30)) + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+30 | r3 1:0+30 | r4 1:30+30 | e 1:60+10"},
      {"relative row after the break", mono(50) + table(row(1, 30) + row(2, 30, "position:relative;top:5px") + row(3, 30)) + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+30 | c1 0:50+30 | m1 0:50+30 | r2 1:5+30 | c2 1:5+30 | m2 1:5+30 | r3 1:30+30 | c3 1:30+30 | m3 1:30+30 | e 1:60+10"},
      {"row min content, height 40, 6 lines", mono(70) + table(std::string("<tr id=r1 style='height:80px'><td id=c1>" + lines(2) + "</td><td id=c2>" + lines(6) + "</td></tr>" + row(3, 20))) + kEnd,
          "tab 0:70+30 1:0+70 | r1 0:70+30 1:0+50 | c1 0:70+30 1:0+50 | c2 0:70+30 1:0+50 | r3 1:50+20 | c3 1:50+20 | m3 1:50+20 | e 1:70+10"},
      {"monolith 40 at 30 left inside a tall row", mono(50) + table(std::string("<tr id=r1><td id=c1>" + mono(30, "m1", kSized) + mono(40, "m2", kSized) + mono(40, "m3", kSized) + "</td><td id=c2>" + lines(4) + "</td></tr>" + row(3, 20))) + kEnd,
          "tab 0:50+50 1:0+100 | r1 0:50+50 1:0+80 | c1 0:50+50 1:0+80 | m1 0:50+30 | m2 1:0+40 | m3 1:40+40 | c2 0:50+50 1:0+80 | r3 1:80+20 | c3 1:80+20 | e 2:0+10"},
      {"empty table row at the end", mono(100) + table(std::string("<tr id=r1><td id=c1></td></tr>" + row(2, 20))) + kEnd,
          "tab 1:0+20 | r1 1:0+0 | c1 1:0+0 | r2 1:0+20 | c2 1:0+20 | m2 1:0+20 | e 1:20+10"},
      {"narrower second column of columns, auto width", mono(50) + table(std::string("<tr id=r1><td id=c1 style='width:50%'>" + lines(4) + "</td><td id=c2>" + lines(12) + "</td></tr>"), "width:100%") + kEnd,
          "tab 0:50+50 1:0+70 | r1 0:50+50 1:0+70 | c1 0:50+50 1:0+70 | c2 0:50+50 1:0+70 | e 1:70+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// The fragments of a table, a group, a row and a cell say which of their box's they are, and add up to its size.
TEST(TableBreak, ThePartsAddUp) {
  Flow f(mono(50) + table(group(1, line_row(1, 2) + line_row(2, 22) + line_row(3, 2))), kTables);
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  ASSERT_EQ(b.pieces.size(), 4u);
  std::map<const GLAY_Box *, int32_t> done;
  size_t continued = 0;
  for (GLAY_LayoutResult * piece : b.pieces) {
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(piece)};
    while (!todo.empty()) {
      const GLAY_Fragment * g = todo.back();
      todo.pop_back();
      const GLAY_Box * box = glay_fragment_box(g);
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back(glay_fragment_child(g, k));
      }
      if (!box) {
        continue;
      }
      EXPECT_EQ(glay_fragment_part(g) == GLAY_FRAGMENT_CONTINUED, done.count(box) != 0);
      if (done.count(box)) {
        continued++;
        EXPECT_EQ(glay_unit_to_raw(glay_fragment_consumed_block_size(g)), done[box]);
      }
      done[box] += glay_unit_to_raw(glay_fragment_size(g).block_size);
    }
  }
  EXPECT_GE(continued, 10u);
  for (const auto & [box, all] : done) {
    if (glay_box_node(box) == f.p.el("#g1")) {
      EXPECT_EQ(all, 260 * 64);
    }
    if (glay_box_node(box) == f.p.el("#c2")) {
      EXPECT_EQ(all, 220 * 64);
    }
  }
}

size_t cost(const std::string & body, int32_t high, size_t * count = nullptr) {
  Flow f(body, kTables);
  Counter c;
  Rooms in = high_of(high);
  in.allocator = &c.a;
  const Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_OK) << b.field;
  if (count) {
    *count = b.pieces.size();
  }
  return c.count;
}

TEST(TableBreak, WorkIsLinear) {
  auto rows = [](int n) { return table(times("<tr><td><div style='height:20px'></div></td><td></td></tr>", static_cast<size_t>(n))); };
  size_t few = 0, many = 0;
  const size_t a = cost(rows(100), 100 * 64), b = cost(rows(200), 100 * 64, &few), c = cost(rows(400), 100 * 64, &many);
  EXPECT_EQ(few, 40u);
  EXPECT_EQ(many, 80u);
  EXPECT_LT(c - b, (b - a) * 21 / 10);
  // One row in as many fragmentainers.
  const size_t d = cost(table("<tr style='height:5000px'><td>X</td></tr>"), 100 * 64), e = cost(table("<tr style='height:10000px'><td>X</td></tr>"), 100 * 64);
  EXPECT_LT(e, d * 21 / 10);
}

TEST(TableBreak, FailedAllocationsLeaveTheTokenUsable) {
  const std::string body = "<div style='height:50px'></div><table id=tab style='border-spacing:0'><tr id=r1><td id=c1 style='padding:0'>"
      "<div style='height:30px'></div></td></tr><tr id=r2><td id=c2 style='padding:0'><div style='height:70px'></div></td><td id=c3 style='padding:0'>"
      "</td></tr></table>";
  const char * want = "tab 0:50+50 1:0+50 | r1 0:50+30 | r2 0:80+20 1:0+50 | c2 0:80+20 1:0+50 | c3 0:80+20 1:0+50";
  fail_each(body, [&](const Flow & f, const Broken & b) { return places(f, b, want); }, want);
}

// What is not built is named, and the table is then laid out whole.
TEST(TableBreak, WhatIsNotBuiltIsRefusedByName) {
  const struct {
    std::string body;
    const char * refused;
  } rows[] = {
      {table("<tr><td rowspan=2>" + mono(80) + "</td><td>" + mono(60) + "</td></tr>" + row(2, 80)), "a cell that spans rows in a table that breaks 7.B7"},
      {table(three(40), "border-collapse:collapse"), "collapsed borders in a table that breaks 7.B7"},
      {table("<thead style='break-inside:avoid'>" + row(1, 20) + "</thead>" + row(2, 60) + row(3, 60)), "a table's repeated header or footer 7.B7"},
      {table("<tr><td><div style='height:20px'>" + mono(130) + "</div></td></tr>" + row(2, 30)), "content that overflows a cell across a break 7.B7"},
  };
  for (const auto & k : rows) {
    Flow f(k.body, kTables);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.refused << ": " << b.field;
    ASSERT_EQ(b.refused.size(), 1u) << k.refused;
    EXPECT_EQ(b.refused[0], k.refused);
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
