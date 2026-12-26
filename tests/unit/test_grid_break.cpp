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

// Grid containers broken across fragmentainers (CSS Grid 2, "Fragmenting Grid Layout"; design.md section 16).

#include "fragments.h"

#include <string>

using namespace fragments;

namespace {

#define M "contain:size;width:20px;" /* a monolith */

const char * const kGrid = "body{font:10px/10px Ahem} table{border-spacing:0;font:inherit} td{padding:0;vertical-align:top}";

struct Case {
  const char * name;
  std::string body;
  const char * want;
};

void compare(const Case & k, int size = 100, GLAY_FragmentationKind kind = GLAY_FRAGMENTATION_COLUMN) {
  Flow f(k.body, kGrid, "width:" + std::to_string(size) + "px");
  Rooms in = high_of(size * 64);
  in.wide = size * 64;
  in.kind = kind;
  ASSERT_NE(f.root, nullptr) << k.name;
  const Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
  EXPECT_EQ(places_of(f, b, k.want), k.want) << k.name;
  EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
}

std::string times(const std::string & s, size_t n) {
  std::string out;
  while (n--) {
    out += s;
  }
  return out;
}

std::string box(int high, const std::string & id = "", const std::string & style = "") {
  return "<div" + (id.empty() ? "" : " id=" + id) + " style='height:" + std::to_string(high) + "px;" + style + "'></div>";
}

std::string grid(const std::string & style, const std::string & items) {
  return "<div id=f style='display:grid;" + style + "'>" + items + "</div>";
}

// As Chromium lays them out in columns 100px wide and high (Firefox breaks a grid between its rows alone), but for an item that only
// alignment puts past the end (7, 28): it begins in the next one, as far down in its row as it was;
// and but for end edges that have no room (17): a break before them alone is a last resort, so the lines before it go with them.
TEST(GridBreak, RowsGapsGrowthAndAlignment) {
  const Case rows[] = {
      {"g1 1: rows 40 40 40",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px 40px;'><div id=a></div><div id=b></div><div id=c></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | a 0:50+40 | b 0:90+10 1:0+30 | c 1:30+40 | e 1:70+10"},
      {"g1 2: the same, gap 20",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px 40px;row-gap:20px'><div id=a></div><div id=b></div><div id=c></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 0:50+40 | b 1:0+40 | c 1:60+40 | e 2:0+10"},
      {"g1 3: gap wholly past the end: rows 45 45, gap 30",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:45px 45px;row-gap:30px'><div id=a></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+45 | a 0:50+45 | b 1:0+45 | e 1:45+10"},
      {"g1 4: auto rows: 14 lines beside 3",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 0:50+50 1:0+90 | e 1:90+10"},
      {"g1 5: auto rows: 14 beside 3, then a row",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:10px'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div><div id=c>X<br>X<br>X</div><div id=d>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | a 0:50+50 1:0+90 | b 0:50+50 1:0+90 | c 2:0+30 | d 2:0+30 | e 2:30+10"},
      {"g1 6: auto rows: 3 centered beside 14",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:center'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+100 2:0+40 | b 1:55+30 | e 2:40+10"},
      {"g1 7: auto rows: 3 at the end beside 14",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:end'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+100 2:0+40 | b 2:10+30 | e 2:40+10"},
      {"g1 8: monolith 60 pushed, auto row, then a row",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div><div id=c>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+80 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+60 | c 1:60+20 | e 1:80+10"},
      {"g1 9: monolith 60 pushed, row 90px, then a row",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:90px;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div><div id=c>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | a 0:50+50 1:0+40 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+40 | c 1:40+20 | e 1:60+10"},
      {"g1 10: monolith 60 pushed, minmax(90px,auto)",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:minmax(90px,auto);grid-template-columns:30px 30px;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div><div id=c>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+80 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+60 | c 1:60+20 | e 1:80+10"},
      {"g1 11: monolith 60 pushed, 1fr, auto height",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:1fr;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div><div id=c>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+80 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+60 | c 1:60+20 | e 1:80+10"},
      {"g1 12: monolith 60 pushed, 1fr of 90px",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:1fr;grid-template-columns:30px 30px;height:90px'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+40 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+60 | e 1:40+10"},
      {"g1 13: monolith 60 pushed, auto, height 90px",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:auto;grid-template-columns:30px 30px;height:90px'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+40 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+60 | e 1:40+10"},
      {"g1 14: monoliths 30, 60 beside: 60 has no room",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | a 1:0+60 | b 1:0+60 | e 1:60+10"},
      {"g1 15: the same in the second row",
          "<div style='height:20px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div><div id=c><div style='height:30px;" M "'></div></div><div id=d><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | a 0:20+30 | b 0:20+30 | c 1:0+60 | d 1:0+60 | e 1:60+10"},
      {"g1 16: item margins 10",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='margin:10px 0'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+10 | a 0:60+40 1:0+100 | b 0:50+50 1:0+100 2:0+10 | e 2:10+10"},
      {"g1 17: padding 3, border 5",
          "<div style='height:50px;'></div><div id=f style='display:grid;border:5px solid;padding:3px'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+28 | a 0:58+42 1:0+100 2:0+20 | e 2:28+10"},
      {"g1 18: padding 3, border 5, clone",
          "<div style='height:50px;'></div><div id=f style='display:grid;border:5px solid;padding:3px;box-decoration-break:clone'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+46 | a 0:58+34 1:8+84 2:8+30 | e 2:46+10"},
      {"g1 19: padding, clone, a break between rows",
          "<div style='height:50px;'></div><div id=f style='display:grid;border:5px solid;padding:3px;box-decoration-break:clone'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+46 | a 0:58+30 | b 1:8+30 | e 1:46+10"},
      {"g1 20: item edges, clone",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='border:5px solid;padding:3px;box-decoration-break:clone'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+46 | a 0:50+50 1:0+100 2:0+46 | b 0:50+50 1:0+100 2:0+46 | e 2:46+10"},
      {"g1 21: avoid in one item",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+100 2:0+40 | b 1:0+100 2:0+40 | e 2:40+10"},
      {"g1 22: avoid in the container",
          "<div style='height:50px;'></div><div id=f style='display:grid;break-inside:avoid'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | a 1:0+80 | e 1:80+10"},
      {"g1 23: avoid between rows",
          "<div style='height:20px;'></div><div id=f style='display:grid;'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div><div id=c style='break-before:avoid'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | a 0:20+30 | b 1:0+30 | c 1:30+30 | e 1:60+10"},
      {"g1 24: height 250, one row 100%",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:100%;height:250px'><div id=a></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | a 0:50+50 1:0+100 2:0+100 | e 3:0+10"},
      {"g1 25: height 200, align-content center, row 40",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px;height:200px;align-content:center'><div id=a></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | a 1:30+40 | e 2:50+10"},
      {"g1 26: height 200, space-between, rows 40 40",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px;height:200px;align-content:space-between'><div id=a></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | a 0:50+40 | b 1:0+40 | e 2:50+10"},
      {"g1 27: height 170, end, rows 40 40",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px;height:170px;align-content:end'><div id=a></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+20 | a 1:40+40 | b 1:80+20 2:0+20 | e 2:20+10"},
      {"g1 28: a last baseline beside 14 lines",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='align-self:last baseline'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:last baseline'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+100 2:0+40 | b 2:20+20 | e 2:40+10"},
      {"g1 29: end edge alone",
          "<div style='height:75px;'></div><div id=f style='display:grid;border-bottom:10px solid'><div id=a><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | a 1:0+20 | e 1:30+10"},
      {"g1 30: an empty row at the break",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px 20px;'><div id=a><div style='height:40px;" M "'></div></div><div id=b style='grid-area:3/1;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:30+20 | e 1:50+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// As Chromium, but for the end of an item over several rows (2, 5, 6): it fills its rows in each fragment, as it does its area; and but for subgrids (20, 21): a row they share with the grid has one break, though one that is forced
// in a subgrid (22) is its own in both browsers. The subgrid still fills the rows it is over, so what follows the grid comes after those, as in
// Firefox on pages; Chromium has the subgrid grow and the rest begin after it.
TEST(GridBreak, ItemsOverSeveralRowsForcedBreaksAndNests) {
  const Case rows[] = {
      {"g2 1: 14 lines over two rows of 40+",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+20 | b 1:20+70 | s 0:50+50 1:0+90 | e 1:90+10"},
      {"g2 2: 60 empty over rows 40 40",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+40 | a 0:50+40 | b 1:0+40 | s 0:50+50 1:0+40 | e 1:40+10"},
      {"g2 3: monolith 70 over rows 40 40",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'><div style='height:70px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | a 1:0+40 | b 1:40+40 | s 1:0+80 | e 1:80+10"},
      {"g2 4: monolith 70 over rows 2,3 of 30",
          "<div style='height:20px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:30px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:30px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:30px;" M "'></div></div><div id=s style='grid-area:2/2/span 2;'><div style='height:55px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | a 0:20+30 | b 1:0+30 | c 1:30+30 | s 1:0+60 | e 1:60+10"},
      {"g2 5: an avoid over three rows",
          "<div style='height:20px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 3;break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+40 | b 1:40+40 | c 2:0+40 | s 1:0+100 2:0+40 | e 2:40+10"},
      {"g2 6: over rows, content pushed",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'><div id=p style='height:30px;" M "'></div><div id=q style='height:45px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+40 | a 0:50+40 | b 1:0+40 | s 0:50+50 1:0+40 | p 0:50+30 | q 1:0+45 | e 1:40+10"},
      {"g2 7: over rows with a gap at the break",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:0+50 | s 0:50+50 1:0+50 | e 1:50+10"},
      {"g2 8: over rows, at the end",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;align-self:end'><div id=p style='height:10px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | a 1:0+40 | b 1:40+40 | s 1:70+10 | p 1:70+10 | e 1:80+10"},
      {"g2 9: break-before on one of row 2",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:20px;" M "'></div></div><div id=b><div style='height:20px;" M "'></div></div><div id=c><div style='height:20px;" M "'></div></div><div id=d style='break-before:column'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+20 | a 0:10+20 | b 0:10+20 | c 1:0+20 | d 1:0+20 | e 1:20+10"},
      {"g2 10: break-after on one of row 1",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='break-after:column'><div style='height:20px;" M "'></div></div><div id=b><div style='height:20px;" M "'></div></div><div id=c><div style='height:20px;" M "'></div></div><div id=d><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+20 | a 0:10+20 | b 0:10+20 | c 1:0+20 | d 1:0+20 | e 1:20+10"},
      {"g2 11: break-before in row 1",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:20px;" M "'></div></div><div id=b style='break-before:column'><div style='height:20px;" M "'></div></div><div id=c><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+40 | a 1:0+20 | b 1:0+20 | c 1:20+20 | e 1:40+10"},
      {"g2 12: break-after in the last row",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:20px;" M "'></div></div><div id=b><div style='height:20px;" M "'></div></div><div id=c style='break-after:column'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+40 | a 0:10+20 | b 0:10+20 | c 0:30+20 | e 1:0+10"},
      {"g2 13: break-before of an item over rows 1,2",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:20px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:20px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;break-before:column'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+40 | a 1:0+20 | b 1:20+20 | s 1:0+40 | e 1:40+10"},
      {"g2 14: break-after of an item over rows 1,2",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:20px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:20px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:20px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;break-after:column'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+20 | a 0:10+20 | b 0:30+20 | c 1:0+20 | s 0:10+40 | e 1:20+10"},
      {"g2 15: break-before of an item over rows 2,3",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:20px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:20px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:20px;" M "'></div></div><div id=s style='grid-area:2/2/span 2;break-before:column'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+40 | a 0:10+20 | b 1:0+20 | c 1:20+20 | s 1:0+40 | e 1:40+10"},
      {"g2 16: forced break and a gap",
          "<div style='height:10px;'></div><div id=f style='display:grid;row-gap:20px'><div id=a><div style='height:20px;" M "'></div></div><div id=b style='break-before:column'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+20 | a 0:10+20 | b 1:0+20 | e 1:20+10"},
      {"g2 17: a forced break in an item",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:20px;" M "'></div><div id=q style='height:20px;break-before:column'></div></div><div id=b>X<br>X<br>X</div><div id=c><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+40 | a 0:10+90 1:0+20 | p 0:10+20 | q 1:0+20 | b 0:10+90 1:0+20 | c 1:20+20 | e 1:40+10"},
      {"g2 18: a forced break in an item, rows 60px",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-rows:60px 60px;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:20px;" M "'></div><div id=q style='height:20px;break-before:column'></div></div><div id=b>X<br>X<br>X</div><div id=c><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+30 | a 0:10+60 1:0+0 | p 0:10+20 | q 1:0+20 | b 0:10+60 | c 0:70+30 1:0+30 | e 1:30+10"},
      {"g2 19: document order against rows",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=a style='grid-area:3/1;'><div style='height:30px;" M "'></div></div><div id=b style='grid-area:1/1;'><div style='height:30px;" M "'></div></div><div id=c style='grid-area:2/1;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | a 1:30+30 | b 0:50+30 | c 1:0+30 | e 1:60+10"},
      {"g2 20: subgrid of rows",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=s style='display:grid;grid-row:span 3;grid-template-rows:subgrid'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div><div id=c><div style='height:30px;" M "'></div></div></div><div id=x style='grid-area:1/2;'>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | s 0:50+50 1:0+60 | a 0:50+40 | b 1:0+30 | c 1:30+30 | x 0:50+40 | e 1:60+10"},
      {"g2 21: subgrid, gap 20, rows pushed",
          "<div style='height:50px;'></div><div id=f style='display:grid;row-gap:20px'><div id=s style='display:grid;grid-row:span 3;grid-template-rows:subgrid'><div id=a>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=c><div style='height:30px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+40 | s 0:50+50 1:0+100 2:0+30 | a 0:50+40 | b 1:0+80 | c 2:0+30 | e 2:40+10"},
      {"g2 22: forced break in a subgrid",
          "<div style='height:10px;'></div><div id=f style='display:grid;'><div id=s style='display:grid;grid-row:span 3;grid-template-rows:subgrid'><div id=a><div style='height:20px;" M "'></div></div><div id=b style='break-before:column'><div style='height:20px;" M "'></div></div><div id=c><div style='height:20px;" M "'></div></div></div><div id=x style='grid-area:2/2;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+60 1:0+0 | s 0:10+60 1:0+0 | a 0:10+20 | b 1:0+20 | c 1:20+20 | x 0:30+20 | e 0:70+10"},
      {"g2 23: subgrid with edges",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=s style='display:grid;grid-row:span 2;grid-template-rows:subgrid;border:5px solid;padding:5px 0'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div></div><div id=x style='grid-area:2/2;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+40 | s 0:50+50 1:0+40 | a 0:60+30 | b 1:0+30 | x 1:0+40 | e 1:40+10"},
      {"g2 24: a nested grid",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=s style='display:grid;row-gap:10px'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div></div><div id=x style='grid-area:1/2;'>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | s 0:50+50 1:0+30 | a 0:50+30 | b 1:0+30 | x 0:50+50 1:0+30 | e 1:30+10"},
      {"g2 25: a nested flex column",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=s style='display:flex;flex-direction:column'><div id=a><div style='height:30px;" M "'></div></div><div id=b><div style='height:30px;" M "'></div></div></div><div id=x style='grid-area:1/2;'>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | s 0:50+50 1:0+30 | a 0:50+30 | b 1:0+30 | x 0:50+50 1:0+30 | e 1:30+10"},
      {"g2 26: a relative offset",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=a><div style='height:30px;" M "'></div></div><div id=b style='position:relative;top:5px'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | a 0:50+30 | b 1:5+30 | e 1:30+10"},
      {"g2 27: repeat(auto-fill,30px), height 200",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:repeat(auto-fill,30px);height:200px'><div id=a></div><div id=b></div><div id=c></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | a 0:50+30 | b 0:80+20 1:0+10 | c 1:10+30 | e 2:50+10"},
      {"g2 28: auto margins in a row that breaks",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='margin:auto 0'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+100 2:0+40 | b 1:60+20 | e 2:40+10"},
      {"g2 29: percentage row in height 200",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40% 60%;height:200px'><div id=a></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | a 0:50+50 1:0+30 | b 1:30+70 2:0+50 | e 2:50+10"},
      {"g2 30: masonry-free: five rows, order",
          "<div style='height:50px;'></div><div id=f style='display:grid;'><div id=a style='order:5'><div style='height:25px;" M "'></div></div><div id=b style='order:4'><div style='height:25px;" M "'></div></div><div id=c style='order:3'><div style='height:25px;" M "'></div></div><div id=d style='order:2'><div style='height:25px;" M "'></div></div><div id=e5 style='order:1'><div style='height:25px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+75 | a 1:50+25 | b 1:25+25 | c 1:0+25 | d 0:75+25 | e 1:75+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A first item that has no room, rows longer than a fragmentainer, items at its end, breaks avoided after a row and percentages, as in Chromium
// but where the browsers differ: an item has no part that is empty alone (8, 9), one that is stretched to a row of 130px goes on for all
// of that (10), and an empty row at the end stays (14, as in Firefox).
TEST(GridBreak, ItemsThatOverflowAndPointsInRows) {
  const Case rows[] = {
      {"g3 1: height 30, a monolith of 60",
          "<div style='height:60px;'></div><div id=f style='display:grid;height:30px'><div id=a><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | a 1:0+60 | e 1:30+10"},
      {"g3 2: height 30, a row of 30, a monolith of 60",
          "<div style='height:60px;'></div><div id=f style='display:grid;grid-template-rows:30px;height:30px'><div id=a><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:60+30 | a 0:60+30 | e 0:90+10"},
      {"g3 3: height 30, monoliths of 20 and 60",
          "<div style='height:60px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;height:30px'><div id=a><div style='height:20px;" M "'></div></div><div id=b><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | a 1:0+60 | b 1:0+60 | e 1:30+10"},
      {"g3 4: height 30, monoliths of 60 and 20",
          "<div style='height:60px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;height:30px'><div id=a><div style='height:60px;" M "'></div></div><div id=b><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | a 1:0+60 | b 1:0+60 | e 1:30+10"},
      {"g3 5: max-height 30, a monolith of 60",
          "<div style='height:60px;'></div><div id=f style='display:grid;max-height:30px'><div id=a><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | a 1:0+60 | e 1:30+10"},
      {"g3 6: height 30, rows 10 10, the second a monolith of 60",
          "<div style='height:60px;'></div><div id=f style='display:grid;grid-template-rows:10px 10px;height:30px'><div id=a></div><div id=b><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:60+30 | a 0:60+10 | b 0:70+10 | e 0:90+10"},
      {"g3 7: height 30, text of 6",
          "<div style='height:60px;'></div><div id=f style='display:grid;height:30px'><div id=a>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:60+30 1:0+0 | a 0:60+40 1:0+20 | e 0:90+10"},
      {"g3 8: a monolith of 130 beside a short item",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:130px;" M "'></div></div><div id=b><div style='height:10px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 | a 0:0+130 | b 0:0+100 | e 1:0+10"},
      {"g3 9: a monolith of 130 beside a short item, a row after",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:130px;" M "'></div></div><div id=b><div style='height:10px;" M "'></div></div><div id=c><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+20 | a 0:0+130 | b 0:0+100 | c 1:0+20 | e 1:20+10"},
      {"g3 10: a monolith of 130 beside 12 lines",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:130px;" M "'></div></div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+30 | a 0:0+130 | b 0:0+100 1:0+30 | e 1:30+10"},
      {"g3 11: a monolith of 130 beside 15 lines, a row after",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:130px;" M "'></div></div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=c><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+70 | a 0:0+130 1:0+50 | b 0:0+100 1:0+50 | c 1:50+20 | e 1:70+10"},
      {"g3 12: an empty item at the end",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:50px;" M "'></div></div><div id=b style='align-self:end'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 | a 0:50+50 | b 0:100+0 | e 1:0+10"},
      {"g3 13: an empty item at the end, a row after",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:50px;" M "'></div></div><div id=b style='align-self:end'></div><div id=c><div style='height:10px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+10 | a 0:50+50 | b 0:100+0 | c 1:0+10 | e 1:10+10"},
      {"g3 14: rows 50 0 20",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:50px 0 20px;'><div id=a></div><div id=b></div><div id=c></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+20 | a 0:50+50 | b 0:100+0 | c 1:0+20 | e 1:20+10"},
      {"g3 15: a break after a row avoided, points in the row",
          "<div style='height:10px;'></div><div id=f style='display:grid;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:40px;" M "'></div></div><div id=b style='break-before:avoid'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+30 | a 0:10+70 | p 0:10+30 | q 0:40+40 | b 1:0+30 | e 1:30+10"},
      {"g3 16: the same, a row before",
          "<div id=f style='display:grid;'><div id=z><div style='height:10px;" M "'></div></div><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:40px;" M "'></div></div><div id=b style='break-before:avoid'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 | z 0:0+10 | a 1:0+70 | p 1:0+30 | q 1:30+40 | b 1:70+30 | e 2:0+10"},
      {"g3 17: a break after the last row avoided",
          "<div style='height:10px;'></div><div id=f style='display:grid;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:40px;" M "'></div></div></div><div id=y style='height:30px;break-before:avoid'></div>",
          "f 0:10+70 | a 0:10+70 | p 0:10+30 | q 0:40+40 | y 0:80+20 1:0+10"},
      {"g3 18: a percentage longer than its item",
          "<div style='height:80px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:200%'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+40 | a 1:0+40 | p 1:0+80 | b 1:0+40 | e 1:40+10"},
      {"g3 19: a percentage longer than its item, text beside",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:200%'></div></div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 2:0+0 | a 0:50+50 1:0+30 2:0+0 | p 0:50+50 1:0+100 2:0+10 | b 0:50+50 1:0+30 | e 1:30+10"},
      {"g3 20: a margin above a monolith",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:20px;" M "'></div></div><div id=b style='margin-top:20px'><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | a 1:0+60 | b 1:20+40 | e 1:60+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A break before a row that is avoided, against `orphans` and `widows` in it: these are dropped first (css-break-3 4.4), unless a better break
// is further up. As Chromium, but for a better break further up in a grid (7), which it takes in a flex container only.
TEST(GridBreak, AnAvoidedBreakIsKeptBeforeOrphans) {
  const Case rows[] = {
      {"g10 1: 70, then 3 lines of 10, orphans 4, grid",
          "<div id=f style='display:grid;'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10"},
      {"g10 2: 70, then 3 lines of 10, orphans 4, flex",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:100px;'><div style='height:75px;" M "'></div></div><div id=b style='width:100px;break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10"},
      {"g10 3: the same, not avoided, grid",
          "<div id=f style='display:grid;'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:0+75 | b 1:0+30"},
      {"g10 5: 75, then 3 lines, widows 3, grid",
          "<div id=f style='display:grid;'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;orphans:1;widows:3;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+20 | a 0:0+75 | b 0:75+25 1:0+20"},
      {"g10 6: 75, then 3 lines, widows 3, flex",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:100px;'><div style='height:75px;" M "'></div></div><div id=b style='width:100px;break-before:avoid;orphans:1;widows:3;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+20 | a 0:0+75 | b 0:75+25 1:0+20"},
      {"g10 7: a row before that, grid",
          "<div id=f style='display:grid;'><div id=z><div style='height:20px;" M "'></div></div><div id=a><div style='height:55px;" M "'></div></div><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+85 | z 0:0+20 | a 1:0+55 | b 1:55+30"},
      {"g10 8: a row before that, flex",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=z style='width:100px;'><div style='height:20px;" M "'></div></div><div id=a style='width:100px;'><div style='height:55px;" M "'></div></div><div id=b style='width:100px;break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+85 | z 0:0+20 | a 1:0+55 | b 1:55+30"},
      {"g10 9: no room for a line, grid",
          "<div id=f style='display:grid;'><div id=z><div style='height:20px;" M "'></div></div><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+100 2:0+10 | z 0:0+20 | a 1:0+75 | b 1:75+25 2:0+10"},
      {"g10 10: no room for a line, flex",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=z style='width:100px;'><div style='height:20px;" M "'></div></div><div id=a style='width:100px;'><div style='height:75px;" M "'></div></div><div id=b style='width:100px;break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+100 2:0+10 | z 0:0+20 | a 1:0+75 | b 1:75+25 2:0+10"},
      {"g10 11: no room, nothing before, grid",
          "<div id=f style='display:grid;'><div id=a><div style='height:95px;" M "'></div></div><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:0+95 | b 1:0+30"},
      {"g10 13: a monolith, grid",
          "<div id=f style='display:grid;'><div id=z><div style='height:20px;" M "'></div></div><div id=a><div style='height:55px;" M "'></div></div><div id=b style='break-before:avoid;'><div style='height:30px;" M "'></div></div></div>",
          "f 0:0+100 1:0+85 | z 0:0+20 | a 1:0+55 | b 1:55+30"},
      {"g10 15: a monolith, nothing before, grid",
          "<div id=f style='display:grid;'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;'><div style='height:30px;" M "'></div></div></div>",
          "f 0:0+100 1:0+30 | a 0:0+75 | b 1:0+30"},
      {"g10 17: two texts, the first avoids",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1/2/3'><div style='height:75px;" M "'></div></div><div id=b style='grid-area:2/1;break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div><div id=c style='grid-area:2/2;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g10 19: an empty one avoids (036)",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1/2/3'><div style='height:75px;" M "'></div></div><div id=b style='grid-area:2/1;break-before:avoid;'></div><div id=c style='grid-area:2/2;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g10 20: beside a monolith",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1/2/3'><div style='height:75px;" M "'></div></div><div id=b style='grid-area:2/1;break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div><div id=c style='grid-area:2/2;'><div style='height:40px;" M "'></div></div></div>",
          "f 0:0+100 1:0+40 | a 0:0+75 | b 1:0+40 | c 1:0+40"},
      {"g10 21: break-inside: avoid and orphans",
          "<div id=f style='display:grid;'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;break-inside:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10"},
      {"g10 22: break-inside: avoid alone",
          "<div id=f style='display:grid;'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;break-inside:avoid;orphans:1;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10"},
      {"g10 24: a flex column",
          "<div id=f style='display:flex;flex-direction:column'><div id=a><div style='height:75px;" M "'></div></div><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+10 | a 0:0+75 | b 0:75+25 1:0+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A break after a container is avoided. A grid moves whole, where a column of flex items and a block break between their items; if the break
// before the grid is avoided too, the one after it is taken.
TEST(GridBreak, AnAvoidedBreakAfterAGridMovesItWhole) {
  const Case rows[] = {
      {"g16 1: grid: the last item avoids, 40 before",
          "<div id=x style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 1:0+60 | a 1:0+30 | b 1:30+30 | y 1:60+40"},
      {"g16 2: grid: the container avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:grid;break-after:avoid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 1:0+60 | a 1:0+30 | b 1:30+30 | y 1:60+40"},
      {"g16 3: grid: the box after it avoids one before",
          "<div id=x style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div><div id=y style='height:40px;break-before:avoid;'></div>",
          "x 0:0+40 | f 1:0+60 | a 1:0+30 | b 1:30+30 | y 1:60+40"},
      {"g16 4: grid: nothing before it",
          "<div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "f 0:0+90 | a 0:0+30 | b 0:30+30 | c 0:60+30 | y 0:90+10 1:0+30"},
      {"g16 5: grid: 10 before, and the break before it avoided",
          "<div id=x style='height:10px;'></div><div id=f style='display:grid;break-before:avoid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 | a 0:10+30 | b 0:40+30 | c 0:70+30 | y 1:0+40"},
      {"g16 6: grid: 10 before, three rows",
          "<div id=x style='height:10px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 1:0+90 | a 1:0+30 | b 1:30+30 | c 1:60+30 | y 1:90+10 2:0+30"},
      {"g16 7: grid: 10 before, the break in it avoided too",
          "<div id=x style='height:10px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 1:0+90 | a 1:0+30 | b 1:30+30 | c 1:60+30 | y 1:90+10 2:0+30"},
      {"g16 8: grid: in a block, nothing before the block",
          "<div id=z><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div></div><div id=y style='height:40px;'></div>",
          "z 0:0+90 | f 0:0+90 | a 0:0+30 | b 0:30+30 | c 0:60+30 | y 0:90+10 1:0+30"},
      {"g16 9: grid: two blocks in its last item",
          "<div id=x style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='break-after:avoid;'><div id=c style='height:15px;'></div><div id=d style='height:15px;'></div></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:30+15 | d 1:45+15 | y 1:60+40"},
      {"g16 10: grid: two blocks in its only item, nothing before",
          "<div id=f style='display:grid;'><div id=b style='break-after:avoid;'><div id=c style='height:45px;'></div><div id=d style='height:45px;'></div></div></div><div id=y style='height:40px;'></div>",
          "f 0:0+90 | b 0:0+90 | c 0:0+45 | d 0:45+45 | y 0:90+10 1:0+30"},
      {"g16 11: grid: two blocks in its only item, 10 before",
          "<div id=x style='height:10px;'></div><div id=f style='display:grid;'><div id=b style='break-after:avoid;'><div id=c style='height:45px;'></div><div id=d style='height:45px;'></div></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 1:0+90 | b 1:0+90 | c 1:0+45 | d 1:45+45 | y 1:90+10 2:0+30"},
      {"g16 12: flex column: the last item avoids, 40 before",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g16 13: flex column: the container avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;break-after:avoid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g16 14: flex column: the box after it avoids one before",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div><div id=y style='height:40px;break-before:avoid;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g16 15: flex column: nothing before it",
          "<div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "f 0:0+90 | a 0:0+30 | b 0:30+30 | c 0:60+30 | y 0:90+10 1:0+30"},
      {"g16 16: flex column: 10 before, and the break before it avoided",
          "<div id=x style='height:10px;'></div><div id=f style='display:flex;flex-direction:column;break-before:avoid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+30 | a 0:10+30 | b 0:40+30 | c 1:0+30 | y 1:30+40"},
      {"g16 17: flex column: 10 before, three rows",
          "<div id=x style='height:10px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+30 | a 0:10+30 | b 0:40+30 | c 1:0+30 | y 1:30+40"},
      {"g16 18: flex column: 10 before, the break in it avoided too",
          "<div id=x style='height:10px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+60 | a 0:10+30 | b 1:0+30 | c 1:30+30 | y 1:60+40"},
      {"g16 19: flex column: in a block, nothing before the block",
          "<div id=z><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div></div><div id=y style='height:40px;'></div>",
          "z 0:0+90 | f 0:0+90 | a 0:0+30 | b 0:30+30 | c 0:60+30 | y 0:90+10 1:0+30"},
      {"g16 20: flex column: two blocks in its last item",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='break-after:avoid;'><div id=c style='height:15px;'></div><div id=d style='height:15px;'></div></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+15 | a 0:40+30 | b 0:70+30 1:0+15 | c 0:70+15 | d 1:0+15 | y 1:15+40"},
      {"g16 21: flex column: two blocks in its only item, nothing before",
          "<div id=f style='display:flex;flex-direction:column;'><div id=b style='break-after:avoid;'><div id=c style='height:45px;'></div><div id=d style='height:45px;'></div></div></div><div id=y style='height:40px;'></div>",
          "f 0:0+90 | b 0:0+90 | c 0:0+45 | d 0:45+45 | y 0:90+10 1:0+30"},
      {"g16 22: flex column: two blocks in its only item, 10 before",
          "<div id=x style='height:10px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b style='break-after:avoid;'><div id=c style='height:45px;'></div><div id=d style='height:45px;'></div></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+45 | b 0:10+90 1:0+45 | c 0:10+45 | d 1:0+45 | y 1:45+40"},
      {"g16 23: block: the last item avoids, 40 before",
          "<div id=x style='height:40px;'></div><div id=f><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g16 24: block: the container avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='break-after:avoid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g16 25: block: the box after it avoids one before",
          "<div id=x style='height:40px;'></div><div id=f><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div><div id=y style='height:40px;break-before:avoid;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g16 26: block: nothing before it",
          "<div id=f><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "f 0:0+90 | a 0:0+30 | b 0:30+30 | c 0:60+30 | y 0:90+10 1:0+30"},
      {"g16 27: block: 10 before, and the break before it avoided",
          "<div id=x style='height:10px;'></div><div id=f style='break-before:avoid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+30 | a 0:10+30 | b 0:40+30 | c 1:0+30 | y 1:30+40"},
      {"g16 28: block: 10 before, three rows",
          "<div id=x style='height:10px;'></div><div id=f><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+30 | a 0:10+30 | b 0:40+30 | c 1:0+30 | y 1:30+40"},
      {"g16 29: block: 10 before, the break in it avoided too",
          "<div id=x style='height:10px;'></div><div id=f><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+60 | a 0:10+30 | b 1:0+30 | c 1:30+30 | y 1:60+40"},
      {"g16 30: block: in a block, nothing before the block",
          "<div id=z><div id=f><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-after:avoid;'></div></div></div><div id=y style='height:40px;'></div>",
          "z 0:0+90 | f 0:0+90 | a 0:0+30 | b 0:30+30 | c 0:60+30 | y 0:90+10 1:0+30"},
      {"g16 31: block: two blocks in its last item",
          "<div id=x style='height:40px;'></div><div id=f><div id=a style='" M "height:30px;'></div><div id=b style='break-after:avoid;'><div id=c style='height:15px;'></div><div id=d style='height:15px;'></div></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+15 | a 0:40+30 | b 0:70+30 1:0+15 | c 0:70+15 | d 1:0+15 | y 1:15+40"},
      {"g16 32: block: two blocks in its only item, nothing before",
          "<div id=f><div id=b style='break-after:avoid;'><div id=c style='height:45px;'></div><div id=d style='height:45px;'></div></div></div><div id=y style='height:40px;'></div>",
          "f 0:0+90 | b 0:0+90 | c 0:0+45 | d 0:45+45 | y 0:90+10 1:0+30"},
      {"g16 33: block: two blocks in its only item, 10 before",
          "<div id=x style='height:10px;'></div><div id=f><div id=b style='break-after:avoid;'><div id=c style='height:45px;'></div><div id=d style='height:45px;'></div></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+10 | f 0:10+90 1:0+45 | b 0:10+90 1:0+45 | c 0:10+45 | d 1:0+45 | y 1:45+40"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// `break-before` of the first line or row of a container is "propagated to" the container (CSS Flexbox 1 and CSS Grid 2), also `avoid`: the box
// before it goes with it. As Chromium; Firefox does not. But a grid with a start padding (g14 6) goes back as
// a column of flex items does (27), where Chromium breaks between the padding and the first row, which is no break point.
// g17 8 and 35 are the same with nothing avoided, and in g17 9 alignment leaves a gap before the first row, where a break is allowed.
TEST(GridBreak, AnAvoidedBreakBeforeTheFirstItemsIsTheContainers) {
  const Case rows[] = {
      {"g10 23: the first row, 75 before the container",
          "<div style='height:75px;'></div><div id=f style='display:grid;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "f 0:75+25 1:0+10 | b 0:75+25 1:0+10"},
      {"g14 1: grid: the first item avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | b 1:70+30"},
      {"g14 2: grid: none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30"},
      {"g14 3: grid: the second avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30"},
      {"g14 4: grid: in a block",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=z><div id=f style='display:grid;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+60 | f 1:40+60 | a 1:40+30 | b 1:70+30"},
      {"g14 5: grid: the first item's first child avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;'><div id=a><div id=c style='" M "height:30px;break-before:avoid;'></div></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | c 1:40+30 | b 1:70+30"},
      {"g14 6: grid: with a start padding of 5",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;padding-top:5px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 2:0+30 | a 1:45+30 | b 2:0+30"},
      {"g14 7: grid: its last item avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 1:0+60 | a 1:0+30 | b 1:30+30 | y 1:60+40"},
      {"g14 8: flex row: the first item avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 9: flex row: none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+30 | a 1:0+30 | b 1:0+30"},
      {"g14 10: flex row: the second avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 11: flex row: in a block",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=z><div id=f style='display:flex;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+30 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 12: flex row: the first item's first child avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;'><div id=a><div id=c style='" M "height:30px;break-before:avoid;'></div></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | c 1:40+30 | b 1:40+30"},
      {"g14 13: flex row: with a start padding of 5",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;padding-top:5px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+35 | a 1:45+30 | b 1:45+30"},
      {"g14 14: flex row: its last item avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+30 | a 0:40+30 | b 0:40+30 | y 0:70+30 1:0+10"},
      {"g14 15: flex row that wraps: the first item avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 16: flex row that wraps: none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+30 | a 1:0+30 | b 1:0+30"},
      {"g14 17: flex row that wraps: the second avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 18: flex row that wraps: in a block",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=z><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+30 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 19: flex row that wraps: the first item's first child avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a><div id=c style='" M "height:30px;break-before:avoid;'></div></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | c 1:40+30 | b 1:40+30"},
      {"g14 20: flex row that wraps: with a start padding of 5",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;padding-top:5px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+35 | a 1:45+30 | b 1:45+30"},
      {"g14 21: flex row that wraps: its last item avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+30 | a 0:40+30 | b 0:40+30 | y 0:70+30 1:0+10"},
      {"g14 22: flex column: the first item avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | b 1:70+30"},
      {"g14 23: flex column: none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30"},
      {"g14 24: flex column: the second avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30"},
      {"g14 25: flex column: in a block",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=z><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+60 | f 1:40+60 | a 1:40+30 | b 1:70+30"},
      {"g14 26: flex column: the first item's first child avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a><div id=c style='" M "height:30px;break-before:avoid;'></div></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | c 1:40+30 | b 1:70+30"},
      {"g14 27: flex column: with a start padding of 5",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:5px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 2:0+30 | a 1:45+30 | b 2:0+30"},
      {"g14 28: flex column: its last item avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g14 29: flex column that wraps: the first item avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | b 1:70+30"},
      {"g14 30: flex column that wraps: none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30"},
      {"g14 31: flex column that wraps: the second avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30"},
      {"g14 32: flex column that wraps: in a block",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=z><div id=f style='display:flex;flex-flow:column wrap;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+60 | f 1:40+60 | a 1:40+30 | b 1:70+30"},
      {"g14 33: flex column that wraps: the first item's first child avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;'><div id=a><div id=c style='" M "height:30px;break-before:avoid;'></div></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | c 1:40+30 | b 1:70+30"},
      {"g14 34: flex column that wraps: with a start padding of 5",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;padding-top:5px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 2:0+30 | a 1:45+30 | b 2:0+30"},
      {"g14 35: flex column that wraps: its last item avoids a break after it",
          "<div id=x style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:avoid;'></div></div><div id=y style='height:40px;'></div>",
          "x 0:0+40 | f 0:40+60 1:0+30 | a 0:40+30 | b 1:0+30 | y 1:30+40"},
      {"g14 36: grid, two in the first row, the second avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='" M "height:30px;grid-area:1/1;'></div><div id=b style='" M "height:30px;grid-area:1/2;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | b 1:40+30"},
      {"g14 37: grid, reversed order",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:grid;'><div id=a style='" M "height:30px;order:2;'></div><div id=b style='" M "height:30px;order:1;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:70+30 | b 1:40+30"},
      {"g15 1: grid: 75 before",
          "<div id=y style='height:75px;'></div><div id=f style='display:grid;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10"},
      {"g15 2: grid: 40 and 35 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:grid;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 3: grid: 40 and 35 before, none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:grid;'><div id=b style='orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 0:40+35 | f 1:0+30 | b 1:0+30"},
      {"g15 4: grid: 95 before, no room for a line",
          "<div id=y style='height:95px;'></div><div id=f style='display:grid;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+95 | f 1:0+30 | b 1:0+30"},
      {"g15 5: grid: 60 and 35 before, no room for a line",
          "<div id=x style='height:60px;'></div><div id=y style='height:35px;'></div><div id=f style='display:grid;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+60 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 6: grid: the item's first child avoids",
          "<div id=y style='height:75px;'></div><div id=f style='display:grid;'><div id=b><div id=c style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g15 7: flex row: 75 before",
          "<div id=y style='height:75px;'></div><div id=f style='display:flex;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10"},
      {"g15 8: flex row: 40 and 35 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 9: flex row: 40 and 35 before, none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;'><div id=b style='orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 0:40+35 | f 1:0+30 | b 1:0+30"},
      {"g15 10: flex row: 95 before, no room for a line",
          "<div id=y style='height:95px;'></div><div id=f style='display:flex;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+95 | f 1:0+30 | b 1:0+30"},
      {"g15 11: flex row: 60 and 35 before, no room for a line",
          "<div id=x style='height:60px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+60 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 12: flex row: the item's first child avoids",
          "<div id=y style='height:75px;'></div><div id=f style='display:flex;'><div id=b><div id=c style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g15 13: flex row that wraps: 75 before",
          "<div id=y style='height:75px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10"},
      {"g15 14: flex row that wraps: 40 and 35 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 15: flex row that wraps: 40 and 35 before, none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=b style='orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 0:40+35 | f 1:0+30 | b 1:0+30"},
      {"g15 16: flex row that wraps: 95 before, no room for a line",
          "<div id=y style='height:95px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+95 | f 1:0+30 | b 1:0+30"},
      {"g15 17: flex row that wraps: 60 and 35 before, no room for a line",
          "<div id=x style='height:60px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+60 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 18: flex row that wraps: the item's first child avoids",
          "<div id=y style='height:75px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=b><div id=c style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g15 19: flex column: 75 before",
          "<div id=y style='height:75px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10"},
      {"g15 20: flex column: 40 and 35 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 21: flex column: 40 and 35 before, none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b style='orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 0:40+35 | f 1:0+30 | b 1:0+30"},
      {"g15 22: flex column: 95 before, no room for a line",
          "<div id=y style='height:95px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+95 | f 1:0+30 | b 1:0+30"},
      {"g15 23: flex column: 60 and 35 before, no room for a line",
          "<div id=x style='height:60px;'></div><div id=y style='height:35px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+60 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 24: flex column: the item's first child avoids",
          "<div id=y style='height:75px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=b><div id=c style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g15 25: block: 75 before",
          "<div id=y style='height:75px;'></div><div id=f><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10"},
      {"g15 26: block: 40 and 35 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 27: block: 40 and 35 before, none avoids",
          "<div id=x style='height:40px;'></div><div id=y style='height:35px;'></div><div id=f><div id=b style='orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+40 | y 0:40+35 | f 1:0+30 | b 1:0+30"},
      {"g15 28: block: 95 before, no room for a line",
          "<div id=y style='height:95px;'></div><div id=f><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "y 0:0+95 | f 1:0+30 | b 1:0+30"},
      {"g15 29: block: 60 and 35 before, no room for a line",
          "<div id=x style='height:60px;'></div><div id=y style='height:35px;'></div><div id=f><div id=b style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div>",
          "x 0:0+60 | y 1:0+35 | f 1:35+30 | b 1:35+30"},
      {"g15 30: block: the item's first child avoids",
          "<div id=y style='height:75px;'></div><div id=f><div id=b><div id=c style='break-before:avoid;orphans:4;widows:1;'>X<br>X<br>X</div></div></div>",
          "y 0:0+75 | f 0:75+25 1:0+10 | b 0:75+25 1:0+10 | c 0:75+25 1:0+10"},
      {"g17 1: grid: in a block, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:grid;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 2: grid: in a block, nothing avoids in it",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:grid;'><div id=a style='" M "height:10px;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 1:0+40 | f 1:0+10 | a 1:0+10 | h 1:10+30"},
      {"g17 3: grid: in an item of a grid, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=p><div id=f style='display:grid;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 4: grid: in an item of a flex column, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=p><div id=f style='display:grid;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 5: grid: itself an item of a grid",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=f style='display:grid;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 0:80+20 1:0+30 | f 0:80+10 | a 0:80+10 | h 1:0+30"},
      {"g17 6: grid: itself an item of a flex column",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=f style='display:grid;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 7: grid: at the top, a start padding of 75, text",
          "<div id=f style='display:grid;padding-top:75px;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 8: grid: the same, none avoids",
          "<div id=f style='display:grid;padding-top:75px;'><div id=a style='orphans:4;widows:1;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 9: grid: at the top, align-content 75, text",
          "<div id=f style='display:grid;height:125px;align-content:end;justify-content:end;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+25 | a 1:0+50"},
      {"g17 10: flex row: in a block, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:flex;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 11: flex row: in a block, nothing avoids in it",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:flex;'><div id=a style='" M "height:10px;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 1:0+40 | f 1:0+10 | a 1:0+10 | h 1:10+30"},
      {"g17 12: flex row: in an item of a grid, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=p><div id=f style='display:flex;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 13: flex row: in an item of a flex column, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=p><div id=f style='display:flex;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 14: flex row: itself an item of a grid",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=f style='display:flex;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 0:80+20 1:0+30 | f 0:80+10 | a 0:80+10 | h 1:0+30"},
      {"g17 15: flex row: itself an item of a flex column",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=f style='display:flex;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 16: flex row: at the top, a start padding of 75, text",
          "<div id=f style='display:flex;padding-top:75px;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 17: flex row: the same, none avoids",
          "<div id=f style='display:flex;padding-top:75px;'><div id=a style='orphans:4;widows:1;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 18: flex row: at the top, align-content 75, text",
          "<div id=f style='display:flex;height:125px;align-content:end;justify-content:end;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+25 | a 0:0+100 1:0+25"},
      {"g17 19: flex row that wraps: in a block, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 20: flex row that wraps: in a block, nothing avoids in it",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:10px;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 1:0+40 | f 1:0+10 | a 1:0+10 | h 1:10+30"},
      {"g17 21: flex row that wraps: in an item of a grid, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=p><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 22: flex row that wraps: in an item of a flex column, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=p><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 23: flex row that wraps: itself an item of a grid",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 0:80+20 1:0+30 | f 0:80+10 | a 0:80+10 | h 1:0+30"},
      {"g17 24: flex row that wraps: itself an item of a flex column",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=f style='display:flex;flex-wrap:wrap;width:50px;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 25: flex row that wraps: at the top, a start padding of 75, text",
          "<div id=f style='display:flex;flex-wrap:wrap;width:50px;padding-top:75px;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 26: flex row that wraps: the same, none avoids",
          "<div id=f style='display:flex;flex-wrap:wrap;width:50px;padding-top:75px;'><div id=a style='orphans:4;widows:1;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 27: flex row that wraps: at the top, align-content 75, text",
          "<div id=f style='display:flex;flex-wrap:wrap;width:50px;height:125px;align-content:end;justify-content:end;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+25 | a 0:75+25 1:0+30"},
      {"g17 28: flex column: in a block, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 29: flex column: in a block, nothing avoids in it",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:10px;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 1:0+40 | f 1:0+10 | a 1:0+10 | h 1:10+30"},
      {"g17 30: flex column: in an item of a grid, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=p><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 31: flex column: in an item of a flex column, the first item avoids",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=p><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | p 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 32: flex column: itself an item of a grid",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:grid'><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 0:40+40 | z 0:80+20 1:0+30 | f 0:80+10 | a 0:80+10 | h 1:0+30"},
      {"g17 33: flex column: itself an item of a flex column",
          "<div id=x style='" M "height:40px;'></div><div id=y style='" M "height:40px;'></div><div id=z style='display:flex;flex-direction:column'><div id=f style='display:flex;flex-direction:column;'><div id=a style='" M "height:10px;break-before:avoid;'></div></div><div id=h style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | z 1:40+40 | f 1:40+10 | a 1:40+10 | h 1:50+30"},
      {"g17 34: flex column: at the top, a start padding of 75, text",
          "<div id=f style='display:flex;flex-direction:column;padding-top:75px;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 35: flex column: the same, none avoids",
          "<div id=f style='display:flex;flex-direction:column;padding-top:75px;'><div id=a style='orphans:4;widows:1;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+30 | a 0:75+25 1:0+30"},
      {"g17 36: flex column: at the top, align-content 75, text",
          "<div id=f style='display:flex;flex-direction:column;height:125px;align-content:end;justify-content:end;'><div id=a style='orphans:4;widows:1;break-before:avoid;'>X<br>X<br>X<br>X<br>X</div></div>",
          "f 0:0+100 1:0+25 | a 0:75+25 1:0+30"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A break forced before the first items is one before the container, also where alignment leaves space above them, and is made once. (Chromium
// makes it before the container and before the item in a grid and in a column of flex items, and once in a flex container that wraps.)
TEST(GridBreak, AForcedBreakBeforeTheFirstItemsIsTheContainers) {
  const Case rows[] = {
      {"g18 1: grid: forced",
          "<div id=x style='height:20px;'></div><div id=f style='display:grid;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:50+30 | y 1:80+10"},
      {"g18 2: grid: forced, no space",
          "<div id=x style='height:20px;'></div><div id=f style='display:grid;height:80px;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:0+30 | y 1:80+10"},
      {"g18 3: grid: forced, at the top",
          "<div id=f style='display:grid;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "f 0:0+80 | a 0:50+30 | y 0:80+10"},
      {"g18 4: grid: two rows",
          "<div id=x style='height:20px;'></div><div id=f style='display:grid;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;width:50px;'></div><div id=b style='" M "height:30px;width:50px;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:20+30 | b 1:50+30 | y 1:80+10"},
      {"g18 5: grid: the first item's child is forced",
          "<div id=x style='height:20px;'></div><div id=f style='display:grid;height:80px;align-content:end;justify-content:end;'><div id=a><div id=c style='height:30px;break-before:column;'></div></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:50+30 | c 1:50+30 | y 1:80+10"},
      {"g18 6: flex row that wraps: forced",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:50+30 | y 1:80+10"},
      {"g18 7: flex row that wraps: forced, no space",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;height:80px;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:0+30 | y 1:80+10"},
      {"g18 8: flex row that wraps: forced, at the top",
          "<div id=f style='display:flex;flex-wrap:wrap;width:50px;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "f 0:0+80 | a 0:50+30 | y 0:80+10"},
      {"g18 9: flex row that wraps: two rows",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;width:50px;'></div><div id=b style='" M "height:30px;width:50px;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:20+30 | b 1:50+30 | y 1:80+10"},
      {"g18 10: flex row that wraps: the first item's child is forced",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:50px;height:80px;align-content:end;justify-content:end;'><div id=a><div id=c style='height:30px;break-before:column;'></div></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:50+30 | c 1:50+30 | y 1:80+10"},
      {"g18 11: flex column: forced",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:50+30 | y 1:80+10"},
      {"g18 12: flex column: forced, no space",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;height:80px;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:0+30 | y 1:80+10"},
      {"g18 13: flex column: forced, at the top",
          "<div id=f style='display:flex;flex-direction:column;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;'></div></div><div id=y style='height:10px;'></div>",
          "f 0:0+80 | a 0:50+30 | y 0:80+10"},
      {"g18 14: flex column: two rows",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;height:80px;align-content:end;justify-content:end;'><div id=a style='" M "height:30px;break-before:column;width:50px;'></div><div id=b style='" M "height:30px;width:50px;'></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:20+30 | b 1:50+30 | y 1:80+10"},
      {"g18 15: flex column: the first item's child is forced",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;height:80px;align-content:end;justify-content:end;'><div id=a><div id=c style='height:30px;break-before:column;'></div></div></div><div id=y style='height:10px;'></div>",
          "x 0:0+20 | f 1:0+80 | a 1:50+30 | c 1:50+30 | y 1:80+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A start padding with no room moves its container, a grid too, where Chromium divides it: the break before the container is allowed, and none is
// after the padding (CSS Fragmentation 3, 4.1). One longer than a whole column overflows it, or is divided in a grid (Chromium). Before an end padding a
// fragment fills its column: "its content box extends to fill any remaining fragmentainer extent" (5.3), which Chromium does not do there.
TEST(GridBreak, PaddingWithNoRoom) {
  const Case rows[] = {
      {"g19 1: grid: padding 20",
          "<div id=x style='height:90px;'></div><div id=f style='display:grid;padding-top:20px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+80 | a 1:20+80 | b 2:0+80"},
      {"g19 2: grid: padding 10",
          "<div id=x style='height:90px;'></div><div id=f style='display:grid;padding-top:10px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 0:90+10 1:0+100 2:0+60 | a 1:0+80 | b 1:80+20 2:0+60"},
      {"g19 3: grid: padding 5",
          "<div id=x style='height:90px;'></div><div id=f style='display:grid;padding-top:5px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 0:90+10 1:0+100 2:0+55 | a 0:95+5 1:0+75 | b 1:75+25 2:0+55"},
      {"g19 4: grid: padding 20, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='display:grid;padding-top:20px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+50 | a 1:20+30"},
      {"g19 5: grid: padding 120, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='display:grid;padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+50 | a 2:20+30"},
      {"g19 6: grid: border 20",
          "<div id=x style='height:90px;'></div><div id=f style='display:grid;border-top:20px solid;'><div id=a style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 | a 1:20+80"},
      {"g19 7: grid: padding 120 at the top",
          "<div id=f style='display:grid;padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "f 0:0+100 1:0+50 | a 1:20+30"},
      {"g19 8: grid: 50, end padding 100",
          "<div id=f style='display:grid;padding-bottom:100px;'><div id=a style='" M "height:50px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+100 | a 0:0+50 | y 2:0+20"},
      {"g19 9: grid: 90, end padding 20",
          "<div id=f style='display:grid;padding-bottom:20px;'><div id=a style='" M "height:90px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+20 | a 0:0+90 | y 1:20+20"},
      {"g19 10: flex row that wraps: padding 20",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-top:20px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+80 | a 1:20+80 | b 2:0+80"},
      {"g19 11: flex row that wraps: padding 10",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-top:10px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+70 | a 1:10+80 | b 1:90+10 2:0+70"},
      {"g19 12: flex row that wraps: padding 5",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-top:5px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 0:90+10 1:0+100 2:0+55 | a 0:95+5 1:0+75 | b 1:75+25 2:0+55"},
      {"g19 13: flex row that wraps: padding 20, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-top:20px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+50 | a 1:20+30"},
      {"g19 14: flex row that wraps: padding 120, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+120 2:0+30 | a 2:0+30"},
      {"g19 15: flex row that wraps: border 20",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-wrap:wrap;width:20px;border-top:20px solid;'><div id=a style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 | a 1:20+80"},
      {"g19 16: flex row that wraps: padding 120 at the top",
          "<div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "f 0:0+120 1:0+30 | a 1:0+30"},
      {"g19 17: flex row that wraps: 50, end padding 100",
          "<div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-bottom:100px;'><div id=a style='" M "height:50px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+100 | a 0:0+50 | y 2:0+20"},
      {"g19 18: flex row that wraps: 90, end padding 20",
          "<div id=f style='display:flex;flex-wrap:wrap;width:20px;padding-bottom:20px;'><div id=a style='" M "height:90px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+20 | a 0:0+90 | y 1:20+20"},
      {"g19 19: flex column: padding 20",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:20px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+80 | a 1:20+80 | b 2:0+80"},
      {"g19 20: flex column: padding 10",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:10px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 0:90+10 1:0+100 2:0+60 | a 1:0+80 | b 1:80+20 2:0+60"},
      {"g19 21: flex column: padding 5",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:5px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 0:90+10 1:0+100 2:0+55 | a 0:95+5 1:0+75 | b 1:75+25 2:0+55"},
      {"g19 22: flex column: padding 20, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:20px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+50 | a 1:20+30"},
      {"g19 23: flex column: padding 120, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+120 2:0+30 | a 2:0+30"},
      {"g19 24: flex column: border 20",
          "<div id=x style='height:90px;'></div><div id=f style='display:flex;flex-direction:column;border-top:20px solid;'><div id=a style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 | a 1:20+80"},
      {"g19 25: flex column: padding 120 at the top",
          "<div id=f style='display:flex;flex-direction:column;padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "f 0:0+120 1:0+30 | a 1:0+30"},
      {"g19 26: flex column: 50, end padding 100",
          "<div id=f style='display:flex;flex-direction:column;padding-bottom:100px;'><div id=a style='" M "height:50px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+100 | a 0:0+50 | y 2:0+20"},
      {"g19 27: flex column: 90, end padding 20",
          "<div id=f style='display:flex;flex-direction:column;padding-bottom:20px;'><div id=a style='" M "height:90px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+20 | a 0:0+90 | y 1:20+20"},
      {"g19 28: block: padding 20",
          "<div id=x style='height:90px;'></div><div id=f style='padding-top:20px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+80 | a 1:20+80 | b 2:0+80"},
      {"g19 29: block: padding 10",
          "<div id=x style='height:90px;'></div><div id=f style='padding-top:10px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 2:0+70 | a 1:10+80 | b 1:90+10 2:0+70"},
      {"g19 30: block: padding 5",
          "<div id=x style='height:90px;'></div><div id=f style='padding-top:5px;'><div id=a style='width:20px;height:80px;'></div><div id=b style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 0:90+10 1:0+100 2:0+55 | a 0:95+5 1:0+75 | b 1:75+25 2:0+55"},
      {"g19 31: block: padding 20, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='padding-top:20px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+50 | a 1:20+30"},
      {"g19 32: block: padding 120, a monolith",
          "<div id=x style='height:90px;'></div><div id=f style='padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "x 0:0+90 | f 1:0+120 2:0+30 | a 2:0+30"},
      {"g19 33: block: border 20",
          "<div id=x style='height:90px;'></div><div id=f style='border-top:20px solid;'><div id=a style='width:20px;height:80px;'></div></div>",
          "x 0:0+90 | f 1:0+100 | a 1:20+80"},
      {"g19 34: block: padding 120 at the top",
          "<div id=f style='padding-top:120px;'><div id=a style='" M "height:30px;'></div></div>",
          "f 0:0+120 1:0+30 | a 1:0+30"},
      {"g19 35: block: 50, end padding 100",
          "<div id=f style='padding-bottom:100px;'><div id=a style='" M "height:50px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+100 | a 0:0+50 | y 2:0+20"},
      {"g19 36: block: 90, end padding 20",
          "<div id=f style='padding-bottom:20px;'><div id=a style='" M "height:90px;'></div></div><div id=y style='height:20px;'></div>",
          "f 0:0+100 1:0+20 | a 0:0+90 | y 1:20+20"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Where an item is over a gap that a break takes, the next row is longer by what the gap had past the break. As Chromium, but for the end of
// the item, which is that of its rows (4, 6, 16).
TEST(GridBreak, AGapThatAnItemIsOver) {
  const Case rows[] = {
      {"g5 1: rows of 40px given",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'></div><div id=b style='grid-area:2/1;'></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:0+50 | s 0:50+50 1:0+50 | e 1:50+10"},
      {"g5 2: one that ends before the gap",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;align-self:start'><div style='height:10px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:0+50 | s 0:50+10 | e 1:50+10"},
      {"g5 3: one that begins after it",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:2/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 0:50+40 | b 1:0+40 | c 1:60+40 | s 1:0+100 | e 2:0+10"},
      {"g5 4: over three rows",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 3;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+40 | a 0:50+40 | b 1:0+50 | c 2:0+40 | s 0:50+50 1:0+100 2:0+40 | e 2:40+10"},
      {"g5 5: space-between in 160",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;height:160px;align-content:space-between'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+10 | a 0:50+40 | b 1:0+100 2:0+10 | s 0:50+50 1:0+100 2:0+10 | e 2:10+10"},
      {"g5 6: a forced break",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:20px;" M "'></div></div><div id=b style='grid-area:2/1;break-before:column'><div style='height:20px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+20 | a 0:10+20 | b 1:0+20 | s 0:10+90 1:0+20 | e 1:20+10"},
      {"g5 7: a gap past the end",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:30px'><div id=a style='grid-area:1/1;'><div style='height:45px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:45px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | a 0:50+45 | b 1:0+70 | s 0:50+50 1:0+70 | e 1:70+10"},
      {"g5 8: a gap across the end",
          "<div style='height:45px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:45+55 1:0+45 | a 0:45+40 | b 1:0+45 | s 0:45+55 1:0+45 | e 1:45+10"},
      {"g5 9: a subgrid, one beside it",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid'><div id=a><div style='height:40px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=x style='grid-area:2/2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | s 0:50+50 1:0+40 | a 0:50+40 | b 1:0+40 | x 1:0+50 | e 1:50+10"},
      {"g5 10: two boxes of 40 in it",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'><div id=p style='height:40px;" M "'></div><div id=q style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:0+50 | s 0:50+50 1:0+50 | p 0:50+40 | q 1:0+40 | e 1:50+10"},
      {"g5 11: centered after the gap",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-rows:40px 40px;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;align-self:center'><div style='height:20px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:10+20 | s 0:50+50 1:0+50 | e 1:50+10"},
      {"g5 12: no item is over it",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 0:50+40 | b 1:0+40 | c 1:60+40 | e 2:0+10"},
      {"g5 13: height 100",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px;height:100px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | a 0:50+40 | b 1:0+50 | s 0:50+50 1:0+50 | e 1:50+10"},
      {"g5 14: two gaps at two breaks",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:80px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:80px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:80px;" M "'></div></div><div id=s style='grid-area:1/2/span 3;'></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+100 3:0+80 | a 1:0+80 | b 2:0+80 | c 3:0+80 | s 1:0+100 2:0+100 3:0+80 | e 3:80+10"},
      {"g5 15: row 2 breaks",
          "<div style='height:50px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div style='height:40px;" M "'></div></div><div id=b style='grid-area:2/1;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | a 0:50+40 | b 1:0+100 2:0+30 | s 0:50+50 1:0+100 2:0+30 | e 2:30+10"},
      {"g5 16: over rows that a break makes longer",
          "<div style='height:10px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'><div id=p style='height:30px;" M "'></div><div id=q style='height:70px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:40px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+100 2:0+40 | a 0:10+90 1:0+70 | p 0:10+30 | q 1:0+70 | b 2:0+40 | s 0:10+90 1:0+100 2:0+40 | e 2:40+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A subgrid's row takes what is left of a gap for an item of the subgrid itself alone, where the row of its parent does for any, the subgrid
// too; and the rows after such a one stay with their own grid. As Chromium, but for the end of an item over several rows, which is that of its
// rows (g8 3, 13; g11 4), and that nothing is laid over what a break makes longer in it (g12); Firefox has no row take any.
TEST(GridBreak, AGapInRowsThatASubgridShares) {
  const Case rows[] = {
      {"g8 1: 4 rows of 90, gap 20, all of them",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div><div id=r></div><div id=w></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20 | s 0:0+100 1:0+100 2:0+100 3:0+90 | p 0:0+90 | q 1:0+90 | r 2:0+90 | w 3:0+90"},
      {"g8 3: the same, one item over all",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 4'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20"},
      {"g8 4: the same, an item over all beside them",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=s style='grid-area:1/2/span 4'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20 | p 0:0+90 | q 1:0+100 | r 2:0+100 3:0+10 | w 3:30+70 4:0+20 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20"},
      {"g8 5: 90 and three of 50, gap 20",
          "<div id=f style='display:grid;grid-template-rows:90px repeat(3,50px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div><div id=r></div><div id=w></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 | s 0:0+100 1:0+100 2:0+90 | p 0:0+90 | q 1:0+50 | r 1:70+30 2:0+20 | w 2:40+50"},
      {"g8 7: a gap that begins at the end",
          "<div style='height:20px;'></div><div id=f style='display:grid;grid-template-rows:repeat(3,80px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div><div id=r></div></div></div>",
          "f 0:20+80 1:0+100 2:0+100 | s 0:20+80 1:0+100 2:0+80 | p 0:20+80 | q 1:0+80 | r 2:0+80"},
      {"g8 8: a gap across the end, empty subgrid",
          "<div style='height:5px;'></div><div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'></div></div>",
          "f 0:5+95 1:0+100 2:0+100 3:0+15 | s 0:5+95 1:0+100 2:0+90"},
      {"g8 9: an own gap of 0",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;row-gap:0;'><div id=p></div><div id=q></div><div id=r></div><div id=w></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20 | p 0:0+100 | q 1:0+100 2:0+10 | r 2:10+90 3:0+20 | w 3:20+80 4:0+20"},
      {"g8 10: an own gap of 40",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;row-gap:40px;'><div id=p></div><div id=q></div><div id=r></div><div id=w></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+20 | s 0:0+100 1:0+100 2:0+100 3:0+80 | p 0:0+80 | q 1:0+70 | r 2:0+70 | w 3:0+80"},
      {"g8 11: padding 10 of the subgrid",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;padding:10px 0;'><div id=p></div><div id=q></div><div id=r></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+90 | p 0:10+80 | q 1:0+90 | r 2:0+80"},
      {"g8 12: a subgrid in it",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=u style='grid-row:2/span 2;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+100 | u 1:0+100 2:0+90 | p 1:0+90 | q 2:0+90"},
      {"g8 13: rows of 90 and an item over two in it",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q style='grid-row:2/span 2;'></div><div id=r style='display:none'></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+100 | p 0:0+90 | q 1:0+100 2:0+100 | r "},
      {"g8 14: an item beside, over the gap",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div></div><div id=c style='grid-area:1/2/span 2'></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+90 | p 0:0+90 | q 1:0+90 | c 0:0+100 1:0+100"},
      {"g8 15: content instead of rows",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:90px;" M "'></div></div></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+90 | p 0:0+90 | q 1:0+90"},
      {"g9 1: one over both rows in it",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+100 | p 0:0+90 | q 1:0+100 | v 0:0+100 1:0+100"},
      {"g9 2: the same, one beside the subgrid",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div><div id=c style='grid-area:1/2/span 2'></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+100 | p 0:0+90 | q 1:0+100 | v 0:0+100 1:0+100 | c 0:0+100 1:0+100"},
      {"g9 3: over the first gap of two",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+90 | p 0:0+90 | q 1:0+100 | r 2:0+90 | v 0:0+100 1:0+100"},
      {"g9 4: over the second gap of two",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=v style='grid-area:2/2/span 2;'></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+100 | p 0:0+90 | q 1:0+90 | r 2:0+100 | v 1:0+100 2:0+100"},
      {"g9 5: over both gaps",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=v style='grid-area:1/2/span 3;'></div></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+100 3:0+10 | p 0:0+90 | q 1:0+100 | r 2:0+100 3:0+10 | v 0:0+100 1:0+100 2:0+100 3:0+10"},
      {"g9 12: padding 10, one over it",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;padding:10px 0;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+100 | p 0:10+80 | q 1:0+90 | v 0:10+90 1:0+90"},
      {"g9 13: an own gap of 40, one over it",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;row-gap:40px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+100 | p 0:0+80 | q 1:0+100 | v 0:0+100 1:0+100"},
      {"g9 14: an own gap of 0, one over it",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;row-gap:0;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div></div>",
          "f 0:0+100 1:0+100 | s 0:0+100 1:0+100 | p 0:0+100 | q 1:0+100 | v 0:0+100 1:0+100"},
      {"g10 26: a subgrid of one row over a gap beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'></div><div id=s style='grid-area:2/1;display:grid;grid-template-rows:subgrid;'><div id=p></div></div><div id=c style='grid-area:1/2/span 2'></div></div>",
          "f 0:0+100 1:0+100 | a 0:0+90 | s 1:0+90 | p 1:0+90 | c 0:0+100 1:0+100"},
      {"g10 27: a subgrid of one row alone",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=a style='grid-area:1/1;'></div><div id=s style='grid-area:2/1;display:grid;grid-template-rows:subgrid;'><div id=p></div></div></div>",
          "f 0:0+100 1:0+90 | a 0:0+90 | s 1:0+90 | p 1:0+90"},
      {"g12 1: three boxes of 60 in the last row",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:90px;" M "'></div></div><div id=r><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+60 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+60 | p 0:0+90 | q 1:0+90 | r 2:0+100 3:0+100 4:0+60 | e 4:60+10"},
      {"g12 2: the same, and a row after it",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:90px;" M "'></div></div><div id=r><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div></div><div id=w><div style='height:30px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 5:0+30 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 5:0+30 | p 0:0+90 | q 1:0+90 | r 2:0+100 3:0+100 4:0+60 | w 5:0+30 | e 5:30+10"},
      {"g12 3: the same, an item beside",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:90px;" M "'></div></div><div id=r><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div></div></div><div id=c style='grid-area:3/2;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+60 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+60 | p 0:0+90 | q 1:0+90 | r 2:0+100 3:0+100 4:0+60 | c 2:0+100 3:0+100 4:0+60 | e 4:60+10"},
      {"g12 4: text in the last row",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:90px;" M "'></div></div><div id=r style='orphans:3;widows:3'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 | s 0:0+100 1:0+100 2:0+100 3:0+80 | p 0:0+90 | q 1:0+90 | r 2:0+100 3:0+80 | e 4:0+10"},
      {"g12 5: a row of the parent after it",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:90px;" M "'></div></div><div id=r><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div><div style='height:60px;" M "'></div></div></div><div id=x style='grid-area:4/1;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 5:0+30 | s 0:0+100 1:0+100 2:0+100 3:0+100 4:0+60 | p 0:0+90 | q 1:0+90 | r 2:0+100 3:0+100 4:0+60 | x 5:0+30 | e 5:30+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
  const Case again[] = { /* the longer row breaks again */
      {"g9 7: columns of 95, none over it",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div></div></div>",
          "f 0:0+95 1:0+95 2:0+10 | s 0:0+95 1:0+90 | p 0:0+90 | q 1:0+90"},
      {"g9 8: columns of 95, one over it",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=v style='grid-area:1/2/span 2;'></div></div></div>",
          "f 0:0+95 1:0+95 2:0+10 | s 0:0+95 1:0+95 2:0+10 | p 0:0+90 | q 1:0+95 2:0+10 | v 0:0+95 1:0+95 2:0+10"},
      {"g9 9: columns of 95, one beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(2,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div></div><div id=c style='grid-area:1/2/span 2'></div></div>",
          "f 0:0+95 1:0+95 2:0+10 | s 0:0+95 1:0+90 | p 0:0+90 | q 1:0+90 | c 0:0+95 1:0+95 2:0+10"},
      {"g9 10: columns of 95, three rows",
          "<div id=f style='display:grid;grid-template-rows:repeat(3,90px);grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div><div id=r></div></div></div>",
          "f 0:0+95 1:0+95 2:0+95 3:0+25 | s 0:0+95 1:0+95 2:0+90 | p 0:0+90 | q 1:0+90 | r 2:0+90"},
      {"g9 11: columns of 95, content of 60 in the second row",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:20px'><div id=s style='grid-area:1/1/span 2;display:grid;grid-template-rows:subgrid;'><div id=p><div style='height:90px;" M "'></div></div><div id=q><div style='height:60px;" M "'></div><div style='height:30px;" M "'></div></div></div></div>",
          "f 0:0+95 1:0+95 2:0+10 | s 0:0+95 1:0+90 | p 0:0+90 | q 1:0+90"},
  };
  for (const Case & k : again) {
    compare(k, 95);
  }
  const Case small[] = {
      {"g9 6: as 021: rows of 20, gap 10",
          "<div id=f style='display:grid;grid-template-rows:repeat(5,20px);grid-template-columns:30px 30px;row-gap:10px'><div id=s style='grid-area:2/1/span 3;display:grid;grid-template-rows:subgrid;grid-template-columns:20px 10px'><div id=v style='grid-area:1/2/span 3'></div><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div></div></div>",
          "f 0:0+80 1:0+60 | s 0:30+50 1:0+30 | v 0:30+50 1:0+30 | p 0:30+20 | q 0:60+20 | r 1:0+30"},
      /* Where no item begins in the row after the gap (g11 2, 4), Chromium has the next one over the gap below that. */
      {"g11 2: the same, the grid of auto height",
          "<div id=f style='display:grid;grid-template-rows:repeat(5,20px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:2/1/span 3;display:grid;grid-template-rows:subgrid;'></div><div id=v style='grid-column:1;grid-row:5;'></div></div>",
          "f 0:0+80 1:0+60 | s 0:30+50 1:0+20 | v 1:40+20"},
      {"g11 3: the subgrid with items",
          "<div id=f style='display:grid;grid-template-rows:repeat(5,20px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:2/1/span 3;display:grid;grid-template-rows:subgrid;'><div id=p></div><div id=q></div><div id=r></div></div><div id=v style='grid-column:1;grid-row:5;'></div></div>",
          "f 0:0+80 1:0+60 | s 0:30+50 1:0+20 | p 0:30+20 | q 0:60+20 | r 1:0+20 | v 1:40+20"},
      {"g11 4: a plain item over the rows",
          "<div id=f style='display:grid;grid-template-rows:repeat(5,20px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:2/1/span 3'></div><div id=v style='grid-column:1;grid-row:5;'></div></div>",
          "f 0:0+80 1:0+60 | s 0:30+50 1:0+30 | v 1:40+20"},
      {"g11 5: an item in row 4 beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(5,20px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:2/1/span 3;display:grid;grid-template-rows:subgrid;'></div><div id=w style='grid-area:4/2'></div><div id=v style='grid-column:1;grid-row:5;'></div></div>",
          "f 0:0+80 1:0+60 | s 0:30+50 1:0+20 | w 1:0+30 | v 1:40+20"},
      {"g11 6: an item in every row beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(5,20px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:2/1/span 3;display:grid;grid-template-rows:subgrid;'></div><div id=a style='grid-area:1/2;'></div><div id=b style='grid-area:2/2;'></div><div id=c style='grid-area:3/2;'></div><div id=d style='grid-area:4/2;'></div><div id=v style='grid-column:1;grid-row:5;'></div></div>",
          "f 0:0+80 1:0+60 | s 0:30+50 1:0+20 | a 0:0+20 | b 0:30+20 | c 0:60+20 | d 1:0+30 | v 1:40+20"},
  };
  for (const Case & k : small) {
    compare(k, 80);
  }
}

// The own gap of a subgrid, wider or narrower than its parent's, over several breaks. As Chromium.
TEST(GridBreak, AnOwnGapOfASubgridOverSeveralBreaks) {
  const Case rows[] = {
      {"g13 1: six of 40, gap 10, own 20",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+85 | p 0:0+35 | q 0:55+30 | r 1:0+30 | w 1:50+30 | y 2:0+30 | v 2:50+35 | x 3:0+10"},
      {"g13 2: four of 90, gap 10, own 20",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div></div><div id=x style='grid-row:5;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+10 | s 0:0+100 1:0+100 2:0+100 3:0+85 | p 0:0+85 | q 1:0+80 | r 2:0+80 | w 3:0+85 | x 4:0+10"},
      {"g13 3: 90 40 40 40 90, gap 10, own 20",
          "<div id=f style='display:grid;grid-template-rows:90px 40px 40px 40px 90px;grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 5;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div></div><div id=x style='grid-row:6;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+60 | s 0:0+100 1:0+100 2:0+100 3:0+35 | p 0:0+85 | q 1:0+30 | r 1:50+30 | w 2:0+30 | y 2:50+50 3:0+35 | x 3:50+10"},
      {"g13 4: six of 40, gap 10, own 20, one over all beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=c style='grid-area:1/2/span 6'></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+85 | p 0:0+35 | q 0:55+30 | r 1:0+30 | w 1:50+30 | y 2:0+30 | v 2:50+35 | c 0:0+100 1:0+100 2:0+90 | x 3:0+10"},
      {"g13 5: six of 40, gap 20, own 10",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:20px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+70 | s 0:0+100 1:0+100 2:0+100 3:0+40 | p 0:0+45 | q 0:55+45 1:0+5 | r 1:15+50 | w 1:75+25 2:0+25 | y 2:35+50 | v 2:95+5 3:0+40 | x 3:60+10"},
      {"g13 6: four of 90, gap 20, own 10",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:20px;'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;row-gap:10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div></div><div id=x style='grid-row:5;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+50 | s 0:0+100 1:0+100 2:0+100 3:0+95 | p 0:0+95 | q 1:0+100 | r 2:0+100 | w 3:0+95 | x 4:40+10"},
      {"g13 7: 90 40 40 40 90, gap 20, own 10",
          "<div id=f style='display:grid;grid-template-rows:90px 40px 40px 40px 90px;grid-template-columns:30px 30px;row-gap:20px;'><div id=s style='grid-area:1/1/span 5;display:grid;grid-template-rows:subgrid;row-gap:10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div></div><div id=x style='grid-row:6;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+10 | s 0:0+100 1:0+100 2:0+100 3:0+75 | p 0:0+95 | q 1:0+50 | r 1:60+40 2:0+10 | w 2:20+50 | y 2:80+20 3:0+75 | x 4:0+10"},
      {"g13 8: six of 40, gap 20, own 10, one over all beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:20px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:10px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=c style='grid-area:1/2/span 6'></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+70 | s 0:0+100 1:0+100 2:0+100 3:0+40 | p 0:0+45 | q 0:55+45 1:0+5 | r 1:15+50 | w 1:75+25 2:0+25 | y 2:35+50 | v 2:95+5 3:0+40 | c 0:0+100 1:0+100 2:0+100 3:0+40 | x 3:60+10"},
      {"g13 9: six of 40, gap 10, own 0",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:0px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+90 | p 0:0+45 | q 0:45+50 | r 0:95+5 1:0+45 | w 1:45+50 | y 1:95+5 2:0+45 | v 2:45+45 | x 3:0+10"},
      {"g13 10: four of 90, gap 10, own 0",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;row-gap:0px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div></div><div id=x style='grid-row:5;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+10 | s 0:0+100 1:0+100 2:0+100 3:0+90 | p 0:0+95 | q 0:95+5 1:0+95 | r 1:95+5 2:0+95 | w 2:95+5 3:0+90 | x 4:0+10"},
      {"g13 11: 90 40 40 40 90, gap 10, own 0",
          "<div id=f style='display:grid;grid-template-rows:90px 40px 40px 40px 90px;grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 5;display:grid;grid-template-rows:subgrid;row-gap:0px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div></div><div id=x style='grid-row:6;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+60 | s 0:0+100 1:0+100 2:0+100 3:0+40 | p 0:0+95 | q 0:95+5 1:0+45 | r 1:45+50 | w 1:95+5 2:0+45 | y 2:45+55 3:0+40 | x 3:50+10"},
      {"g13 12: six of 40, gap 10, own 0, one over all beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:10px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:0px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=c style='grid-area:1/2/span 6'></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+90 | p 0:0+45 | q 0:45+50 | r 0:95+5 1:0+45 | w 1:45+50 | y 1:95+5 2:0+45 | v 2:45+45 | c 0:0+100 1:0+100 2:0+90 | x 3:0+10"},
      {"g13 13: six of 40, gap 0, own 20",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:0px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+50 | s 0:0+100 1:0+100 2:0+30 | p 0:0+30 | q 0:50+20 | r 0:90+10 1:0+10 | w 1:30+20 | y 1:70+20 | v 2:0+30 | x 2:40+10"},
      {"g13 14: four of 90, gap 0, own 20",
          "<div id=f style='display:grid;grid-template-rows:repeat(4,90px);grid-template-columns:30px 30px;row-gap:0px;'><div id=s style='grid-area:1/1/span 4;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div></div><div id=x style='grid-row:5;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+70 | s 0:0+100 1:0+100 2:0+100 3:0+60 | p 0:0+80 | q 1:0+70 | r 1:90+10 2:0+60 | w 2:80+20 3:0+60 | x 3:60+10"},
      {"g13 15: 90 40 40 40 90, gap 0, own 20",
          "<div id=f style='display:grid;grid-template-rows:90px 40px 40px 40px 90px;grid-template-columns:30px 30px;row-gap:0px;'><div id=s style='grid-area:1/1/span 5;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div></div><div id=x style='grid-row:6;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+10 | s 0:0+100 1:0+100 2:0+80 | p 0:0+80 | q 1:0+20 | r 1:40+20 | w 1:80+20 | y 2:0+80 | x 3:0+10"},
      {"g13 16: six of 40, gap 0, own 20, one over all beside",
          "<div id=f style='display:grid;grid-template-rows:repeat(6,40px);grid-template-columns:30px 30px;row-gap:0px;'><div id=s style='grid-area:1/1/span 6;display:grid;grid-template-rows:subgrid;row-gap:20px;'><div id=p style='grid-area:1/1;'></div><div id=q style='grid-area:2/1;'></div><div id=r style='grid-area:3/1;'></div><div id=w style='grid-area:4/1;'></div><div id=y style='grid-area:5/1;'></div><div id=v style='grid-area:6/1;'></div></div><div id=c style='grid-area:1/2/span 6'></div><div id=x style='grid-row:7;height:10px'></div></div>",
          "f 0:0+100 1:0+100 2:0+50 | s 0:0+100 1:0+100 2:0+30 | p 0:0+30 | q 0:50+20 | r 0:90+10 1:0+10 | w 1:30+20 | y 1:70+20 | v 2:0+30 | c 0:0+100 1:0+100 2:0+40 | x 2:40+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A row of a given height ends with the fragmentainer where something overflows both, and the next begins in the next one. As Chromium, but
// for a box that is itself the item (1, as Firefox), and an empty part of the item beside (4, 6), which there is none of.
TEST(GridBreak, ARowOfAGivenHeightThatIsOverfull) {
  const Case rows[] = {
      {"g6 1: 150 in a row of 110, a row after",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;'><div style='contain:size;height:150px'></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | b 1:0+100 | e 2:0+10"},
      {"g6 2: the same in an item",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;'><div id=a><div style='height:150px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | a 0:0+110 | b 1:0+100 | e 2:0+10"},
      {"g6 3: 105 in a row of 110, a row after",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;'><div id=a><div style='height:105px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+105 1:0+100 2:0+5 | a 0:0+105 1:0+5 | b 1:5+95 2:0+5 | e 2:5+10"},
      {"g6 4: 150 in a row of 110, one beside, a row after",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;grid-template-columns:30px 30px;'><div id=a><div style='height:150px;" M "'></div></div><div id=x></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | a 0:0+110 | x 0:0+100 | b 1:0+100 | e 2:0+10"},
      {"g6 5: 150 in a row of 110, 13 lines beside, a row after",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;grid-template-columns:30px 30px;'><div id=a><div style='height:150px;" M "'></div></div><div id=x>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | a 0:0+110 | x 0:0+100 1:0+0 | b 1:0+100 | e 2:0+10"},
      {"g6 6: 150 in a row of 110, 7 lines beside, a row after",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;grid-template-columns:30px 30px;'><div id=a><div style='height:150px;" M "'></div></div><div id=x>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | a 0:0+110 | x 0:0+100 | b 1:0+100 | e 2:0+10"},
      {"g6 7: 150 in a row of 160, a row after",
          "<div id=f style='display:grid;grid-template-rows:160px 100px;'><div id=a><div style='height:150px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+150 1:0+100 2:0+10 | a 0:0+150 1:0+10 | b 1:10+90 2:0+10 | e 2:10+10"},
      {"g6 8: 150 in a row of 90, a row after",
          "<div id=f style='display:grid;grid-template-rows:90px 100px;'><div id=a><div style='height:150px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 | a 0:0+90 | b 1:0+100 | e 2:0+10"},
      {"g6 9: 150 in a row of 210, a row after",
          "<div id=f style='display:grid;grid-template-rows:210px 50px;'><div id=a><div style='height:150px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+150 1:0+100 2:0+10 | a 0:0+150 1:0+60 | b 1:60+40 2:0+10 | e 2:10+10"},
      {"g6 10: 150 in a row of 110, gap 20",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;row-gap:20px'><div id=a><div style='height:150px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | a 0:0+110 | b 1:0+100 | e 2:0+10"},
      {"g6 11: 150 and 20 in a row of 110",
          "<div id=f style='display:grid;grid-template-rows:110px 100px;'><div id=a><div style='height:150px;" M "'></div><div id=q style='height:20px;" M "'></div></div><div id=b><div style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 1:0+100 | a 0:0+110 1:0+0 | q 1:0+20 | b 1:0+100 | e 2:0+10"},
      {"g6 12: 110 high, 150 in it",
          "<div id=f style='display:grid;grid-template-rows:110px;'><div id=a><div style='height:150px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+110 | a 0:0+110 | e 1:0+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// "A forced break inside a grid item effectively increases the size of its contents" (CSS Grid 2, 13), so a later row comes after it (1 to 5,
// 8, 9). Chromium has an item of that row begin beside it if a break is in that item too, and otherwise not (3, 8), and it places what comes
// after a float in the next column above that column; Firefox does not read the break. In 6, 11 and 12 what moved makes the row longer.
TEST(GridBreak, ARowAfterAForcedBreakInAnItem) {
  const Case rows[] = {
      {"g7 1: the page without floats",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:70px;break-before:column'></div></div><div id=c style='grid-area:3/2;'><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+60 | a 0:0+10 | b 0:10+90 1:0+70 | q 1:0+70 | c 1:70+30 2:0+60 | p 1:70+12 | r 2:0+60 | e 2:60+10"},
      {"g7 2: the page",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:70px;break-before:column'></div></div><div id=c style='grid-area:3/2;'><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 2:0+82 | a 0:0+10 | b 0:10+90 1:40+60 2:0+10 | q 1:40+60 2:0+10 | c 2:10+72 | p 2:10+12 | r 2:22+60 | e 2:82+10"},
      {"g7 3: c of 20",
          "<div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:70px;break-before:column'></div></div><div id=c style='grid-area:3/2;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+90 | a 0:0+10 | b 0:10+90 1:0+70 | q 1:0+70 | c 1:70+20 | e 1:90+10"},
      {"g7 4: c of 20, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:70px;break-before:column'></div></div><div id=c style='grid-area:3/2;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 2:0+30 | a 0:0+10 | b 0:10+90 1:40+60 2:0+10 | q 1:40+60 2:0+10 | c 2:10+20 | e 2:30+10"},
      {"g7 5: c of 12 lines, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:70px;break-before:column'></div></div><div id=c style='grid-area:3/2;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 2:0+100 3:0+30 | a 0:0+10 | b 0:10+90 1:40+60 2:0+10 | q 1:40+60 2:0+10 | c 2:10+90 3:0+30 | e 3:30+10"},
      {"g7 6: no break in b, 75 high, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:75px;'></div></div><div id=c style='grid-area:3/2;'><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 | a 0:0+10 | b 0:10+75 | c 0:85+15 1:40+60 | p 0:85+12 | r 1:40+60 | e 2:0+10"},
      {"g7 7: no break in b, 95 high, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:95px;'></div></div><div id=c style='grid-area:3/2;'><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 2:0+60 | a 0:0+10 | b 0:10+90 1:40+5 | c 1:45+55 2:0+60 | p 1:45+12 | r 2:0+60 | e 2:60+10"},
      {"g7 8: b of 5 and 10, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:10px;break-before:column'></div></div><div id=c style='grid-area:3/2;'><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 2:0+60 | a 0:0+10 | b 0:10+90 1:40+10 | q 1:40+10 | c 1:50+50 2:0+60 | p 1:50+12 | r 2:0+60 | e 2:60+10"},
      {"g7 9: b of 5 and 50, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;grid-template-columns:30px 30px;width:70px;'><div id=a style='grid-area:1/1;'><div style='height:10px;'></div></div><div id=b style='grid-area:2/1;'><div style='height:5px;'></div><div id=q style='height:50px;break-before:column'></div></div><div id=c style='grid-area:3/2;'><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:40+60 2:0+62 | a 0:0+10 | b 0:10+90 1:40+50 | q 1:40+50 | c 1:90+10 2:0+62 | p 1:90+10 2:0+2 | r 2:2+60 | e 2:62+10"},
      {"g7 10: one item, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div id=f style='display:grid;width:70px'><div id=a><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+72 | a 0:0+72 | p 0:0+12 | r 0:12+60 | e 0:72+10"},
      {"g7 11: one item after 80, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div style='height:80px;'></div><div id=f style='display:grid;width:70px'><div id=a><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:80+20 1:40+60 | a 0:80+20 1:40+60 | p 0:80+12 | r 1:40+60 | e 2:0+10"},
      {"g7 12: after 80, one item, a row after, floats",
          "<div style='float:right;width:1px;height:100px'></div><div style='float:right;clear:right;width:100%;height:40px;contain:size'></div><div style='height:80px;'></div><div id=f style='display:grid;width:70px'><div id=a><div id=p style='height:12px;'></div><div id=r style='height:60px;" M "'></div></div><div id=d><div style='height:10px;'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:80+20 1:40+60 2:0+10 | a 0:80+20 1:40+60 | p 0:80+12 | r 1:40+60 | d 2:0+10 | e 2:10+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A flex item that is a grid, as pages center things.
// The answers are Chromium's, but for two. An item pushed longer makes its row longer, and the next row begins after it, as in Firefox:
// Chromium has the two overlap. And its rows are aligned once, before they are broken, where Chromium stretches them again after a
// forced break in them (Firefox reads none there).
// A row of no height whose lines have no room begins the next column, and all that goes on of the grid is as high as the row. As Chromium
// (Firefox leaves the row where it is), but for the margin after a break that is forced, which css-break-3 5.2 keeps (6).
TEST(GridBreak, TheMarginsRoundWhatHasNoHeight) {
  const std::string tall = "<div id=a style='height:80px'></div>", low = "<div id=b style='height:0;border:1px solid'>X<br>X</div>";
  const std::string rows = "grid-template-rows:80px 0;margin-bottom:10px;", after = "<div id=e style='margin-top:10px;height:30px'></div>";
  const Case cases[] = {
      {"1: a block after it", grid(rows, tall + low) + after, "f 0:0+100 1:0+0 | a 0:0+80 | b 1:0+2 | e 1:0+30"},
      {"2: a margin of the grid alone", grid(rows, tall + low) + box(30, "e"), "f 0:0+100 1:0+0 | a 0:0+80 | b 1:0+2 | e 1:0+30"},
      {"3: a grid after it", grid(rows, tall + low) + "<div id=e style='display:grid;margin-top:10px;grid-template-rows:30px'></div>",
          "f 0:0+100 1:0+0 | a 0:0+80 | b 1:0+2 | e 1:0+30"},
      {"4: in a root with a margin", "<div id=r style='display:flow-root;margin-bottom:10px'>" + grid(rows, tall + low) + "</div>" + after,
          "r 0:0+100 1:0+0 | f 0:0+100 1:0+0 | a 0:0+80 | b 1:0+2 | e 1:0+30"},
      {"5: an end border has a height", grid(rows + "border-bottom:5px solid", tall + low) + after, "f 0:0+100 1:0+5 | a 0:0+80 | b 1:0+2 | e 1:15+30"},
      {"6: the row's break is forced", grid(rows, tall + "<div id=b style='height:0;break-before:column'></div>") + after,
          "f 0:0+100 1:0+0 | a 0:0+80 | b 1:0+0 | e 1:10+30"},
      {"7: some of its height is left", grid(rows + "height:110px", tall + low) + after, "f 0:0+100 1:0+10 | a 0:0+80 | b 1:0+2 | e 1:20+30"},
      {"8: a flex container keeps its margin",
          "<div id=f style='display:flex;flex-wrap:wrap;width:30px;margin-bottom:10px'><div id=a style='width:30px;height:80px'></div>"
          "<div id=b style='width:30px;height:0'>X<br>X<br>X</div></div>" + after,
          "f 0:0+100 1:0+0 | a 0:0+80 | b 1:0+0 | e 1:10+30"},
  };
  for (const Case & k : cases) {
    compare(k);
  }
}

TEST(GridBreak, AsAFlexItem) {
  const Case rows[] = {
      {"g4 1: centered, has room",
          "<div style='height:10px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a><div style='height:20px;" M "'></div></div></div><div id=b style='width:40px;'><div style='height:50px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+50 | g 0:10+50 | a 0:25+20 | b 0:10+50 | e 0:60+10"},
      {"g4 2: centered, has no room, beside a monolith of 60",
          "<div style='height:60px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a><div style='height:20px;" M "'></div></div></div><div id=b style='width:40px;'><div style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | g 1:0+60 | a 1:20+20 | b 1:0+60 | e 1:60+10"},
      {"g4 3: centered text of 3 beside text of 14",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a>X<br>X<br>X</div></div><div id=b style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | g 1:0+100 2:0+40 | a 1:55+30 | b 1:0+100 2:0+40 | e 2:40+10"},
      {"g4 4: centered text of 14 beside text of 3",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=b style='width:40px;'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | g 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 0:50+50 1:0+90 | e 1:90+10"},
      {"g4 5: centered in a height of 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;height:80px'><div id=a><div style='height:20px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | g 0:50+50 1:0+30 | a 0:80+20 | e 1:30+10"},
      {"g4 6: centered in a height of 160, text of 12",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;height:160px'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+10 | g 0:50+50 1:0+100 2:0+10 | a 0:70+30 1:0+90 | e 2:10+10"},
      {"g4 7: a column of centered grids of 40",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column'><div id=g style='display:grid;place-items:center;height:40px;flex:none'><div id=a><div style='height:20px;" M "'></div></div></div><div id=h style='display:grid;place-items:center;height:40px;flex:none'><div id=b><div style='height:20px;" M "'></div></div></div><div id=i style='display:grid;place-items:center;height:40px;flex:none'><div id=c><div style='height:20px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+80 | g 0:50+40 | a 0:60+20 | h 1:0+40 | b 1:10+20 | i 1:40+40 | c 1:50+20 | e 1:80+10"},
      {"g4 8: lines of centered grids of 40",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap'><div id=g style='display:grid;place-items:center;width:60px;height:40px'><div id=a><div style='height:20px;" M "'></div></div></div><div id=h style='display:grid;place-items:center;width:60px;height:40px'><div id=b><div style='height:20px;" M "'></div></div></div><div id=i style='display:grid;place-items:center;width:60px;height:40px'><div id=c><div style='height:20px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+80 | g 0:50+40 | a 0:60+20 | h 1:0+40 | b 1:10+20 | i 1:40+40 | c 1:50+20 | e 1:80+10"},
      {"g4 9: two rows, the second has no room",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a><div style='height:30px;" M "'></div></div><div id=c><div style='height:30px;" M "'></div></div></div><div id=b style='width:40px;'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | g 0:50+50 1:0+30 | a 0:50+30 | c 1:0+30 | b 0:50+50 1:0+30 | e 1:30+10"},
      {"g4 10: two rows, a row pushed longer",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:40px;" M "'></div></div><div id=c><div style='height:20px;" M "'></div></div></div><div id=b style='width:40px;'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | g 0:50+50 1:0+60 | a 0:50+50 1:0+40 | p 0:50+30 | q 1:0+40 | c 1:40+20 | b 0:50+50 1:0+60 | e 1:60+10"},
      {"g4 11: a row forced",
          "<div style='height:10px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a><div style='height:20px;" M "'></div></div><div id=c style='break-before:column'><div style='height:20px;" M "'></div></div></div><div id=b style='width:40px;'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+20 | g 0:10+90 1:0+20 | a 0:10+20 | c 1:0+20 | b 0:10+90 1:0+20 | e 1:20+10"},
      {"g4 12: a row avoided, a point before it",
          "<div style='height:10px;'></div><div id=f style='display:flex;'><div id=g style='display:grid;place-items:center;width:40px;'><div id=a><div style='height:30px;" M "'></div></div><div id=c><div style='height:30px;" M "'></div></div><div id=d style='break-before:avoid'><div style='height:40px;" M "'></div></div></div><div id=b style='width:40px;'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:10+90 1:0+70 | g 0:10+90 1:0+70 | a 0:10+30 | c 1:0+30 | d 1:30+40 | b 0:10+90 1:0+70 | e 1:70+10"},
      {"g4 13: inline-grid in a line",
          "<div style='height:90px;'></div><div id=f>X <div id=g style='display:inline-grid;place-items:center;width:40px;height:30px'><div id=a>X</div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | g 1:0+30 | a 1:10+10 | e 1:30+10"},
      {"g4 14: a centering flex item that fills a page part",
          "<div style='height:0px;'></div><div id=f style='display:flex;height:150px'><div id=g style='display:grid;place-items:center;flex:1'><div id=a>X<br>X<br>X<br>X</div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+50 | g 0:0+100 1:0+50 | a 0:55+40 | e 1:50+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// As Chromium, but for 20, a break forced in a subgrid: see above.
TEST(GridBreak, OnPages) {
  const Case rows[] = {
      {"p1 1: rows 160 160 160",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:160px 160px 160px;'><div id=a></div><div id=b></div><div id=c></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+280 | a 0:200+160 | b 0:360+40 1:0+120 | c 1:120+160 | e 1:280+10"},
      {"p1 2: the same, gap 80",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:160px 160px 160px;row-gap:80px'><div id=a></div><div id=b></div><div id=c></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+400 | a 0:200+160 | b 1:0+160 | c 1:240+160 | e 2:0+10"},
      {"p1 3: auto rows: 56 lines beside 12",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+360 | a 0:200+200 1:0+360 | b 0:200+200 1:0+360 | e 1:360+10"},
      {"p1 4: auto rows: 12 centered beside 56",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:center'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+400 2:0+160 | a 1:0+400 2:0+160 | b 1:220+120 | e 2:160+10"},
      {"p1 5: monolith 240 pushed, auto, then a row",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:120px;" M "'></div><div id=q style='height:240px;" M "'></div></div><div id=b></div><div id=c>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+320 | a 0:200+200 1:0+240 | p 0:200+120 | q 1:0+240 | b 0:200+200 1:0+240 | c 1:240+80 | e 1:320+10"},
      {"p1 6: monolith 240 pushed, row 360px, then a row",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:360px;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:120px;" M "'></div><div id=q style='height:240px;" M "'></div></div><div id=b></div><div id=c>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+240 | a 0:200+200 1:0+160 | p 0:200+120 | q 1:0+240 | b 0:200+200 1:0+160 | c 1:160+80 | e 1:240+10"},
      {"p1 7: monolith 240 pushed, 1fr, then a row",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:1fr;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:120px;" M "'></div><div id=q style='height:240px;" M "'></div></div><div id=b></div><div id=c>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+320 | a 0:200+200 1:0+240 | p 0:200+120 | q 1:0+240 | b 0:200+200 1:0+240 | c 1:240+80 | e 1:320+10"},
      {"p1 8: monoliths 120, 240 beside",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:120px;" M "'></div></div><div id=b><div style='height:240px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+240 | a 1:0+240 | b 1:0+240 | e 1:240+10"},
      {"p1 9: 56 lines over two rows of 160",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:160px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:160px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+360 | a 0:200+200 1:0+80 | b 1:80+280 | s 0:200+200 1:0+360 | e 1:360+10"},
      {"p1 10: empty over rows, gap 80",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;row-gap:80px'><div id=a style='grid-area:1/1;'><div style='height:160px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:160px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+200 | a 0:200+160 | b 1:0+200 | s 0:200+200 1:0+200 | e 1:200+10"},
      {"p1 11: monolith 280 over rows 160 160",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:160px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:160px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;'><div style='height:280px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+320 | a 1:0+160 | b 1:160+160 | s 1:0+320 | e 1:320+10"},
      {"p1 12: break-before on one of row 2",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:80px;" M "'></div></div><div id=b><div style='height:80px;" M "'></div></div><div id=c><div style='height:80px;" M "'></div></div><div id=d style='break-before:page'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+360 1:0+80 | a 0:40+80 | b 0:40+80 | c 1:0+80 | d 1:0+80 | e 1:80+10"},
      {"p1 13: break-after on one of row 1",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='break-after:page'><div style='height:80px;" M "'></div></div><div id=b><div style='height:80px;" M "'></div></div><div id=c><div style='height:80px;" M "'></div></div><div id=d><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+360 1:0+80 | a 0:40+80 | b 0:40+80 | c 1:0+80 | d 1:0+80 | e 1:80+10"},
      {"p1 14: break-before in row 1",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:80px;" M "'></div></div><div id=b style='break-before:page'><div style='height:80px;" M "'></div></div><div id=c><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+160 | a 1:0+80 | b 1:0+80 | c 1:80+80 | e 1:160+10"},
      {"p1 15: break-after in the last row",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div style='height:80px;" M "'></div></div><div id=b><div style='height:80px;" M "'></div></div><div id=c style='break-after:page'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+160 | a 0:40+80 | b 0:40+80 | c 0:120+80 | e 1:0+10"},
      {"p1 16: break-before of an item over rows 2,3",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:80px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:80px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:80px;" M "'></div></div><div id=s style='grid-area:2/2/span 2;break-before:page'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+360 1:0+160 | a 0:40+80 | b 1:0+80 | c 1:80+80 | s 1:0+160 | e 1:160+10"},
      {"p1 17: break-after of an item over rows 1,2",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='grid-area:1/1;'><div style='height:80px;" M "'></div></div><div id=b style='grid-area:2/1;'><div style='height:80px;" M "'></div></div><div id=c style='grid-area:3/1;'><div style='height:80px;" M "'></div></div><div id=s style='grid-area:1/2/span 2;break-after:page'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+360 1:0+80 | a 0:40+80 | b 0:120+80 | c 1:0+80 | s 0:40+160 | e 1:80+10"},
      {"p1 18: forced break and a gap",
          "<div style='height:40px;'></div><div id=f style='display:grid;row-gap:80px'><div id=a><div style='height:80px;" M "'></div></div><div id=b style='break-before:page'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+360 1:0+80 | a 0:40+80 | b 1:0+80 | e 1:80+10"},
      {"p1 19: a forced break in an item",
          "<div style='height:40px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a><div id=p style='height:80px;" M "'></div><div id=q style='height:80px;break-before:page'></div></div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=c><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+360 1:0+160 | a 0:40+360 1:0+80 | p 0:40+80 | q 1:0+80 | b 0:40+360 1:0+80 | c 1:80+80 | e 1:160+10"},
      {"p1 20: forced break in a subgrid",
          "<div style='height:40px;'></div><div id=f style='display:grid;'><div id=s style='display:grid;grid-row:span 3;grid-template-rows:subgrid'><div id=a><div style='height:80px;" M "'></div></div><div id=b style='break-before:page'><div style='height:80px;" M "'></div></div><div id=c><div style='height:80px;" M "'></div></div></div><div id=x style='grid-area:2/2;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+240 1:0+0 | s 0:40+240 1:0+0 | a 0:40+80 | b 1:0+80 | c 1:80+80 | x 0:120+80 | e 0:280+10"},
      {"p1 21: padding 12, border 20, clone, break between rows",
          "<div style='height:200px;'></div><div id=f style='display:grid;border:20px solid;padding:12px;box-decoration-break:clone'><div id=a><div style='height:120px;" M "'></div></div><div id=b><div style='height:120px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+184 | a 0:232+120 | b 1:32+120 | e 1:184+10"},
      {"p1 22: height 1000, 100%",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:100%;height:1000px'><div id=a></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+400 2:0+400 | a 0:200+200 1:0+400 2:0+400 | e 3:0+10"},
      {"p1 23: height 800, center, 160",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:160px;height:800px;align-content:center'><div id=a></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+400 2:0+200 | a 1:120+160 | e 2:200+10"},
      {"p1 24: height 800, space-between",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-rows:160px 160px;height:800px;align-content:space-between'><div id=a></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+400 2:0+200 | a 0:200+160 | b 1:0+160 | e 2:200+10"},
      {"p1 25: avoid between rows",
          "<div style='height:80px;'></div><div id=f style='display:grid;'><div id=a><div style='height:120px;" M "'></div></div><div id=b><div style='height:120px;" M "'></div></div><div id=c style='break-before:avoid'><div style='height:120px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:80+320 1:0+240 | a 0:80+120 | b 1:0+120 | c 1:120+120 | e 1:240+10"},
      {"p1 26: avoid in one item",
          "<div style='height:200px;'></div><div id=f style='display:grid;grid-template-columns:30px 30px;'><div id=a style='break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+400 2:0+160 | a 1:0+400 2:0+160 | b 1:0+400 2:0+160 | e 2:160+10"},
      {"p1 27: item margins 40 at the break",
          "<div style='height:200px;'></div><div id=f style='display:grid;margin:0'><div id=a style='margin-bottom:40px'><div style='height:120px;" M "'></div></div><div id=b style='margin-top:40px'><div style='height:120px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+160 | a 0:200+120 | b 1:40+120 | e 1:160+10"},
  };
  for (const Case & k : rows) {
    compare(k, 400, GLAY_FRAGMENTATION_PAGE);
  }
}

// What no page of the probes has.
TEST(GridBreak, OverSeveralRows) {
  const std::string two = "grid-template-columns:30px 30px;", m = M;
  const Case rows[] = {
      {"rows that grow take it with them", box(50) + grid(two, "<div id=a style='grid-area:1/1'>" + box(30, "", m) + box(60, "", m) + "</div>" + box(20, "b", "grid-area:2/1") + "<div id=s style='grid-area:1/2/span 2'></div>") + box(10, "e"),
          "f 0:50+50 1:0+80 | a 0:50+50 1:0+60 | b 1:60+20 | s 0:50+50 1:0+80 | e 1:80+10"},
      {"over three fragmentainers", grid(two, times("", 0) + box(80, "a", "grid-area:1/1;" + m) + box(80, "b", "grid-area:2/1;" + m) + box(80, "c", "grid-area:3/1;" + m) + "<div id=s style='grid-area:1/2/span 3'></div>") + box(10, "e"),
          "f 0:0+100 1:0+100 2:0+80 | a 0:0+80 | b 1:0+80 | c 2:0+80 | s 0:0+100 1:0+100 2:0+80 | e 2:80+10"},
      {"its text is longer than its rows", grid(two + "grid-template-rows:60px 60px", "<div id=a></div><div id=s style='grid-area:1/2/span 2'>" + times("X<br>", 25) + "</div><div id=b style='grid-area:2/1'></div>") + box(10, "e"),
          "f 0:0+100 1:0+20 2:0+0 | a 0:0+60 | b 0:60+40 1:0+20 | s 0:0+100 1:0+20 2:0+0 | e 1:20+10"},
      {"it ends before its rows do", grid(two, box(80, "a", "grid-area:1/1;" + m) + box(80, "b", "grid-area:2/1;" + m) + "<div id=s style='grid-area:1/2/span 2;align-self:start'>X</div>") + box(10, "e"),
          "f 0:0+100 1:0+80 | a 0:0+80 | b 1:0+80 | s 0:0+10 | e 1:80+10"},
      {"two of them, in the order of the document", grid(two, box(80, "a", "grid-area:1/1;" + m) + box(80, "b", "grid-area:2/1;" + m) + "<div id=s style='grid-area:1/2/span 2'></div><div id=u style='grid-area:1/1/span 2'></div>") + box(10, "e"),
          "f 0:0+100 1:0+80 | a 0:0+80 | b 1:0+80 | s 0:0+100 1:0+80 | u 0:0+100 1:0+80 | e 1:80+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A row that a grid and its subgrid share has one break, whichever of them has the item that breaks or grows, and also one that
// an item of the grid forces.
TEST(GridBreak, SharedRows) {
  const std::string two = "grid-template-columns:30px 30px;", m = M, sub = "display:grid;grid-template-rows:subgrid;";
  const std::string grows = box(30, "", m) + box(60, "", m), small = box(10, "", m);
  auto s = [&](const std::string & area, const std::string & in, const std::string & id = "s") { return "<div id=" + id + " style='" + sub + "grid-area:" + area + "'>" + in + "</div>"; };
  const Case rows[] = {
      {"an item of the grid makes it longer", box(50) + grid(two, s("1/1/span 2", "<div id=a>X</div><div id=b>X</div>") + "<div id=x style='grid-area:1/2'>" + grows + "</div>") + box(10, "e"),
          "f 0:50+50 1:0+70 | s 0:50+50 1:0+70 | x 0:50+50 1:0+60 | a 0:50+50 1:0+60 | b 1:60+10 | e 1:70+10"},
      {"an item of the subgrid does", box(50) + grid(two, s("1/1/span 2", "<div id=a>" + grows + "</div><div id=b>X</div>") + "<div id=x style='grid-area:2/2'></div>") + box(10, "e"),
          "f 0:50+50 1:0+70 | s 0:50+50 1:0+70 | x 1:60+10 | a 0:50+50 1:0+60 | b 1:60+10 | e 1:70+10"},
      {"one of a subgrid in it does", box(50) + grid(two, s("1/1/span 2", s("1/1/span 2", "<div id=a>" + grows + "</div><div id=b>X</div>", "u")) + "<div id=x style='grid-area:2/2'></div>") + box(10, "e"),
          "f 0:50+50 1:0+70 | s 0:50+50 1:0+70 | u 0:50+50 1:0+70 | x 1:60+10 | a 0:50+50 1:0+60 | b 1:60+10 | e 1:70+10"},
      {"one of another subgrid does", box(50) + grid(two, s("1/1/span 2", "<div id=a>" + grows + "</div><div id=b>X</div>") + s("1/2/span 2", "<div id=x>X</div><div id=y>X</div>", "u")) + box(10, "e"),
          "f 0:50+50 1:0+70 | s 0:50+50 1:0+70 | u 0:50+50 1:0+70 | x 0:50+50 1:0+60 | y 1:60+10 | a 0:50+50 1:0+60 | b 1:60+10 | e 1:70+10"},
      {"an item of the grid forces a break", box(10) + grid(two, s("1/1/span 3", box(20, "a", m) + box(20, "b", m) + box(20, "c", m)) + box(20, "x", "grid-area:2/2;break-before:column;" + m)) + box(10, "e"),
          "f 0:10+90 1:0+40 | s 0:10+90 1:0+40 | a 0:10+20 | b 1:0+20 | c 1:20+20 | x 1:0+20 | e 1:40+10"},
      {"an item of the grid has no room", box(50) + grid(two, s("1/1/span 2", box(20, "a", m) + box(20, "b", m)) + box(40, "x", "grid-area:2/2;" + m)) + box(10, "e"),
          "f 0:50+50 1:0+40 | s 0:50+50 1:0+40 | a 0:50+20 | b 1:0+20 | x 1:0+40 | e 1:40+10"},
      {"an item of the subgrid has none", box(50) + grid(two, s("1/1/span 2", box(20, "a", m) + box(40, "b", m)) + box(20, "x", "grid-area:2/2;" + m)) + box(10, "e"),
          "f 0:50+50 1:0+40 | s 0:50+50 1:0+40 | a 0:50+20 | b 1:0+40 | x 1:0+20 | e 1:40+10"},
      {"a subgrid of one row", box(50) + grid(two, s("1/1", "<div id=a>" + grows + "</div>") + "<div id=x style='grid-area:1/2'>X</div><div id=b style='grid-area:2/1'>X</div>") + box(10, "e"),
          "f 0:50+50 1:0+70 | s 0:50+50 1:0+60 | a 0:50+50 1:0+60 | x 0:50+50 1:0+60 | b 1:60+10 | e 1:70+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// How many lines of text and boxes that no break divides there are.
size_t held(const Broken & b) {
  size_t n = 0;
  for (GLAY_LayoutResult * piece : b.pieces) {
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(piece)};
    while (!todo.empty()) {
      const GLAY_Fragment * g = todo.back();
      todo.pop_back();
      n += !glay_fragment_box(g) || !glay_fragment_child_count(g) ? !glay_fragment_box(g) : 0;
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back(glay_fragment_child(g, k));
      }
    }
  }
  return n;
}

// Whatever the container and the fragmentainers are, there is an end, and no text is lost or laid out twice.
// Where every fragment of every fragmentainer is.
std::string all_of(const Broken & b) {
  std::string out;
  for (const GLAY_LayoutResult * piece : b.pieces) {
    std::vector<std::pair<const GLAY_Fragment *, int64_t>> todo{{glay_layout_result_fragment(piece), 0}};
    while (!todo.empty()) {
      const auto [g, y] = todo.back();
      todo.pop_back();
      const GLAY_LogicalSize size = glay_fragment_size(g);
      out += std::to_string(y) + "+" + std::to_string(glay_unit_to_raw(size.block_size)) + "x" + std::to_string(glay_unit_to_raw(size.inline_size)) + " ";
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back({glay_fragment_child(g, k), y + glay_unit_to_raw(glay_fragment_child_offset(g, k).block_offset)});
      }
    }
    out += "| ";
  }
  return out;
}

std::string random_grid(std::mt19937 & rng, int depth, bool shares = false) {
  auto pick = [&](std::initializer_list<const char *> of) { return std::string(of.begin()[rng() % of.size()]); };
  const std::string style = pick({"", "grid-template-columns:30px 30px;", "grid-template-columns:30px 30px;", "grid-template-columns:1fr 1fr 1fr;"}) +
      pick({"", "", "grid-template-rows:40px;", "grid-auto-rows:30px;", "grid-template-rows:1fr 2fr;", "grid-template-rows:minmax(20px,auto) 60px;", "grid-template-rows:repeat(auto-fit,25px);"}) +
      pick({"", "gap:7px;"}) + pick({"", "", "height:230px;", "min-height:120px;", "max-height:90px;", "height:40px;"}) +
      pick({"", "", "align-content:center;", "align-content:space-around;", "align-content:end;"}) +
      pick({"", "", "align-items:center;", "align-items:end;", "align-items:baseline;", "align-items:start;"}) + pick({"", "", "grid-auto-flow:dense;"}) +
      pick({"", "", "border:5px solid;", "padding:9px 0;", "border:4px solid;box-decoration-break:clone;"});
  std::string items;
  for (size_t n = 1 + rng() % 7; n--;) {
    const std::string is = pick({"", "", "", "grid-row:span 2;", "grid-row:span 3;", "grid-row:3;", "grid-area:1/1;", "grid-area:1/1/span 4;"}) +
        pick({"", "", "", "margin:6px 0;", "margin-top:auto;", "padding:5px 0;", "margin-top:-8px;"}) + pick({"", "", "", "height:60px;", "height:140px;", "min-height:0;"}) +
        pick({"", "", "", "", "break-inside:avoid;", "break-before:column;", "break-before:avoid;", "break-after:avoid;"}) +
        pick({"", "", "", "align-self:center;", "order:-1;", "box-decoration-break:clone;border:2px solid;", "margin-break:discard;"});
    items += "<div style='" + is + "'>" + (depth && rng() % 4 == 0 ? random_grid(rng, depth - 1, rng() % 2) : times("X<br>", rng() % 9) + pick({"", "", "<div style='height:35px;contain:size'></div>", "<div style='height:70px'></div>"})) + "</div>";
  }
  return "<div style='display:grid;" + style + (shares ? "grid-template-rows:subgrid;grid-row:span 3;" : "") + "'>" + items + "</div>";
}

// What a box keeps of its answers to a resume changes none of them.
TEST(GridBreak, KeptAnswersAreTheAnswers) {
  std::mt19937 rng(11);
  for (int i = 0; i < 150; i++) {
    const std::string body = box(static_cast<int>(rng() % 90)) + random_grid(rng, 2) + box(10);
    Flow kept(body, kGrid), fresh(body, kGrid);
    glay__box_tree_set_caching(glay__box_tree(kept.root), true);
    glay__box_tree_set_caching(glay__box_tree(fresh.root), false);
    ASSERT_EQ(all_of(lay(kept, high_of(37 * 64))), all_of(lay(fresh, high_of(37 * 64)))) << body;
  }
}

// From the highest edge of a fragment in the first fragmentainer to the lowest, in px.
size_t reach(const Broken & b) {
  int64_t low = 0, high = 0;
  std::vector<std::pair<const GLAY_Fragment *, int64_t>> todo{{glay_layout_result_fragment(b.pieces[0]), 0}};
  while (!todo.empty()) {
    const auto [g, y] = todo.back();
    todo.pop_back();
    low = std::min(low, y);
    high = std::max(high, y + glay_unit_to_raw(glay_fragment_size(g).block_size));
    for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
      todo.push_back({glay_fragment_child(g, k), y + glay_unit_to_raw(glay_fragment_child_offset(g, k).block_offset)});
    }
  }
  return static_cast<size_t>((high - low) / 64);
}

TEST(GridBreak, NothingIsLostOrRepeated) {
  std::mt19937 rng(7);
  size_t broken = 0;
  for (int i = 0; i < 700; i++) {
    const std::string body = box(static_cast<int>(rng() % 90)) + random_grid(rng, 2) + box(10);
    Flow f(body, kGrid);
    Rooms none;
    none.kind = GLAY_FRAGMENTATION_NONE;
    const Broken whole = lay(f, none);
    const size_t all = held(whole), high_whole = reach(whole);
    for (int high : {100, 37, 11, 1}) {
      Rooms in = high_of(high * 64);
      in.kind = high == 37 ? GLAY_FRAGMENTATION_PAGE : GLAY_FRAGMENTATION_COLUMN;
      const Broken b = lay(f, in);
      ASSERT_EQ(b.result, GLAY_OK) << b.field << " " << high << "\n" << body;
      ASSERT_TRUE(b.refused.empty()) << b.refused[0] << "\n" << body;
      ASSERT_EQ(held(b), all) << high << "\n" << body;
      ASSERT_LE(b.pieces.size(), 2 * high_whole) << high << "\n" << body;
      broken += b.pieces.size() > 1;
    }
  }
  EXPECT_GT(broken, 2500u);
}

size_t cost(const std::string & body, size_t * count = nullptr) {
  Flow f(body, kGrid);
  Counter c;
  Rooms in;
  in.allocator = &c.a;
  const Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_OK) << b.field;
  if (count) {
    *count = b.pieces.size();
  }
  return c.count;
}

// An item over several rows that goes on when they have ended, for want of room beside edges that repeat, does end.
TEST(GridBreak, AnItemThatOutlivesItsRowsEnds) {
  const std::string item = "<div style='grid-row:span 4'><div style='height:70px'></div></div>", clone = "border:4px solid;box-decoration-break:clone";
  for (const std::string & body : {box(3) + grid(clone, item), "<div style='" + clone + "'><div style='border:5px solid'>" + grid("", item) + "</div></div>",
           "<div style='" + clone + "'><div style='border:5px solid'>" + grid("height:70px", "<div style='grid-row:span 3'></div>") + "</div></div>"}) {
    Flow f(body, kGrid);
    const Broken b = lay(f, high_of(64));
    EXPECT_EQ(b.result, GLAY_OK) << b.field;
    EXPECT_LT(b.pieces.size(), 160u) << body;
  }
}

TEST(GridBreak, WorkIsLinear) {
  for (const char * over : {"", "<div style='grid-area:1/2/span 100'></div>"}) {
    auto rows = [&](size_t n) { return grid("grid-template-columns:30px 30px", over + times("<div style='grid-column:1;height:20px'></div>", n)); };
    size_t few = 0, many = 0;
    const size_t a = cost(rows(100)), b = cost(rows(200), &few), c = cost(rows(400), &many);
    EXPECT_GE(many, few * 19 / 10) << over;
    EXPECT_LT(c - b, (b - a) * 21 / 10) << over;
  }
}

// A subgrid is asked again only where a row turns out longer than it had it, so a nest of them multiplies nothing.
TEST(GridBreak, ANestOfSubgridsAddsLayouts) {
  Resumes at[3];
  std::string body = "<div>" + box(30, "", M) + box(60, "", M) + "</div>" + times("<div>X<br>X<br>X</div>", 9);
  for (int deep = 1; deep <= 12; deep++) {
    body = "<div style='display:grid;grid-template-rows:subgrid;grid-area:1/1/span 10'>" + body + "</div>";
    if (deep % 4 == 0) {
      at[deep / 4 - 1] = resumes_of(box(50) + grid("grid-template-columns:30px 30px", body + "<div style='grid-area:2/2'>" + box(20, "", M) + box(40, "", M) + "</div>"), kGrid, 100);
    }
  }
  EXPECT_LE(at[2].layouts - at[1].layouts, 2 * (at[1].layouts - at[0].layouts) + 24);
  EXPECT_LE(at[2].layouts, 400u);
  EXPECT_EQ(at[2].columns, at[0].columns);
}

// The gaps of every fragment, with how many others cross each: those between the rows that are in it, which keep their numbers. The
// whole grid has `columns` and `rows` of them.
std::string gaps_of(const std::string & body, size_t columns, size_t rows) {
  Flow f(body, kGrid);
  const Broken b = lay(f);
  std::string out;
  EXPECT_EQ(b.result, GLAY_OK) << b.field;
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(b.pieces[i])};
    while (!todo.empty()) {
      const GLAY_Fragment * g = todo.back();
      todo.pop_back();
      if (const GLAY_FragmentGaps * gaps = glay_fragment_gaps(g)) {
        EXPECT_EQ(gaps->total[GLAY_GAP_COLUMN], columns) << body;
        EXPECT_EQ(gaps->total[GLAY_GAP_ROW], rows) << body;
        for (int x = 0; x < 2; x++) {
          for (size_t k = 0; k < gaps->count[x]; k++) {
            const GLAY_Gap & gap = gaps->gaps[x][k];
            const GLAY_LogicalRect & r = gap.rect;
            out += std::to_string(i) + (x ? "r" : "c") + std::to_string(gap.number) + ":" + px(glay_unit_to_raw(r.offset.inline_offset)) + "," +
                px(glay_unit_to_raw(r.offset.block_offset)) + "+" + px(glay_unit_to_raw(r.size.inline_size)) + "x" + px(glay_unit_to_raw(r.size.block_size)) + "/" +
                std::to_string(gap.junction_count) + " ";
          }
        }
      }
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back(glay_fragment_child(g, k));
      }
    }
  }
  return out;
}

TEST(GridBreak, GapsKeepTheirNumbers) {
  // (Those between columns are as long as the fragment where the grid goes on.)
  const std::string rules = "column-rule:1px solid;row-rule:1px solid;", two = "grid-template-columns:40px 40px;gap:10px;";
  const char * five = "0c0:40,0+10x100/1 0r0:0,30+90x10/1 1c0:40,0+10x100/1 1r2:0,30+90x10/1 2c0:40,0+10x30/0 ";
  const std::string ten = times(box(30, "", M), 10);
  EXPECT_EQ(gaps_of(grid(rules + two, ten), 1, 4), five);
  // A subgrid's, of rows that are its parent's.
  EXPECT_EQ(gaps_of(grid("gap:10px", "<div style='display:grid;grid-template-rows:subgrid;grid-row:span 5;" + rules + two + "'>" + ten + "</div>"), 1, 4), five);
  // In a row, as high as its part is.
  EXPECT_EQ(gaps_of(grid(rules + two + "grid-template-rows:150px", "<div></div>"), 1, 0), "0c0:40,0+10x100/0 1c0:40,0+10x50/0 ");
  // Tracks that collapsed are no rows between two gaps, whether a break is before them or after.
  const std::string fit = rules + two + "height:150px;grid-template-rows:repeat(auto-fit,30px)";
  EXPECT_EQ(gaps_of(box(10) + grid(fit, box(30, "", M "grid-row:1") + box(30, "", M "grid-row:3") + box(30, "", M "grid-row:4")), 1, 2),
      "0c0:40,0+10x90/1 0r0:0,30+90x10/1 1c0:40,0+10x30/0 ");
  EXPECT_EQ(gaps_of(box(50) + grid(fit, box(30, "", M "grid-row:1") + box(30, "", M "grid-row:3") + box(30, "", M "grid-row:4")), 1, 2),
      "0c0:40,0+10x30/0 1c0:40,0+10x70/1 1r1:0,30+90x10/1 ");
}

TEST(GridBreak, FailedAllocationsLeaveTheTokenUsable) {
  const std::string body = "<div style='height:50px'></div><div id=f style='display:grid;grid-template-columns:30px 30px;column-rule:1px solid;row-gap:4px'>"
      "<div id=a style='grid-area:1/1'><div style='height:30px;contain:size'></div><div style='height:60px;contain:size'></div></div>"
      "<div id=b style='grid-area:2/1;height:20px'></div><div id=s style='grid-area:1/2/span 2'></div></div>";
  const char * want = "f 0:50+50 1:0+84 | a 0:50+50 1:0+60 | b 1:64+20 | s 0:50+50 1:0+84";
  fail_each(body, [&](const Flow & f, const Broken & b) { return places_of(f, b, want); }, want);
  const std::string shared = "<div style='height:50px'></div><div id=f style='display:grid;grid-template-columns:30px 30px'><div id=s style='display:grid;grid-template-rows:subgrid;grid-area:1/1/span 2'>"
      "<div id=a>X</div><div id=b>X</div></div><div id=x style='grid-area:1/2'><div style='height:30px;contain:size'></div><div style='height:60px;contain:size'></div></div></div>";
  const char * rows = "f 0:50+50 1:0+80 | s 0:50+50 1:0+80 | x 0:50+50 1:0+60 | a 0:50+50 1:0+60 | b 1:60+20";
  fail_each(shared, [&](const Flow & f, const Broken & b) { return places_of(f, b, rows); }, rows);
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

std::string lanes(const std::string & style, const std::string & items) {
  return "<div id=f style='display:grid-lanes;" + style + "'>" + items + "</div>";
}

std::string in_lane(int lane, int high, const std::string & id, const std::string & style = "") {
  return box(high, id, "grid-column:" + std::to_string(lane) + ";" + style);
}

} // namespace

// CSS Grid 3, #stacking-axis-pagination: each lane is broken by itself.
TEST(GridBreak, LanesThatAreColumnsBreakEachByItself) {
  const Case cases[] = {
      {"placed as in the whole, and the last item broken", lanes("grid-template-columns:30px 30px", box(60, "a") + box(30, "b") + box(50, "c") + box(70, "d")),
          "f 0:0+100 1:0+30 | a 0:0+60 | b 0:0+30 | c 0:30+50 | d 0:60+40 1:0+30"},
      {"a monolith goes on in its lane alone",
          lanes("grid-template-columns:30px 30px",
              in_lane(1, 70, "a") + in_lane(2, 95, "b") + in_lane(1, 50, "m", M) + in_lane(1, 10, "c") + in_lane(2, 10, "n")),
          "f 0:0+100 1:0+60 | a 0:0+70 | b 0:0+95 | m 1:0+50 | c 1:50+10 | n 0:95+5 1:0+5"},
      {"a forced break is its lane's",
          lanes("grid-template-columns:30px 30px", in_lane(1, 20, "a", "break-after:column") + in_lane(2, 60, "b") + in_lane(1, 20, "c")),
          "f 0:0+100 1:0+20 | a 0:0+20 | b 0:0+60 | c 1:0+20"},
      {"an item that a break makes longer moves what follows it in its lane",
          lanes("grid-template-columns:30px", box(60, "a") + "<div id=b>" + box(30, "p", M) + box(30, "q", M) + "</div>" + box(10, "c")),
          "f 0:0+100 1:0+40 | a 0:0+60 | b 0:60+40 1:0+30 | p 0:60+30 | q 1:0+30 | c 1:30+10"},
      {"and so where its height is what an aspect ratio gives its width",
          lanes("grid-template-columns:30px",
              box(40, "a") + "<div id=b style='aspect-ratio:1/3;min-height:0'>" + box(30, "p", M) + box(60, "q", M) + "</div>" + box(10, "c")),
          "f 0:0+100 1:0+70 | a 0:0+40 | b 0:40+60 1:0+60 | p 0:40+30 | q 1:0+60 | c 1:60+10"},
      {"but not one with a `max-height`, which what it holds overflows",
          lanes("grid-template-columns:30px",
              box(40, "a") + "<div id=b style='max-height:90px'>" + box(30, "p", M) + box(60, "q", M) + "</div>" + box(10, "c")),
          "f 0:0+100 1:0+40 | a 0:0+40 | b 0:40+60 1:0+30 | p 0:40+30 | q 1:0+60 | c 1:30+10"},
      {"a gap before a broken item", lanes("grid-template-columns:30px;row-gap:10px", box(60, "a") + box(60, "c")),
          "f 0:0+100 1:0+30 | a 0:0+60 | c 0:70+30 1:0+30"},
  };
  for (const auto & k : cases) {
    compare(k);
  }
}

// With `fill-reverse` a column's items lie down the page in the order against the one they were placed in.
TEST(GridBreak, LanesFilledFromTheirEndBreakAsTheyLie) {
  compare({"the second item of the column is broken",
      lanes("grid-template-columns:30px;grid-lanes-direction:column fill-reverse", box(60, "a") + box(60, "c")),
      "f 0:0+100 1:0+20 | c 0:0+60 | a 0:60+40 1:0+20"});
}

// #grid-axis-pagination: lanes that are rows are broken as the rows of a grid.
TEST(GridBreak, LanesThatAreRowsBreakAsAGrid) {
  compare({"the second row is broken", lanes("grid-template-rows:60px 60px;width:100px", "<div id=a style='width:20px'></div><div id=b style='width:30px'></div><div id=c style='width:20px'></div>"),
      "f 0:0+100 1:0+20 | a 0:0+60 | b 0:60+40 1:0+20 | c 0:0+60"});
}

// An item in several lanes is after what is before it in each of them, as they are in that fragment, and what is after it in any of
// them is after it (web-platform-tests css-break/grid/grid-lanes; no engine keeps what alignment or a shorter lane left free).
TEST(GridBreak, AnItemInSeveralLanesOfABrokenContainerFollowsEachOfThem) {
  const std::string two = "grid-template-columns:20px 20px";
  const Case cases[] = {
      {"with room, and then broken", lanes(two, box(20, "a", "grid-column:span 2") + box(100, "b")),
          "f 0:0+100 1:0+20 | a 0:0+20 | b 0:20+80 1:0+20"},
      {"it goes to the next column for one lane, and the other lane's item follows it there",
          lanes("grid-template-columns:20px 20px 20px;row-gap:10px", in_lane(1, 90, "a") + box(20, "s", M "grid-column:span 3") + in_lane(3, 20, "c")),
          "f 0:0+100 1:0+50 | a 0:0+90 | s 1:0+20 | c 1:30+20"},
      {"a break before it that is avoided goes back in the lane that has a better point, and the others wait",
          lanes(two, in_lane(1, 60, "a", M "break-after:avoid") + in_lane(2, 20, "d", M) + in_lane(2, 40, "b", M) +
                  box(60, "e", M "grid-column:span 2;break-before:avoid")),
          "f 0:0+100 1:0+100 | a 0:0+60 | d 0:0+20 | b 1:0+40 | e 1:40+60"},
      {"a lane with nothing before it gives way as one of the others does",
          lanes(two, box(20, "a", M "grid-column:span 2") + box(40, "b", M "grid-column:span 2") + in_lane(2, 60, "c", M "break-before:avoid")),
          "f 0:0+100 1:0+100 | a 0:0+20 | b 1:0+40 | c 1:40+60"},
      {"`fill-reverse` begins the lanes low, past the first part, and they go on at the top of the next",
          lanes("grid-template-columns:20px 20px;row-gap:10px;height:180px;grid-lanes-direction:column fill-reverse",
              in_lane(1, 60, "a") + in_lane(2, 30, "b") + box(20, "s", M "grid-column:span 2")),
          "f 0:0+100 1:0+80 | a 1:30+60 | b 1:60+30 | s 1:0+20"},
      {"a box that a negative margin lifts stays where it fits, though its margin box was placed past the end",
          lanes("grid-template-columns:20px 20px;row-gap:20px", in_lane(1, 85, "a") + in_lane(1, 0, "b", "margin-top:-15px;contain:size;") +
              in_lane(2, 150, "c")),
          "f 0:0+100 1:0+50 | a 0:0+85 | b 0:90+0 | c 0:0+100 1:0+50"},
  };
  for (const auto & k : cases) {
    compare(k);
  }
}

// The gap decorations of the items in each fragment: the number of each gap, its rectangle and, between two columns, how many
// junctions it has.
std::string lane_gaps(const std::string & body) {
  Flow f(body, kGrid, "width:100px");
  Rooms in = high_of(100 * 64);
  in.wide = 100 * 64;
  in.kind = GLAY_FRAGMENTATION_COLUMN;
  const Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_TRUE(b.refused.empty()) << b.refused[0];
  std::string out;
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(b.pieces[i])};
    while (!todo.empty()) {
      const GLAY_Fragment * g = todo.back();
      todo.pop_back();
      if (const GLAY_FragmentGaps * gaps = glay_fragment_gaps(g)) {
        for (int x = 0; x < 2; x++) {
          for (size_t k = 0; k < gaps->count[x]; k++) {
            const GLAY_Gap & gap = gaps->gaps[x][k];
            if (!gap.run_count) {
              continue;
            }
            const GLAY_LogicalRect & r = gap.rect;
            out += std::to_string(i) + (x ? "r" : "c") + std::to_string(gap.number) + ":" + px(glay_unit_to_raw(r.offset.inline_offset)) + "," +
                px(glay_unit_to_raw(r.offset.block_offset)) + "+" + px(glay_unit_to_raw(r.size.inline_size)) + "x" + px(glay_unit_to_raw(r.size.block_size)) + " ";
          }
        }
      }
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back(glay_fragment_child(g, k));
      }
    }
  }
  return out;
}

// CSS Gap Decorations 1, "fragmentation" (web-platform-tests css-gaps/grid-lanes/fragmentation; no engine draws these).
TEST(GridBreak, GapDecorationsOfABrokenGridLanesContainer) {
  const std::string rules = "row-gap:10px;column-gap:10px;column-rule:2px solid;row-rule:2px solid;";
  // Columns: the gap between them is in each part, as high as that; a lane's gaps are between two items that are both here, and
  // the second lane's second gap keeps its number.
  EXPECT_EQ(lane_gaps(lanes(rules + "grid-template-columns:20px 20px", in_lane(1, 60, "a") + in_lane(2, 30, "b") +
                in_lane(1, 60, "c") + in_lane(2, 30, "d") + in_lane(2, 50, "e"))),
      "0c0:20,0+10x100 0r0:0,60+20x10 0r0:30,30+20x10 0r1:30,70+20x10 1c0:20,0+10x30 ");
  // Rows: broken as a grid's, the gap that the break takes counted, and what is between two items of a row that is here.
  EXPECT_EQ(lane_gaps(lanes(rules + "grid-template-rows:40px 40px 40px;width:100px",
                in_lane(1, 1, "a", "grid-area:1;height:auto;width:30px") + box(40, "b", "grid-row:1;width:30px") +
                box(40, "c", "grid-row:3;width:30px") + box(40, "d", "grid-row:3;width:30px"))),
      "0c0:30,0+10x40 0r0:0,40+100x10 1c0:30,0+10x40 ");
  // The second lane has nothing before the spanner in the second part, and its gap before it is there all the same: what it
  // follows is in the first.
  EXPECT_EQ(lane_gaps(lanes(rules + "grid-template-columns:20px 20px", in_lane(1, 130, "a") + in_lane(2, 90, "b") +
                box(20, "s", M "grid-column:span 2"))),
      "0c0:20,0+10x100 1c0:20,0+10x60 1r0:0,30+20x10 1r0:30,30+20x10 ");
  // `fill-reverse`: the second lane's free space is between its gap, under the spanner, and its item.
  EXPECT_EQ(lane_gaps(lanes(rules + "grid-template-columns:20px 20px;grid-lanes-direction:column fill-reverse;height:180px",
                in_lane(1, 60, "a") + in_lane(2, 30, "b") + box(20, "s", M "grid-column:span 2"))),
      "1c0:20,0+10x90 1r0:0,20+20x10 1r0:30,20+20x10 ");
  // Negative margins put the second item of the first lane at the end of the first part and, after a forced break, near the
  // top of the next: neither gap before them is wholly in its part.
  EXPECT_EQ(lane_gaps(lanes(rules + "grid-template-columns:20px 20px", in_lane(1, 95, "a") +
                in_lane(1, 0, "b", "margin-top:-5px;contain:size;") + in_lane(1, 0, "c", "margin-bottom:-5px;break-before:column;contain:size;") +
                in_lane(1, 30, "d") + in_lane(2, 20, "e"))),
      "0c0:20,0+10x100 1c0:20,0+10x35 ");
}
