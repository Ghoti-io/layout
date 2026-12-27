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

#include <ghoti.io/layout/fragment_index.h>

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
  EXPECT_EQ(places_of(f, b, k.want), k.want) << k.name;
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
      // A row of no height where the room ends takes none, and stays (both browsers).
      {"an empty row at the very end", table(row(1, 50) + row(2, 50) + "<tr id=r3><td id=c3></td></tr>") + kEnd,
          "tab 0:0+100 | r1 0:0+50 | c1 0:0+50 | m1 0:0+50 | r2 0:50+50 | c2 0:50+50 | m2 0:50+50 | r3 0:100+0 | c3 0:100+0 | e 1:0+10"},
      {"an empty row at the very end, and one of 30", table(row(1, 50) + row(2, 50) + "<tr id=r3><td id=c3></td></tr>" + row(4, 30)) + kEnd,
          "tab 0:0+100 1:0+30 | r1 0:0+50 | c1 0:0+50 | m1 0:0+50 | r2 0:50+50 | c2 0:50+50 | m2 0:50+50 | r3 0:100+0 | c3 0:100+0 | r4 1:0+30 | c4 1:0+30 | m4 1:0+30 | e 1:30+10"},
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

// A cell breaks at its best point, whatever is beside it, as the flow of a block does. (Chromium.)
TEST(TableBreak, EachCellBreaksAtItsOwnBestPoint) {
  const auto cells = [](const std::string & one, const std::string & two) { return table("<tr id=r1><td id=c1>" + one + "</td>" + (two.empty() ? "" : "<td id=c2>" + two + "</td>") + "</tr>") + kEnd; };
  const std::string whole = mono(80, "m", "break-inside:avoid");
  const Case rows[] = {
      {"one cell", cells(mono(50) + whole, ""), "tab 0:0+100 1:0+80 | r1 0:0+100 1:0+80 | c1 0:0+100 1:0+80 | m 1:0+80 | e 1:80+10"},
      {"beside a short one", cells(mono(50) + whole, mono(30, "h")), "tab 0:0+100 1:0+80 | r1 0:0+100 1:0+80 | c1 0:0+100 1:0+80 | m 1:0+80 | h 0:0+30 | e 1:80+10"},
      {"beside a long one", cells(mono(50) + whole, mono(230, "h")), "tab 0:0+100 1:0+100 2:0+30 | c1 0:0+100 1:0+100 2:0+30 | m 1:0+80 | h 0:0+100 1:0+100 2:0+30 | e 2:30+10"},
      {"each its own", cells(mono(50) + whole, mono(30) + mono(90, "n", "break-inside:avoid")), "tab 0:0+100 1:0+90 | m 1:0+80 | n 1:0+90 | e 1:90+10"},
      {"where it goes on", cells(mono(150, "a") + whole, mono(330, "h")), "tab 0:0+100 1:0+100 2:0+100 3:0+30 | a 0:0+100 1:0+50 | m 2:0+80 | h 0:0+100 1:0+100 2:0+100 3:0+30 | e 3:30+10"},
      {"avoided between two", cells(mono(50) + mono(30, "m", "break-after:avoid") + mono(40, "k", kSized), mono(230, "h")), "m 1:0+30 | k 1:30+40 | h 0:0+100 1:0+100 2:0+30 | e 2:30+10"},
      {"lines", cells(mono(80) + "<div id=m style='orphans:3'>" + lines(3) + "</div>", mono(230, "h")), "m 1:0+30 | h 0:0+100 1:0+100 2:0+30 | e 2:30+10"},
      // No better one is before it.
      {"it begins with it", cells(mono(120, "m", "break-inside:avoid"), mono(30, "h")), "tab 0:0+100 1:0+20 | m 0:0+100 1:0+20 | h 0:0+30 | e 1:20+10"},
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

// A break forced at the start of a cell, before which its row has nothing, divides no row: `vertical-align` says where the content of
// the other cells is, as in a row that was not asked to break (both pinned browsers).
TEST(TableBreak, ABreakThatDividesNoRowLeavesItsCellsAligned) {
  const std::string cells = "<td id=k1>" + mono(40, "n1", kSized + "break-before:column") + "</td><td id=k2 style='vertical-align:middle'>" +
      mono(10, "n2", kSized) + "</td><td id=k3 style='vertical-align:bottom'>" + mono(10, "n3", kSized) + "</td></tr>";
  const Case rows[] = {
      {"the first row, at the start", table("<tr id=s1>" + cells),
          "tab 0:0+40 | s1 0:0+40 | k1 0:0+40 | n1 0:0+40 | k2 0:0+40 | n2 0:15+10 | k3 0:0+40 | n3 0:30+10"},
      {"a second row", table(row(1, 20) + "<tr id=s2>" + cells),
          "tab 0:0+100 1:0+40 | r1 0:0+20 | c1 0:0+20 | m1 0:0+20 | s2 1:0+40 | k1 1:0+40 | n1 1:0+40 | k2 1:0+40 | n2 1:15+10 | k3 1:0+40 | n3 1:30+10"},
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

// A cell that spans rows, `rN`, of cells `cN`, or a box that overflows its cell.
std::string spanning(const std::string & content, int first, int second, int third = 20, const std::string & style = "") {
  return "<tr id=r1><td id=s rowspan=2 style='" + style + "'>" + content + "</td><td id=c1>" + mono(first) + "</td></tr><tr id=r2><td id=c2>" + mono(second) +
      "</td></tr><tr id=r3><td></td><td id=c3>" + mono(third) + "</td></tr>";
}

// Cells that span rows. As in Chromium, but where the break is between two rows a cell that spans over it ends with the first
// (css-break-4, 5.3, as csswg-drafts 12801 resolved), where there it goes on to the column's end; and spacing is not repeated.
TEST(TableBreak, CellsThatSpanRows) {
  const std::string rigid = "contain:size;width:20px;";
  const Case rows[] = {
      {"break in the second row", mono(50) + table(spanning(mono(10), 30, 30)) + kEnd,
          "tab 0:50+50 1:0+30 | r1 0:50+30 1:0+0 | s 0:50+50 1:0+10 | c1 0:50+30 | r2 0:80+20 1:0+10 | c2 0:80+20 1:0+10 | r3 1:10+20 | c3 1:10+20 | e 1:30+10"},
      {"8 lines", mono(50) + table(spanning(lines(8), 30, 30)) + kEnd,
          "tab 0:50+50 1:0+50 | r1 0:50+40 1:0+0 | s 0:50+50 1:0+30 | c1 0:50+40 | r2 0:90+10 1:0+30 | c2 0:90+10 1:0+30 | r3 1:30+20 | c3 1:30+20 | e 1:50+10"},
      {"12 lines, longer than its rows", mono(50) + table(spanning(lines(12), 30, 30)) + kEnd,
          "tab 0:50+50 1:0+90 | r1 0:50+50 1:0+10 | s 0:50+50 1:0+70 | c1 0:50+50 1:0+10 | r2 1:10+60 | c2 1:10+60 | r3 1:70+20 | c3 1:70+20 | e 1:90+10"},
      {"a monolith of 60", mono(50) + table(spanning(mono(60, "m", rigid), 30, 30)) + kEnd,
          "tab 1:0+80 | r1 1:0+30 | s 1:0+60 | m 1:0+60 | c1 1:0+30 | r2 1:30+30 | c2 1:30+30 | r3 1:60+20 | c3 1:60+20 | e 1:80+10"},
      {"spacing 10", mono(40) + table(spanning(lines(8), 30, 30), "border-spacing:10px") + kEnd,
          "tab 0:40+60 1:0+70 | r1 0:50+35 1:0+0 | s 0:50+50 1:0+30 | r2 0:95+5 1:0+30 | r3 1:40+20 | e 1:70+10"},
      {"in the middle", mono(50) + table(spanning(mono(10, "m", rigid), 30, 30, 20, "vertical-align:middle")) + kEnd,
          "tab 0:50+50 1:0+30 | r1 0:50+30 1:0+0 | s 0:50+50 1:0+10 | m 0:50+10 | c1 0:50+30 | r2 0:80+20 1:0+10 | r3 1:10+20 | e 1:30+10"},
      {"of a height of 90", mono(50) + table(spanning(mono(10), 30, 30, 20, "height:90px")) + kEnd,
          "tab 0:50+50 1:0+60 | r1 0:50+45 1:0+0 | s 0:50+50 1:0+40 | c1 0:50+45 | r2 0:95+5 1:0+40 | r3 1:40+20 | e 1:60+10"},
      {"that avoids breaks", mono(50) + table(spanning(lines(6), 30, 30, 20, "break-inside:avoid")) + kEnd,
          "tab 1:0+80 | r1 1:0+30 | s 1:0+60 | c1 1:0+30 | r2 1:30+30 | r3 1:60+20 | e 1:80+10"},
      {"over a forced break before its third row",
          mono(20) + table("<tr id=r1><td id=s rowspan=3>" + lines(3) + "</td><td id=c1>" + mono(30) + "</td></tr>" + row(2, 30) + row(3, 30, "break-before:column")) + kEnd,
          "tab 0:20+80 1:0+30 | r1 0:20+30 1:0+0 | s 0:20+60 1:0+30 | r2 0:50+30 | r3 1:0+30 | e 1:30+10"},
      {"lines over a break between two rows, longer than what is left of its rows",
          mono(50) + table("<tr id=r1><td id=s rowspan=2>" + lines(6) + "</td><td id=c1>" + mono(30, "", rigid) + "</td></tr><tr id=r2><td id=c2>" + mono(30, "", rigid) +
              "</td></tr><tr id=r3><td></td><td id=c3>" + mono(20) + "</td></tr>") + kEnd,
          "tab 0:50+50 1:0+50 | r1 0:50+30 1:0+0 | s 0:50+30 1:0+30 | r2 1:0+30 | r3 1:30+20 | e 1:50+10"},
      {"its last row grows for it",
          table("<tr id=r1><td id=s rowspan=2><div id=p style='height:30px;contain:size'></div><div id=q style='height:50px;contain:size'></div></td><td id=c1>" + mono(50) +
              "</td></tr><tr id=r2 style='break-before:column'><td id=c2>" + mono(30) + "</td></tr>") + kEnd,
          "tab 0:0+100 1:0+50 | r1 0:0+50 1:0+0 | s 0:0+50 1:0+50 | p 0:0+30 | q 1:0+50 | r2 1:0+50 | c2 1:0+50 | e 1:50+10"},
      {"over a whole fragmentainer of rows",
          mono(50) + table("<tr id=r1><td id=s rowspan=5>X</td><td>" + mono(50) + "</td></tr>" + row(2, 50) + row(3, 50) + row(4, 50) + row(5, 50)) + kEnd,
          "tab 0:50+50 1:0+100 2:0+100 | r1 0:50+50 1:0+0 2:0+0 | s 0:50+50 1:0+100 2:0+100 | r2 1:0+50 | r3 1:50+50 | r4 2:0+50 | r5 2:50+50 | e 3:0+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// What overflows a cell goes on beside the rows after it.
TEST(TableBreak, ContentThatOverflowsItsCell) {
  const std::string over = "<tr id=r1><td id=c1><div id=p style='height:20px'><div id=q style='height:90px'></div></div></td></tr>";
  const Case rows[] = {
      {"past two rows", mono(50) + table(over + row(3, 20) + row(4, 20)) + kEnd,
          "tab 0:50+50 1:0+20 | r1 0:50+20 1:0+0 | c1 0:50+20 1:0+0 | p 0:50+20 1:0+0 | q 0:50+50 1:0+40 | r3 0:70+20 | r4 1:0+20 | e 1:20+10"},
      {"in a row of 60",
          mono(50) + table("<tr id=r1 style='height:60px'><td id=c1><div id=p style='height:20px'><div id=q style='height:90px'></div></div></td></tr>" + row(3, 20)) + kEnd,
          "tab 0:50+50 1:0+30 | r1 0:50+50 1:0+10 | c1 0:50+50 1:0+10 | p 0:50+20 1:0+0 | q 0:50+50 1:0+40 | r3 1:10+20 | e 1:30+10"},
      {"past the end of the table", mono(50) + table(over + row(3, 20)) + kEnd,
          "tab 0:50+40 1:0+0 | r1 0:50+20 1:0+0 | c1 0:50+20 1:0+0 | q 0:50+50 1:0+40 | r3 0:70+20 | e 0:90+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

std::string head(int high, const std::string & style = "break-inside:avoid") {
  return "<thead id=hg style='" + style + "'><tr id=hr><td id=h>" + mono(high) + "</td></tr></thead>";
}

std::string foot(int high, const std::string & style = "break-inside:avoid") {
  return "<tfoot id=fg style='" + style + "'><tr id=fr><td id=f>" + mono(high) + "</td></tr></tfoot>";
}

// Repeated headers and footers: the first of each, of a quarter of the fragmentainer at most, where breaks in it are avoided. As in
// Chromium but in two: a break forced after the header is taken (it ignores that), and a collapsed row takes no room.
TEST(TableBreak, RepeatedHeadersAndFooters) {
  const std::string over = "<tr id=r1><td id=c1><div id=p style='height:20px'><div id=q style='height:150px'></div></div></td></tr>";
  const Case rows[] = {
      {"head 20", mono(20) + table(head(20) + three(30) + row(4, 30)) + kEnd,
          "tab 0:20+80 1:0+80 | h 0:20+20 1:0+20 | r1 0:40+30 | r2 0:70+30 | r3 1:20+30 | r4 1:50+30 | e 1:80+10"},
      {"head 20, no avoid", mono(20) + table(head(20, "break-inside:auto") + three(30) + row(4, 30)) + kEnd,
          "tab 0:20+80 1:0+60 | h 0:20+20 | r1 0:40+30 | r2 0:70+30 | r3 1:0+30 | r4 1:30+30 | e 1:60+10"},
      {"head and foot 20", mono(20) + table(head(20) + foot(20) + three(20) + row(4, 20)) + kEnd,
          "tab 0:20+80 1:0+80 | h 0:20+20 1:0+20 | f 0:80+20 1:60+20 | r1 0:40+20 | r2 0:60+20 | r3 1:20+20 | r4 1:40+20 | e 1:80+10"},
      {"head 30", mono(20) + table(head(30) + three(30) + row(4, 30)) + kEnd,
          "tab 0:20+80 1:0+90 | h 0:20+30 | r1 0:50+30 | r2 1:0+30 | r3 1:30+30 | r4 1:60+30 | e 1:90+10"},
      {"foot, spacing 10, 12 lines", mono(20) + table(foot(20) + line_row(1, 12), "border-spacing:10px") + kEnd,
          "tab 0:20+80 1:0+100 2:0+60 | f 0:70+20 1:70+20 2:30+20 | r1 0:30+40 1:0+70 2:0+20 | e 2:60+10"},
      {"head and foot, spacing 10, 12 lines", table(head(20) + foot(20) + line_row(1, 12), "border-spacing:10px") + kEnd,
          "tab 0:0+100 1:0+100 2:0+100 3:0+90 | h 0:10+20 1:0+20 2:0+20 3:0+20 | f 0:70+20 1:70+20 2:70+20 3:60+20 | r1 0:40+30 1:30+40 2:30+40 3:30+20 | e 3:90+10"},
      {"foot after a forced break", mono(20) + table(foot(20, "break-inside:avoid;break-before:column") + row(1, 20) + row(2, 20)) + kEnd,
          "tab 0:20+80 1:0+20 | f 1:0+20 | r1 0:20+20 | r2 0:40+20 | e 1:20+10"},
      {"last row forces a break before the foot", mono(20) + table(foot(20) + row(1, 20) + row(2, 20, "break-after:column")) + kEnd,
          "tab 0:20+80 1:0+20 | f 1:0+20 | r1 0:20+20 | r2 0:40+20 | e 1:20+10"},
      {"head forces a break after it", mono(20) + table(head(20, "break-inside:avoid;break-after:column") + row(1, 20) + row(2, 20)) + kEnd,
          "tab 0:20+80 1:0+60 | h 0:20+20 1:0+20 | r1 1:20+20 | r2 1:40+20 | e 1:60+10"},
      {"head and foot, span over the break", mono(20) + table(head(20) + foot(20) + "<tr id=r1><td id=s rowspan=3>X<br>X<br>X</td><td>" + mono(20) + "</td></tr>" + row(2, 20) + row(3, 20) + row(4, 20)) + kEnd,
          "tab 0:20+80 1:0+80 | h 0:20+20 1:0+20 | f 0:80+20 1:60+20 | r1 0:40+20 1:20+0 | s 0:40+40 1:20+20 | r2 0:60+20 | r3 1:20+20 | r4 1:40+20 | e 1:80+10"},
      {"head and foot, border 20: no room for the end one", table(head(20) + foot(20) + row(1, 20) + row(2, 10), "border:20px solid") + kEnd,
          "tab 0:0+100 1:0+60 | h 0:20+20 1:0+20 | f 1:20+20 | r1 0:40+20 | r2 0:60+10 | e 1:60+10"},
      {"head and foot, border 20, one row", mono(10) + table(head(20) + foot(20) + row(1, 20), "border:20px solid") + kEnd,
          "tab 0:10+90 1:0+60 | h 0:30+20 1:0+20 | f 1:20+20 | r1 0:50+20 | e 1:60+10"},
      {"head, overflow past the end", mono(20) + table(head(20) + over + row(2, 20)) + kEnd,
          "tab 0:20+60 1:0+0 | h 0:20+20 | r1 0:40+20 1:0+0 | p 0:40+20 1:0+0 | q 0:40+60 1:0+90 | r2 0:60+20 | e 0:80+10"},
      {"head and foot, overflow past the end", mono(20) + table(head(20) + foot(20) + over + row(2, 20)) + kEnd,
          "tab 0:20+80 1:0+0 2:0+0 | h 0:20+20 | f 0:80+20 | r1 0:40+20 1:0+0 2:0+0 | p 0:40+20 1:0+0 2:0+0 | q 0:40+40 1:0+100 2:0+10 | r2 0:60+20 | e 1:0+10"},
      {"head of 25, a quarter", mono(20) + table(head(25) + three(30) + row(4, 30)) + kEnd,
          "tab 0:20+80 1:0+100 2:0+55 | h 0:20+25 1:0+25 2:0+25 | r1 0:45+30 | r2 1:25+30 | r3 1:55+30 | r4 2:25+30 | e 2:55+10"},
      {"head of 25, spacing 10", mono(20) + table(head(25) + three(20) + row(4, 20), "border-spacing:10px") + kEnd,
          "tab 0:20+80 1:0+100 2:0+65 | h 0:30+25 1:0+25 2:0+25 | r1 0:65+20 | r2 1:35+20 | r3 1:65+20 | r4 2:35+20 | e 2:65+10"},
      {"head 30, foot 20", mono(20) + table(head(30) + foot(20) + three(20) + row(4, 20)) + kEnd,
          "tab 0:20+80 1:0+80 | h 0:20+30 | f 0:70+20 1:60+20 | r1 0:50+20 | r2 1:0+20 | r3 1:20+20 | r4 1:40+20 | e 1:80+10"},
      {"foot 30, head 20", mono(20) + table(head(20) + foot(30) + three(20) + row(4, 20)) + kEnd,
          "tab 0:20+80 1:0+70 | h 0:20+20 1:0+20 | f 1:40+30 | r1 0:40+20 | r2 0:60+20 | r3 0:80+20 | r4 1:20+20 | e 1:70+10"},
      {"head and foot, no room for the row", mono(50) + table(head(20) + foot(20) + row(1, 20) + row(2, 20)) + kEnd,
          "tab 1:0+80 | h 1:0+20 | f 1:60+20 | r1 1:20+20 | r2 1:40+20 | e 1:80+10"},
      {"foot, no room for the row", mono(70) + table(foot(20) + row(1, 20) + row(2, 20)) + kEnd,
          "tab 1:0+60 | f 1:40+20 | r1 1:0+20 | r2 1:20+20 | e 1:60+10"},
      {"head and foot, monolith of 80", mono(30) + table(head(20) + foot(20) + "<tr id=r1><td id=c1>" + mono(80, "q", kSized) + "</td></tr>" + row(2, 20)) + kEnd,
          "tab 1:0+100 2:0+60 | h 1:0+20 2:0+20 | f 1:80+20 2:40+20 | r1 1:20+80 | q 1:20+80 | r2 2:20+20 | e 2:60+10"},
      {"head and foot, monolith of 80, nothing before", table(head(20) + foot(20) + "<tr id=r1><td id=c1>" + mono(80, "q", kSized) + "</td></tr>" + row(2, 20)) + kEnd,
          "tab 0:0+100 1:0+60 | h 0:0+20 1:0+20 | f 0:80+20 1:40+20 | r1 0:20+80 | q 0:20+80 | r2 1:20+20 | e 1:60+10"},
      {"head alone, no room", mono(90) + table(head(20)) + kEnd,
          "tab 1:0+20 | h 1:0+20 | e 1:20+10"},
      {"head and foot alone, room for one", mono(70) + table(head(20) + foot(20)) + kEnd,
          "tab 1:0+40 | h 1:0+20 | f 1:20+20 | e 1:40+10"},
      {"head of two rows, a span in it", mono(20) + table(std::string("<thead id=h style='break-inside:avoid'><tr><td id=s rowspan=2>X</td><td>" + mono(5) + "</td></tr><tr><td>" + mono(15) + "</td></tr></thead>" + three(30))) + kEnd,
          "tab 0:20+80 1:0+50 | h 0:20+20 1:0+20 | s 0:20+20 1:0+20 | r1 0:40+30 | r2 0:70+30 | r3 1:20+30 | e 1:50+10"},
      {"head with a collapsed row", mono(20) + table(std::string("<thead id=h style='break-inside:avoid'><tr style='visibility:collapse'><td>" + mono(20) + "</td></tr><tr id=r9><td>" + mono(20) + "</td></tr></thead>" + three(30))) + kEnd,
          "tab 0:20+80 1:0+50 | h 0:20+20 1:0+20 | r9 0:20+20 1:0+20 | r1 0:40+30 | r2 0:70+30 | r3 1:20+30 | e 1:50+10"},
      {"head avoids by its row alone", mono(20) + table(std::string("<thead id=h><tr style='break-inside:avoid'><td>" + mono(20) + "</td></tr></thead>" + three(30))) + kEnd,
          "tab 0:20+80 1:0+30 | h 0:20+20 | r1 0:40+30 | r2 0:70+30 | r3 1:0+30 | e 1:30+10"},
      {"head, next box avoids a break before it", mono(20) + table(head(20) + foot(20) + row(1, 20) + row(2, 20)) + "<div id=e style='height:10px;break-before:avoid'></div>",
          "tab 0:20+80 1:0+40 | h 0:20+20 1:0+20 | f 1:20+20 | r1 0:40+20 | r2 0:60+20 | e 1:40+10"},
      {"head, row 1 before a forced break in a cell", mono(20) + table(head(20) + foot(20) + "<tr id=r1><td id=c1>" + mono(10) + "<div id=q style='height:10px;break-before:column'></div></td></tr>" + row(2, 20)) + kEnd,
          "tab 0:20+80 1:0+70 | h 0:20+20 1:0+20 | f 0:80+20 1:50+20 | r1 0:40+40 1:20+10 | q 1:20+10 | r2 1:30+20 | e 1:70+10"},
      {"head with 12 lines and an ended cell beside", table(head(20) + "<tr id=r1><td id=c1>" + lines(12) + "</td><td id=c2>" + lines(2) + "</td></tr>") + kEnd,
          "tab 0:0+100 1:0+60 | h 0:0+20 1:0+20 | r1 0:20+80 1:20+40 | c2 0:20+80 1:20+40 | e 1:60+10"},
      {"foot, last row breaks", mono(20) + table(foot(20) + row(1, 20) + line_row(2, 9)) + kEnd,
          "tab 0:20+80 1:0+70 | f 0:80+20 1:50+20 | r1 0:20+20 | r2 0:40+40 1:0+50 | e 1:70+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// What is repeated is no part of its box's size, and says so; the footer's first is its box's own.
TEST(TableBreak, WhatIsRepeatedSaysSo) {
  Flow f(table("<colgroup><col id=k></colgroup>" + head(20) + foot(20) + line_row(1, 14)), kTables);
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  ASSERT_EQ(b.pieces.size(), 3u);
  std::map<const void *, std::string> parts;
  std::string columns;
  for (GLAY_LayoutResult * piece : b.pieces) {
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(piece)};
    while (!todo.empty()) {
      const GLAY_Fragment * g = todo.back();
      todo.pop_back();
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back(glay_fragment_child(g, k));
      }
      if (glay_fragment_box(g)) {
        parts[glay_box_node(glay_fragment_box(g))] += "FCR"[glay_fragment_part(g)];
        if (glay_box_node(glay_fragment_box(g)) == f.p.el("#k")) {
          columns += px(glay_unit_to_raw(glay_fragment_size(g).block_size)) + " "; // a column runs along what is repeated too
        }
      }
    }
  }
  for (const char * id : {"#hg", "#hr", "#fg", "#fr"}) {
    EXPECT_EQ(parts[f.p.el(id)], "FRR") << id;
  }
  EXPECT_EQ(parts[f.p.el("#r1")], "FCC");
  EXPECT_EQ(columns, "100 100 60 ");
}

// A cell of one width of border, `cN`, around a monolith; N is what is drawn of it in edges_at().
std::string edged(int n, int border, int high) {
  const std::string i = std::to_string(n);
  return "<td id=c" + i + " style='border:" + std::to_string(border) + "px solid'>" + mono(high, "", "contain:size;width:30px") + "</td>";
}

std::string edged_row(int n, int border, int high, const std::string & style = "") {
  return "<tr id=r" + std::to_string(n) + " style='" + style + "'>" + edged(n, border, high) + "</tr>";
}

// The collapsed borders seen going down at `x`, by fragmentainer, as a letter for whose they are, the start and the length: the number of
// cell `cN`, `T` for the table's.
std::string edges_at(const Flow & f, const Broken & b, int x) {
  std::map<const void *, char> names;
  for (char n = '1'; n <= '9'; n++) {
    names[f.p.el((std::string("#c") + n).c_str())] = n;
  }
  std::string out;
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::string seen(300, '.'); // from 100 above the fragmentainer
    std::vector<std::pair<const GLAY_Fragment *, int32_t>> todo{{glay_layout_result_fragment(b.pieces[i]), 0}};
    while (!todo.empty()) {
      const auto [g, y] = todo.back();
      todo.pop_back();
      const GLAY_FragmentTable * t = glay_fragment_table(g);
      for (size_t k = 0; t && k < t->border_count; k++) {
        const GLAY_TableBorderPiece & p = t->borders[k];
        const int from = glay_unit_to_raw(p.rect.offset.inline_offset) / 64, start = (y + glay_unit_to_raw(p.rect.offset.block_offset)) / 64;
        auto it = names.find(glay_box_node(p.box));
        for (int at = 0; x >= from && x < from + glay_unit_to_raw(p.rect.size.inline_size) / 64 && at < glay_unit_to_raw(p.rect.size.block_size) / 64; at++) {
          seen[static_cast<size_t>(100 + start + at)] = it == names.end() || !it->first ? 'T' : it->second;
        }
      }
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back({glay_fragment_child(g, k), y + glay_unit_to_raw(glay_fragment_child_offset(g, k).block_offset)});
      }
    }
    std::string runs;
    for (size_t at = 0; at < seen.size();) {
      const size_t end = std::min(seen.find_first_not_of(seen[at], at), seen.size());
      if (seen[at] != '.') {
        runs += " " + std::string(1, seen[at]) + std::to_string(static_cast<int>(at) - 100) + "+" + std::to_string(end - at);
      }
      at = end;
    }
    out += (out.empty() ? "" : " |") + runs;
  }
  return out;
}

const std::string kCollapse = "border-collapse:collapse";

// Where the rows of the collapsed model are; as in Chromium.
TEST(TableBreak, CollapsedBorders) {
  const std::string style = kCollapse + ";border:20px solid";
  const Case rows[] = {
      {"border 10 on cells", mono(40) + table(edged_row(1, 10, 20) + edged_row(2, 10, 20) + edged_row(3, 10, 20), kCollapse) + kEnd,
          "tab 0:40+60 1:0+65 | r1 0:45+30 | c1 0:45+30 | r2 1:0+30 | c2 1:0+30 | r3 1:30+30 | c3 1:30+30 | e 1:65+10"},
      {"12 lines in a cell",
          mono(40) + table("<tr id=r1><td id=c1 style='border:10px solid'>" + lines(12) + "</td></tr><tr id=r2><td id=c2 style='border:10px solid'>" + lines(2) + "</td></tr>",
              kCollapse) + kEnd,
          "tab 0:40+60 1:0+100 2:0+35 | r1 0:45+55 1:0+75 | c1 0:45+55 1:0+75 | r2 2:0+30 | c2 2:0+30 | e 2:35+10"},
      {"table border 20", mono(40) + table(three(20), style) + kEnd,
          "tab 0:40+60 1:0+40 | r1 0:50+30 | m1 0:60+20 | r2 0:80+20 | m2 0:80+20 | r3 1:0+30 | m3 1:0+20 | e 1:40+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// What is drawn at a break: of a line between two rows each side has its half, and in a row there is none. Read from Chromium's pixels.
TEST(TableBreak, CollapsedBordersAtABreak) {
  const std::string heads = "<thead style='break-inside:avoid'><tr>" + edged(9, 10, 10) + "</tr></thead>", feet = "<tfoot style='break-inside:avoid'><tr>" +
      edged(9, 10, 10) + "</tr></tfoot>", four = edged_row(1, 4, 16) + edged_row(2, 4, 16) + edged_row(3, 4, 16) + edged_row(4, 4, 16);
  const struct {
    const char * name;
    std::string body;
    int x;
    const char * want;
  } rows[] = {
      {"three rows, down the side", mono(40) + table(edged_row(1, 10, 20) + edged_row(2, 10, 20) + edged_row(3, 10, 20), kCollapse), 2, " 140+35 | 10+5 25+30 335+30"},
      {"three rows", mono(40) + table(edged_row(1, 10, 20) + edged_row(2, 10, 20) + edged_row(3, 10, 20), kCollapse), 20, " 140+10 170+5 | 10+5 225+10 355+10"},
      {"the second wider", mono(30) + table(edged_row(1, 10, 20) + edged_row(2, 20, 20) + edged_row(3, 10, 20), kCollapse), 20, " 130+10 260+10 | 20+10 230+20 370+10"},
      {"the first wider", mono(30) + table(edged_row(1, 20, 20) + edged_row(2, 10, 40), kCollapse), 20, " 130+20 170+10 | 10+10 250+10"},
      {"in a row, down the side", mono(40) + table("<tr><td id=c1 style='border:10px solid'>" + lines(12) + "</td></tr>" + edged_row(2, 10, 20), kCollapse), 2,
          " 140+60 | 10+75 | 10+5 25+30"},
      {"in a row", mono(40) + table("<tr><td id=c1 style='border:10px solid'><div style='width:30px'>" + lines(12) + "</div></td></tr>" + edged_row(2, 10, 20), kCollapse),
          33, " 140+10 | 170+5 | 10+5 225+10"},
      {"the table's, down the side", mono(40) + table(three(20), kCollapse + ";border:20px solid"), 5, " T40+60 | T0+40"},
      {"the table's", mono(40) + table(three(20), kCollapse + ";border:20px solid"), 30, " T40+20 | T20+20"},
      {"the table's cloned, down the side", mono(40) + table(three(20), kCollapse + ";border:20px solid;box-decoration-break:clone"), 5, " T40+40 | T10+60"},
      {"the table's cloned", mono(40) + table(three(20), kCollapse + ";border:20px solid;box-decoration-break:clone"), 30, " T40+20 | T50+20"},
      {"a repeated header", mono(40) + table(heads + four, kCollapse), 20, " 940+10 960+10 186+2 | 90+10 920+3 123+4 927+3 243+4 363+4 483+4"},
      {"a repeated footer", mono(40) + table(feet + four, kCollapse), 20, " 140+4 957+10 977+10 | 10+2 218+4 338+4 958+10 978+10"},
      {"a span over the break, at its side",
          mono(40) + table("<tr><td rowspan=2 id=c1 style='border:10px solid'></td>" + edged(2, 10, 20) + "</tr>" + edged_row(3, 10, 30) + "<tr><td id=c4 style='border:10px solid'></td>" +
              edged(5, 10, 20) + "</tr>", kCollapse), 2, " 140+35 | 10+45 445+30"},
  };
  for (const auto & k : rows) {
    Flow f(k.body, kTables);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    ASSERT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
    EXPECT_EQ(edges_at(f, b, k.x), k.want) << k.name;
  }
}

// The pieces of the collapsed borders as they are drawn, with what they go through of a crossing that another has: of each fragmentainer
// in their order, the letter of the side, the cell, and the start and the end down and across.
std::string drawn_edges(const Flow & f, const Broken & b) {
  std::string out;
  for (GLAY_LayoutResult * piece : b.pieces) {
    out += out.empty() ? "" : " |";
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(piece)};
    while (!todo.empty()) {
      const GLAY_Fragment * g = todo.back();
      todo.pop_back();
      const GLAY_FragmentTable * t = glay_fragment_table(g);
      for (size_t k = 0; t && k < t->border_count; k++) {
        const GLAY_TableBorderPiece & p = t->borders[k];
        int at[4] = {glay_unit_to_raw(p.rect.offset.block_offset), glay_unit_to_raw(p.rect.size.block_size), glay_unit_to_raw(p.rect.offset.inline_offset),
            glay_unit_to_raw(p.rect.size.inline_size)};
        const bool across = p.side == GMARK_CSS_SIDE_TOP || p.side == GMARK_CSS_SIDE_BOTTOM;
        const int lap = glay_unit_to_raw(p.start_lap);
        at[across ? 2 : 0] -= lap;
        at[across ? 3 : 1] += lap + glay_unit_to_raw(p.end_lap);
        char cell = '?';
        for (char n = '1'; n <= '9'; n++) {
          const auto node = f.p.el((std::string("#c") + n).c_str());
          cell = node && node == glay_box_node(p.box) ? n : cell;
        }
        char text[80];
        std::snprintf(text, sizeof text, " %c%c %d-%d,%d-%d", "trbl"[p.side], cell, at[0] / 64, (at[0] + at[1]) / 64, at[2] / 64, (at[2] + at[3]) / 64);
        out += text;
      }
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back(glay_fragment_child(g, k));
      }
    }
  }
  return out;
}

// Where a table is broken at a line, what goes down is drawn as far as the break and no farther, and the border along the break leaves
// a crossing out only for one on its own side of it. Read from Chromium's pixels.
TEST(TableBreak, CollapsedCrossingsAtABreak) {
  auto cell = [](int n, const std::string & style, int columns = 1) {
    return "<td id=c" + std::to_string(n) + " colspan=" + std::to_string(columns) + " style='border:8px solid;" + style + "'>" +
        mono(20, "", "contain:size;width:32px") + "</td>";
  };
  const std::string wide = "border-left-width:20px";
  auto broken = [&](const std::string & above, const std::string & below) {
    return mono(50) + table("<tr>" + above + "</tr><tr>" + below + "</tr>", kCollapse);
  };
  const struct {
    const char * name;
    std::string body;
    const char * want;
  } cases[] = {
      {"as wide", broken(cell(1, ""), cell(2, "")),
          " l1 0-32,0-8 t1 0-8,0-48 r1 0-32,40-48 b1 28-32,0-48 | l2 0-32,0-8 b1 0-4,0-48 r2 0-32,40-48 b2 24-32,0-48"},
      {"wider down", broken(cell(1, "border-width:8px 12px"), cell(2, "border-width:8px 12px")),
          " l1 0-32,0-12 t1 0-8,12-44 r1 0-32,44-56 b1 28-32,12-44 | l2 0-32,0-12 b1 0-4,12-44 r2 0-32,44-56 b2 24-32,12-44"},
      {"wider along", broken(cell(1, "border-width:12px 8px"), cell(2, "border-width:12px 8px")),
          " l1 12-38,0-8 t1 0-12,0-48 r1 12-38,40-48 b1 32-38,0-48 | l2 0-26,0-8 b1 0-6,0-48 r2 0-26,40-48 b2 26-38,0-48"},
      {"wide below", broken(cell(1, "") + cell(2, ""), cell(3, wide) + cell(4, wide)),
          " l1 0-32,6-14 t1 0-8,6-66 r1 0-32,58-66 t2 0-8,66-112 r2 0-32,104-112 b1 28-32,6-66 b2 28-32,66-112 | l3 0-32,0-20 b1 0-4,20-52 l4 0-32,52-72 b2 0-4,72-112 r4 0-32,104-112 b3 24-32,20-52 b4 24-32,72-112"},
      {"wide above", broken(cell(1, wide) + cell(2, wide), cell(3, "") + cell(4, "")),
          " l1 0-32,0-20 t1 0-8,20-52 l2 0-32,52-72 t2 0-8,72-112 r2 0-32,104-112 b1 28-32,20-52 b2 28-32,72-112 | l3 0-32,6-14 b1 0-4,6-66 r3 0-32,58-66 b2 0-4,66-112 r4 0-32,104-112 b3 24-32,6-66 b4 24-32,66-112"},
      {"wide below, a span above", broken(cell(1, "", 2), cell(3, wide) + cell(4, wide)),
          " l1 0-32,6-14 t1 0-8,6-112 r1 0-32,104-112 b1 28-32,6-62 b1 28-32,62-112 | l3 0-32,0-20 b1 0-4,20-52 l4 0-32,52-72 b1 0-4,72-112 r4 0-32,104-112 b3 24-32,20-52 b4 24-32,72-112"},
      {"wide above, a span below", broken(cell(1, wide) + cell(2, wide), cell(3, "", 2)),
          " l1 0-32,0-20 t1 0-8,20-52 l2 0-32,52-72 t2 0-8,72-112 r2 0-32,104-112 b1 28-32,20-52 b2 28-32,72-112 | l3 0-32,6-14 b1 0-4,6-62 b2 0-4,62-112 r3 0-32,104-112 b3 24-32,6-112"},
  };
  for (const auto & k : cases) {
    Flow f(k.body, kTables);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    ASSERT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
    EXPECT_EQ(drawn_edges(f, b), k.want) << k.name;
  }
}

// `box-decoration-break: clone`: a table's edges, and a cell's, have their room in every fragment.
TEST(TableBreak, ClonedEdges) {
  const std::string clone = "box-decoration-break:clone;", edges = clone + "border:5px solid;padding:3px;";
  auto cell = [&](int count, const std::string & style = "", const std::string & id = "c1") {
    return "<td id=" + id + " style='" + edges + style + "'>" + lines(count) + "</td>";
  };
  const Case rows[] = {
      {"a table", mono(40) + table(three(30), edges) + kEnd, "tab 0:40+60 1:0+76 | r1 0:48+30 | r2 1:8+30 | r3 1:38+30 | e 1:76+10"},
      {"a table, in a row", mono(40) + table(line_row(1, 14) + row(2, 20), edges) + kEnd,
          "tab 0:40+60 1:0+100 2:0+56 | r1 0:48+44 1:8+84 2:8+20 | c1 0:48+44 1:8+84 2:8+20 | r2 2:28+20 | e 2:56+10"},
      {"a table, spacing", mono(40) + table(three(20), edges + "border-spacing:10px") + kEnd,
          "tab 0:40+60 1:0+76 | r1 0:58+20 | r2 1:8+20 | r3 1:38+20 | e 1:76+10"},
      {"no room but for the end edges", mono(43) + table(row(1, 20) + row(2, 29), edges) + kEnd,
          "tab 0:43+57 1:0+45 | r1 0:51+20 | r2 1:8+29 | e 1:45+10"},
      {"a table of a given height", mono(40) + table(row(1, 20), edges + "height:120px") + kEnd,
          "tab 0:40+60 1:0+76 | r1 0:48+44 1:8+60 | e 1:76+10"},
      {"a cell", mono(40) + table("<tr id=r1>" + cell(14) + "</tr>" + row(2, 20)) + kEnd,
          "tab 0:40+60 1:0+100 2:0+56 | r1 0:40+60 1:0+100 2:0+36 | c1 0:40+60 1:0+100 2:0+36 | r2 2:36+20 | e 2:56+10"},
      {"a cell of a given height", mono(40) + table("<tr id=r1>" + cell(2, "height:120px") + "</tr>" + row(2, 20)) + kEnd,
          "tab 0:40+60 1:0+96 | r1 0:40+60 1:0+76 | c1 0:40+60 1:0+76 | r2 1:76+20 | e 1:96+4 2:0+6"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// On pages of two widths a table is as wide as each asks for, and what was found for the two is kept.
TEST(TableBreak, OtherWidthsLater) {
  Rooms in = high_of(100 * 64);
  in.width = [](size_t i) { return i % 2 ? 60 * 64 : 100 * 64; };
  auto wides = [&](const std::string & style, const std::string & want) {
    Flow f(table(times("<tr><td><div style='height:30px'></div></td></tr>", 12), style), kTables);
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << b.field;
    std::string out;
    for (GLAY_LayoutResult * piece : b.pieces) {
      std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(piece)};
      while (!todo.empty()) {
        const GLAY_Fragment * g = todo.back();
        todo.pop_back();
        if (glay_fragment_box(g) && glay_box_node(glay_fragment_box(g)) == f.p.el("#tab")) {
          out += px(glay_unit_to_raw(glay_fragment_size(g).inline_size)) + " ";
          continue;
        }
        for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
          todo.push_back(glay_fragment_child(g, k));
        }
      }
    }
    EXPECT_EQ(out, want) << style;
  };
  wides("width:50%", "50 30 50 30 ");
  wides("width:40px", "40 40 40 40 ");
  // Text that is taller in the narrower: 20 words of 40px are two on a line, or one.
  Flow f(table("<tr id=r1><td id=c1>" + times("XXXX ", 20) + "</td></tr>", "width:100%"), kTables);
  EXPECT_EQ(places_of(f, lay(f, in), "c1"), "c1 0:0+100");
  Flow g(table("<tr id=r1><td id=c1>" + times("XXXX ", 40) + "</td></tr>", "width:100%"), kTables);
  EXPECT_EQ(places_of(g, lay(g, in), "c1"), "c1 0:0+100 1:0+100 2:0+50");
  auto work = [&](int n, bool alternate) {
    Rooms r = in;
    r.width = alternate ? in.width : [](size_t) { return 100 * 64; };
    Flow h(table(times("<tr><td><div style='height:20px'></div></td></tr>", static_cast<size_t>(n)), "width:50%"), kTables);
    Counter c;
    r.allocator = &c.a;
    EXPECT_EQ(lay(h, r).result, GLAY_OK);
    return c.count;
  };
  EXPECT_LT(work(400, true) - work(200, true), (work(200, true) - work(100, true)) * 23 / 10);
}

// What overflows the fragmentainer undivided from a cell is in the height of its row and table there, and is that much of the height
// they were to have (Chromium; Firefox does not divide such a row). Two boxes of 100px in columns 60px high.
TEST(TableBreak, UndividedContentTallerThanTheFragmentainer) {
  const std::string two = "<div id=a style='contain:size;height:100px'></div><div id=b style='contain:size;height:100px'></div>";
  for (const char * height : {"", "height:200px"}) {
    Flow f("<table id=tab style='" + std::string(height) + "'><tr id=r1><td id=c1>" + two + "</td></tr></table>", kTables);
    Rooms in;
    in.high = [](size_t) { return 60 * 64; };
    const Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << b.field;
    const char * const want = "tab 0:0+100 1:0+100 | r1 0:0+100 1:0+100 | c1 0:0+100 1:0+100 | a 0:0+100 | b 1:0+100";
    EXPECT_EQ(places_of(f, b, want), want) << height;
  }
}

// But where another cell of the row has content that goes on, the room is what is done of the row, and that cell has the rest of
// its content after it (Chromium): 150px undivided beside 200px that lines divide, in columns 100px high.
TEST(TableBreak, UndividedContentBesideACellThatGoesOn) {
  Flow f(table("<tr id=r1><td id=c1><div id=a style='contain:size;height:150px'></div></td><td id=c2>" + lines(20) + "</td></tr>"), kTables);
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  const char * const want = "r1 0:0+100 1:0+100";
  EXPECT_EQ(places_of(f, b, want), want);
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
  // A cell that spans all of them has a fragment in each.
  auto spans = [&](int n) {
    return table("<tr><td rowspan=" + std::to_string(n + 1) + ">X</td><td></td></tr>" + times("<tr><td><div style='height:20px'></div></td></tr>", static_cast<size_t>(n)));
  };
  const size_t f = cost(spans(100), 100 * 64), g = cost(spans(200), 100 * 64), h = cost(spans(400), 100 * 64);
  EXPECT_LT(h - g, (g - f) * 21 / 10);
  // One row in as many fragmentainers.
  const size_t d = cost(table("<tr style='height:5000px'><td>X</td></tr>"), 100 * 64), e = cost(table("<tr style='height:10000px'><td>X</td></tr>"), 100 * 64);
  EXPECT_LT(e, d * 21 / 10);
}

TEST(TableBreak, FailedAllocationsLeaveTheTokenUsable) {
  const std::string body = "<div style='height:50px'></div><table id=tab style='border-spacing:0'><tr id=r1><td id=c1 style='padding:0'>"
      "<div style='height:30px'></div></td></tr><tr id=r2><td id=c2 style='padding:0'><div style='height:70px'></div></td><td id=c3 style='padding:0'>"
      "</td></tr></table>";
  const char * want = "tab 0:50+50 1:0+50 | r1 0:50+30 | r2 0:80+20 1:0+50 | c2 0:80+20 1:0+50 | c3 0:80+20 1:0+50";
  fail_each(body, [&](const Flow & f, const Broken & b) { return places_of(f, b, want); }, want);
  // With a cell that spans over the break, which one of them moves back.
  const std::string spans = "<div style='height:50px'></div><table id=tab style='border-spacing:0'><tr id=r1><td id=s rowspan=2 style='padding:0'>"
      "<div style='height:70px'></div></td><td style='padding:0'><div style='height:30px'></div></td></tr><tr id=r2><td style='padding:0'>"
      "<div style='height:30px;contain:size'></div></td></tr></table>";
  const char * spanned = "tab 0:50+50 1:0+35 | r1 0:50+35 1:0+0 | s 0:50+35 1:0+35 | r2 1:0+35";
  fail_each(spans, [&](const Flow & f, const Broken & b) { return places_of(f, b, spanned); }, spanned);
  // And with what is repeated.
  const std::string both = "<table id=tab style='border-spacing:0'><thead style='break-inside:avoid'><tr id=h><td style='padding:0;height:20px'></td></tr></thead>"
      "<tfoot style='break-inside:avoid'><tr id=f><td style='padding:0;height:20px'></td></tr></tfoot><tr id=r1><td style='padding:0'><div style='height:70px'></div></td></tr></table>";
  const char * repeated = "tab 0:0+100 1:0+50 | h 0:0+20 1:0+20 | f 0:80+20 1:30+20 | r1 0:20+60 1:20+10";
  fail_each(both, [&](const Flow & f, const Broken & b) { return places_of(f, b, repeated); }, repeated);
}

// What is not built is named, and the table is then laid out whole.
// A cell that no break divides, taller than a page, is seen on as many as it needs (design.md, section 16, "Slices").
TEST(TableBreak, CellsTallerThanAPageAreSliced) {
  const std::string cell = "<td id=c1 style='writing-mode:vertical-rl'><div style='width:10px;height:130px'></div></td>";
  Rooms pages = high_of(100 * 64);
  pages.kind = GLAY_FRAGMENTATION_PAGE;
  const Case rows[] = {
      {"alone in its row", table("<tr id=r1>" + cell + "</tr>" + row(2, 60)), "tab 0:0+100 1:0+90 | r1 0:0+100 1:0+30 | c1 0:0+130 1:-100+130 | r2 1:30+60"},
      {"between a repeated header and footer", table(head(20) + foot(20) + "<tr id=r1>" + cell + "</tr>" + row(2, 60)),
          "tab 0:0+100 1:0+100 2:0+100 | h 0:0+20 2:0+20 | f 2:80+20 | r1 0:20+80 1:0+50 | c1 0:20+130 1:-80+130 | r2 2:20+60"},
  };
  for (const Case & k : rows) {
    Flow f(k.body, kTables);
    const Broken b = lay(f, pages);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    ASSERT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
    EXPECT_EQ(places_of(f, b, k.want), k.want) << k.name;
  }
}

// A cell is asked again in the last fragment of its row where the break made the row longer than the cell. In a nest of tables in
// each of which that happens each table asks its cell twice, but what is inside is laid out once for each question.
TEST(TableBreak, ANestAddsLayoutsAndDoesNotMultiplyThem) {
  uint64_t at[3];
  std::string body = "X";
  for (int depth = 1; depth <= 12; depth++) {
    body = "<table><td>" + body + "<td style='width:5px'><div style='height:60px;contain:size'></div><div style='height:" + std::to_string(41 + 2 * depth) +
        "px;contain:size'></div></table>";
    if (depth % 4 == 0) {
      const Resumes r = resumes_of(body, kTables, 100);
      EXPECT_EQ(r.columns, 2u);
      at[depth / 4 - 1] = r.layouts;
    }
  }
  EXPECT_LE(at[1], 3 * at[0]);
  EXPECT_LE(at[2] - at[1], 2 * (at[1] - at[0]));
  // Nor do cells that are each asked again for a better break: each of them costs three in a column.
  body = lines(3);
  for (int depth = 1; depth <= 12; depth++) {
    body = "<table><td>" + mono(1) + "<div style='break-inside:avoid'>" + body + "</div><td style='width:5px'>" + mono(97) + mono(20, "", "break-inside:avoid") + "</table>";
    const Resumes r = resumes_of(mono(80) + body, kTables, 100);
    EXPECT_LE(r.layouts, 1 + 3 * (uint64_t)depth * r.columns) << depth;
  }
}

TEST(TableBreak, APositionedBoxInARowThatBreaksIsNotRefused) {
  // What a row contains goes to the table's wrapper, which divides it (test_multicol.cpp).
  const auto in_row = [](const std::string & style, const std::string & inner, const std::string & beside) {
    return table("<tr style='position:relative'><td><div style='position:absolute;width:5px;" + style + "'>" + inner + "</div>" + beside + "</td></tr>" + row(2, 60));
  };
  const struct {
    const char * name;
    std::string body;
  } rows[] = {
      {"divided itself", in_row("top:0", mono(60) + mono(60), mono(60))},
      {"starts after the end", in_row("top:110px", "X", mono(60))},
      {"in a row that is divided", in_row("top:0", "X", mono(60) + mono(60))},
      {"in a table that breaks after the row", in_row("top:0", "X", mono(60))},
      {"whole, and overflows", in_row("top:0;height:120px;contain:size", "", mono(60))},
      {"contained by a transform of the row", table("<tr style='transform:scale(1)'><td><div style='position:absolute;top:110px;width:5px'>X</div>" + mono(60) + "</td></tr>" + row(2, 60))},
      {"no more than a relative offset", table("<tr><td><div style='position:relative;top:90px'>X</div></td></tr>" + row(2, 60))},
      {"no more than an inline block that is overflowed",
          table("<tr><td><b style='display:inline-block;height:10px'><i style='display:block;height:150px'></i></b></td></tr>" + row(2, 60))},
  };
  for (const auto & k : rows) {
    Flow f(k.body, kTables);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    EXPECT_EQ(b.refused, std::vector<std::string>{}) << k.name;
  }
}

// A header that is repeated keeps what it contains, and each copy has all of it, however far that reaches past the fragmentainer
// (Chromium). One that is too tall to be repeated is not repeated, and its box is divided as any row's is.
TEST(TableBreak, APositionedBoxOfARepeatedHeaderIsInEachCopyWhole) {
  const auto head = [](int high) {
    return table("<thead id=h style='break-inside:avoid;position:relative'><tr><td style='padding:0;vertical-align:top'><div id=p style='position:absolute;top:0;width:5px;height:150px'></div>" +
        mono(high) + "</td></tr></thead>" + row(2, 40) + row(3, 40) + row(4, 40) + row(5, 40) + row(6, 40));
  };
  const auto where = [](const std::string & body) {
    Flow f(body, kTables);
    const Broken b = lay(f);
    EXPECT_EQ(b.result, GLAY_OK) << b.field;
    EXPECT_EQ(b.refused, std::vector<std::string>{});
    return shown(f, b, "p 0:0+0");
  };
  EXPECT_EQ(where(head(20)), "p 0:0+150 1:0+150 2:0+150");
  EXPECT_EQ(where(head(60)), "p 0:0+100 1:0+50");
}

// What begins above the column of its containing block, in a cell of a row that ends here, goes back to the column before, and the
// cell's content is aligned all the same: "d" is in the second row, at the foot of its cell, and "p" ends where "d" does
// (css-break/table/oof-in-cell-with-alignment-004).
TEST(TableBreak, APositionedBoxGoesBackFromAnAlignedCellWhoseRowEnds) {
  Flow f("<div style='columns:2;column-gap:0;column-fill:auto;width:100px;height:100px'>"
         "<table style='width:100%'><tr><td style='height:150px;padding:0'></td></tr><tr><td style='padding:0;vertical-align:bottom'>"
         "<div id=d style='position:relative;height:10px'><div id=p style='position:absolute;bottom:0;width:5px;height:200px'></div></div></td>"
         "<td style='padding:0'>" + mono(50) + "</td></tr></table></div>", kTables);
  const Broken b = lay(f, high_of(10000 * 64));
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_EQ(b.refused, std::vector<std::string>{});
  EXPECT_EQ(places_of(f, b, "d | p"), "d 0:90+10 0:0+0 | p 0:0+100 0:0+100");
}

// A cell whose child is a percentage of its height, and taller than it, ends at its own height where it breaks; the child goes on past it
// (css-break/table/table-cell-expansion-002).
TEST(TableBreak, APercentageTallerThanItsCellOverflowsTheBrokenCell) {
  Flow f("<div style='columns:2;column-gap:0;column-fill:auto;width:100px;height:100px'>"
         "<div id=c style='display:table-cell;height:200px;padding:0'><div id=a style='width:50px;height:200%'></div></div></div>", kTables);
  const Broken b = lay(f, high_of(10000 * 64));
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_EQ(places_of(f, b, "c | a"), "c 0:0+0 0:0+0 0:0+100 0:0+100 | a 0:0+100 0:0+100 0:0+100 0:0+100");
  // Both of the cell's fragments that have a height are of the box itself, so that a painter shows it in both.
  GLAY_FragmentIndex * x = nullptr;
  ASSERT_EQ(glay_fragment_index_create(nullptr, b.pieces[0], &x, nullptr), GLAY_OK);
  std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(b.pieces[0])};
  int shown = 0;
  while (!todo.empty()) {
    const GLAY_Fragment * g = todo.back();
    todo.pop_back();
    GLAY_FragmentIndexEntry at{};
    if (glay_fragment_box(g) && glay_box_node(glay_fragment_box(g)) == f.p.el("#c") && glay_unit_to_raw(glay_fragment_size(g).block_size) > 0) {
      EXPECT_TRUE(glay_fragment_index_find(x, g, &at));
      EXPECT_FALSE(at.past);
      shown++;
    }
    for (size_t i = 0; i < glay_fragment_child_count(g); i++) {
      todo.push_back(glay_fragment_child(g, i));
    }
  }
  EXPECT_EQ(shown, 2);
  glay_fragment_index_destroy(x);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
