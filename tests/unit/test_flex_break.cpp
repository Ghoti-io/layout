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

// Flex containers broken across fragmentainers (CSS Flexbox 1, "Fragmenting Flex Layout"; design.md section 16).

#include "fragments.h"

#include <string>

using namespace fragments;

namespace {

#define M "contain:size;width:20px;" /* a monolith */

const char * const kFlex = "body{font:10px/10px Ahem} table{border-spacing:0;font:inherit} td{padding:0;vertical-align:top}";

struct Case {
  const char * name;
  const char * body;
  const char * want;
};

void compare(const Case & k, int size = 100, GLAY_FragmentationKind kind = GLAY_FRAGMENTATION_COLUMN) {
  Flow f(k.body, kFlex, "width:" + std::to_string(size) + "px");
  Rooms in = high_of(size * 64);
  in.wide = size * 64;
  in.kind = kind;
  ASSERT_NE(f.root, nullptr) << k.name;
  const Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
  EXPECT_EQ(places_of(f, b, k.want), k.want) << k.name;
  EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
}

// Which item of a column grows with what a break in it adds: 50 and 100 are in it, neither divisible, and 20 after it. It is one that is as
// high as its content, because its height is not given or its basis is of its content. One that is given as less than that stays so, with
// what it holds over the next item: "UAs should attempt to minimize distortion of the flex container with respect to unfragmented flow"
// (CSS Flexbox 1, 10), as in Firefox. Chromium makes any item as high as its content where the container's height is not given, also where
// no break is in it, and past `max-height`.
TEST(FlexBreak, AnItemAsHighAsItsContentGrows) {
  const char * const grown = "f 0:0+100 1:0+100 2:0+20 | i 0:0+100 1:0+100 | j 2:0+20", * const ten = "i 0:0+10 1:0+0 | j 0:10+20";
  struct Row {
    const char * item, * container, * want;
  };
  for (const Row & k : {Row{"", "", grown}, Row{"flex-basis:content;height:10px", "", grown}, Row{"flex-basis:content;height:170px", "", grown},
           Row{"flex-basis:min-content;height:10px", "", grown}, Row{"height:min-content", "", grown}, Row{"height:fit-content", "", grown}, Row{"height:min-content", "height:300px", "i 0:0+100 1:0+100 | j 2:0+20"},
           Row{"flex-basis:min-content;height:10px", "height:300px", "i 0:0+100 1:0+50 | j 1:50+20"},
           Row{"flex-basis:50%;height:10px", "", grown}, Row{"flex-basis:10px", "", grown},
           Row{"flex-basis:content;height:10px", "flex-wrap:wrap", grown}, Row{"height:150px", "", "i 0:0+100 1:0+50 | j 1:50+20"}, Row{"height:10px", "", ten},
           Row{"flex-basis:10px;height:10px", "", ten}, Row{"flex-basis:10px;min-height:10px", "", ten}, Row{"flex-basis:10px;min-height:0", "", ten},
           Row{"flex-basis:content;max-height:60px", "", "i 0:0+60 1:0+0 | j 0:60+20"}, Row{"", "height:300px", "i 0:0+100 1:0+100 | j 2:0+20"},
           Row{"flex-basis:content;height:10px", "height:300px", "i 0:0+100 1:0+50 | j 1:50+20"}, Row{"flex-basis:10px;min-height:10px", "height:100px", ten}}) {
    const std::string body = std::string("<div id=f style='display:flex;flex-direction:column;") + k.container + "'><div id=i style='" + k.item +
        "'><div style='height:50px;" M "'></div><div style='height:100px;" M "'></div></div><div id=j><div style='height:20px;" M "'></div></div></div>";
    const std::string name = std::string(k.item) + " in " + k.container;
    compare(Case{name.c_str(), body.c_str(), k.want});
  }
}

// A height that is of the content is not definite ("a size that can be determined without performing layout", CSS Sizing 3, 2.1), so a
// percentage of it is `auto`, unless the container's is definite, as both browsers have it.
TEST(FlexBreak, APercentageOfAnItemAsHighAsItsContent) {
  const char * const none = "i 0:0+40 | q 0:40+0 | j 0:40+20", * const half = "i 0:0+40 | q 0:40+20 | j 0:40+20";
  struct Row {
    const char * item, * container, * want;
  };
  for (const Row & k : {Row{"", "", none}, Row{"height:min-content", "", none}, Row{"height:max-content", "", none}, Row{"height:fit-content", "", none},
           Row{"flex-basis:min-content", "", none}, Row{"flex-basis:content", "", none}, Row{"flex-basis:min-content;height:10px", "", none},
           Row{"flex-basis:40px", "", half}, Row{"flex-basis:min-content;height:10px", "height:300px", half}}) {
    const std::string body = std::string("<div id=f style='display:flex;flex-direction:column;") + k.container + "'><div id=i style='" + k.item +
        "'><div style='height:40px;" M "'></div><div id=q style='height:50%'></div></div><div id=j><div style='height:20px;" M "'></div></div></div>";
    const std::string name = std::string(k.item) + " in " + k.container;
    compare(Case{name.c_str(), body.c_str(), k.want});
  }
}

// As Chromium lays them out in columns 100px wide and high, but for the margins at a break, which it cuts or moves the
// container for: "we will not truncate margins at any break when aligning globally" (csswg-drafts 6812), as Firefox has it.
TEST(FlexBreak, ARowOfOneLine) {
  const Case rows[] = {
      {"f1 1: monoliths 30, 60 after 50",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div  style='height:30px;" M "'></div></div><div id=b><div  style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | a 1:0+60 | b 1:0+60 | e 1:60+10"},
      {"f1 2: 60, 60 after 50: none fits",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div  style='height:60px;" M "'></div></div><div id=b><div  style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | a 1:0+60 | b 1:0+60 | e 1:60+10"},
      {"f1 3: 14 lines, 3 lines",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 0:50+50 1:0+90 | e 1:90+10"},
      {"f1 4: 14 lines, 3 centered",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:center'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 1:5+30 | e 1:90+10"},
      {"f1 5: 14 lines, 3 at end",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:flex-end'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 1:60+30 | e 1:90+10"},
      {"f1 6: 4 centered in 150 high, all fits apart",
          "<div  style='height:50px;'></div><div id=f style='display:flex;height:150px;align-items:center'><div id=a>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 1:5+40 | e 2:0+10"},
      {"f1 7: monolith 60 pushed in, beside 14 lines",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+90 | e 1:90+10"},
      {"f1 8: monolith 60 pushed in, beside a stretched empty",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:50+50 1:0+60 | e 1:60+10"},
      {"f1 9: height 150, stretched empties",
          "<div  style='height:50px;'></div><div id=f style='display:flex;height:150px'><div id=a></div><div id=b></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 0:50+50 1:0+100 | b 0:50+50 1:0+100 | e 2:0+10"},
      {"f1 10: min-height 150",
          "<div  style='height:50px;'></div><div id=f style='display:flex;min-height:150px'><div id=a>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 0:50+50 1:0+100 | e 2:0+10"},
      {"f1 11: height 70, pushed content",
          "<div  style='height:50px;'></div><div id=f style='display:flex;height:70px'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+20 | a 0:50+50 1:0+20 | p 0:50+30 | q 1:0+60 | e 1:20+10"},
      {"f1 12: padding, border",
          "<div  style='height:50px;'></div><div id=f style='display:flex;border:5px solid;padding:3px'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+28 | a 0:58+42 1:0+100 2:0+20 | e 2:28+10"},
      {"f1 13: padding, border, clone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;border:5px solid;padding:3px;box-decoration-break:clone'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+46 | a 0:58+34 1:8+84 2:8+30 | e 2:46+10"},
      {"f1 14: item padding, border",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a style='border:5px solid;padding:3px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+28 | a 0:50+50 1:0+100 2:0+28 | e 2:28+10"},
      {"f1 15: item clone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a style='border:5px solid;padding:3px;box-decoration-break:clone'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+46 | a 0:50+50 1:0+100 2:0+46 | b 0:50+50 1:0+100 2:0+46 | e 2:46+10"},
      {"f1 16: item margins 10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a style='margin:10px 0'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+10 | a 0:60+40 1:0+100 | b 0:50+50 1:0+100 2:0+10 | e 2:10+10"},
      {"f1 17: forced break in an item",
          "<div id=f style='display:flex;'><div id=a><div id=p style='height:20px;" M "'></div><div id=q style='height:20px;break-before:column'></div></div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+20 | a 0:0+100 1:0+20 | p 0:0+20 | q 1:0+20 | b 0:0+100 1:0+20 | e 1:20+10"},
      {"f1 18: break-before on the 2nd item",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a>X<br>X</div><div id=b style='break-before:column'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+20 | a 1:0+20 | b 1:0+20 | e 1:20+10"},
      {"f1 19: break-after on the 1st item",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a style='break-after:column'>X<br>X</div><div id=b>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+20 | a 0:50+20 | b 0:50+20 | e 1:0+10"},
      {"f1 20: avoid in one item",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a style='break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+40 | a 1:0+100 2:0+40 | b 1:0+100 2:0+40 | e 2:40+10"},
      {"f1 21: auto margins",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='margin:auto 0'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 1:10+20 | e 1:90+10"},
      {"f1 22: baselines",
          "<div  style='height:50px;'></div><div id=f style='display:flex;align-items:baseline'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='font-size:20px;line-height:20px'>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | a 0:58+42 1:0+100 | b 0:50+40 | e 2:0+10"},
      {"f1 23: last item fits, at the end edge alone",
          "<div  style='height:75px;'></div><div id=f style='display:flex;border-bottom:10px solid'><div id=a><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+30 | a 1:0+20 | e 1:30+10"},
      {"f1 24: container avoids",
          "<div  style='height:50px;'></div><div id=f style='display:flex;break-inside:avoid'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | a 1:0+80 | e 1:80+10"},
      {"f1 25: nested row",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div id=g style='display:flex'><div id=h>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | g 0:50+50 1:0+90 | h 0:50+50 1:0+90 | e 1:90+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}


TEST(FlexBreak, SeveralLines) {
  const Case rows[] = {
      {"f2 1: three lines of 30 after 50",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | i1 0:50+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f2 2: gap 10, break in it",
          "<div  style='height:65px;'></div><div id=f style='display:flex;flex-wrap:wrap;row-gap:10px'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:65+35 1:0+70 | i1 0:65+30 | i2 1:0+30 | i3 1:40+30 | e 1:70+10"},
      {"f2 3: gap 10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;row-gap:10px'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:50+30 | i2 1:0+30 | i3 1:40+30 | e 1:70+10"},
      {"f2 4: height 250, stretch",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:250px'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+0 | i1 0:50+50 1:0+75 | i2 2:0+100 3:0+25 | e 3:0+10"},
      {"f2 5: height 250, center",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:250px;align-content:center'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+100 3:0+50 | i1 2:0+30 | i2 2:30+30 | e 3:50+10"},
      {"f2 6: height 250, space-between",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:250px;align-content:space-between'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 0:50+30 | i2 1:0+30 | i3 2:0+30 | e 3:0+10"},
      {"f2 7: height 250, end",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:250px;align-content:flex-end'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+100 3:0+50 | i1 3:0+30 | i2 3:30+30 | e 3:50+10"},
      {"f2 8: height 120, lines shift past the end",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:120px'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:50+40 | i2 1:0+40 | i3 1:40+40 | e 1:70+10"},
      {"f2 9: break-before on the 2nd line",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i1 0:0+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f2 10: break-after on the 1st line",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;break-after:column'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i1 0:0+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f2 11: break-before on the 2nd item of a line",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:40px'><div  style='height:30px;" M "'></div></div><div id=b style='width:40px;break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+60 | a 0:0+30 | b 0:0+30 | i3 0:30+30 | e 0:60+10"},
      {"f2 12: break-before in the 1st child of an item",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div id=p style='break-before:column'><div  style='height:30px;" M "'></div></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i1 0:0+30 | i2 1:0+30 | p 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f2 13: break-before on the 1st line",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;break-before:column'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | i1 1:0+30 | i2 1:30+30 | e 1:60+10"},
      {"f2 14: break-after on the last",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;break-after:column'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+60 | i1 0:20+30 | i2 0:50+30 | e 1:0+10"},
      {"f2 15: avoid between lines 1 and 2",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;break-before:avoid'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | i1 0:50+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f2 16: avoid between 2 and 3",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;break-before:avoid'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | i1 0:20+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f2 17: line of 14 lines then 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | i1 0:50+50 1:0+90 | i2 2:0+30 | e 2:30+10"},
      {"f2 18: a line that grows by a push",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | i1 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | i2 1:60+30 | e 1:90+10"},
      {"f2 19: forced break in an item",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div id=p style='height:20px;" M "'></div><div id=q style='height:20px;break-before:column'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+50 | i1 0:0+100 1:0+20 | p 0:0+20 | q 1:0+20 | i2 1:20+30 | e 1:50+10"},
      {"f2 20: wrap-reverse",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap-reverse'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | i1 1:30+30 | i2 1:0+30 | i3 0:50+30 | e 1:60+10"},
      {"f2 21: wrap-reverse, order seen by a forced break",
          "<div id=f style='display:flex;flex-wrap:wrap-reverse'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i1 1:30+30 | i2 1:0+30 | i3 0:0+30 | e 1:60+10"},
      {"f2 22: order",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;order:3'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 1:40+30 | i2 0:50+30 | i3 1:0+40 | e 1:70+10"},
      {"f2 23: margins 10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;margin:10px 0'><div  style='height:20px;" M "'></div></div><div id=i2 style='width:60px;margin:10px 0'><div  style='height:20px;" M "'></div></div><div id=i3 style='width:60px;margin:10px 0'><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:60+20 | i2 1:0+20 | i3 1:40+20 | e 1:70+10"},
      {"f2 24: margin at the break",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;margin-bottom:20px'><div  style='height:40px;" M "'></div></div><div id=i2 style='width:60px;margin-top:20px'><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | i1 0:50+40 | i2 1:30+20 | e 1:50+10"},
      {"f2 25: clone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;border:5px solid;box-decoration-break:clone'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:55+30 | i2 1:5+30 | i3 1:35+30 | e 1:70+10"},
      {"f2 26: collapsed item of 40 in line 1",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:40px'><div  style='height:20px;" M "'></div></div><div id=b style='width:20px;visibility:collapse'><div  style='height:40px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i4 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | a 0:50+40 | b 0:50+40 | i3 0:50+40 | i4 1:0+30 | e 1:30+10"},
      {"f2 27: collapsed strut 60, no room",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:40px'><div  style='height:20px;" M "'></div></div><div id=b style='width:20px;visibility:collapse'><div  style='height:60px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+10 | a 0:50+50 1:0+10 | b 0:50+60 | i3 0:50+50 1:0+10 | e 1:10+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}


TEST(FlexBreak, AColumn) {
  const Case rows[] = {
      {"f3 1: three of 30 after 50",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | i1 0:50+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f3 2: gap 10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;gap:10px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:50+30 | i2 1:0+30 | i3 1:40+30 | e 1:70+10"},
      {"f3 3: gap 10, break in it",
          "<div  style='height:65px;'></div><div id=f style='display:flex;flex-direction:column;gap:10px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:65+35 1:0+70 | i1 0:65+30 | i2 1:0+30 | i3 1:40+30 | e 1:70+10"},
      {"f3 4: height 250",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 0:50+30 | i2 1:0+30 | i3 1:30+30 | e 3:0+10"},
      {"f3 5: height 250, center",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px;justify-content:center'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 1:30+30 | i2 1:60+30 | i3 2:0+30 | e 3:0+10"},
      {"f3 6: height 250, space-between",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px;justify-content:space-between'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 0:50+30 | i2 1:0+30 | i3 2:0+30 | e 3:0+10"},
      {"f3 7: height 250, end",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px;justify-content:flex-end'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 2:10+30 | i2 2:40+30 | i3 2:70+30 | e 3:0+10"},
      {"f3 8: grow 1 each in 240",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:240px'><div id=i1 style='flex:1'></div><div id=i2 style='flex:1'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+90 | i1 0:50+50 1:0+70 | i2 1:70+30 2:0+90 | e 2:90+10"},
      {"f3 9: grow, content of 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:240px'><div id=i1 style='flex-grow:1'><div  style='height:30px;" M "'></div></div><div id=i2 style='flex-grow:1'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+90 | i1 0:50+50 1:0+70 | i2 1:70+30 2:0+90 | e 2:90+10"},
      {"f3 10: shrink, 100 and 100 in 120",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:120px'><div id=i1 style='height:100px'>X<br>X<br>X</div><div id=i2 style='height:100px'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:50+50 1:0+10 | i2 1:10+60 | e 1:70+10"},
      {"f3 11: 14 lines then 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | i1 0:50+50 1:0+90 | i2 2:0+30 | e 2:30+10"},
      {"f3 12: grows by a push, then 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | i1 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | i2 1:60+30 | e 1:90+10"},
      {"f3 13: height 200, a push, then 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:120px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:50+30 | i2 1:0+30 | i3 1:30+30 | e 1:70+10"},
      {"f3 14: height 200, a push inside, then 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:200px'><div id=i1><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i1 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | i2 1:60+30 | e 2:50+10"},
      {"f3 15: break-before on the 2nd",
          "<div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i1 0:0+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f3 16: break-before on the 1st",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+60 | i1 1:0+30 | i2 1:30+30 | e 1:60+10"},
      {"f3 17: break-after on the last",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-after:column'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+60 | i1 0:20+30 | i2 0:50+30 | e 1:0+10"},
      {"f3 18: forced, height 250",
          "<div id=f style='display:flex;flex-direction:column;height:250px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+50 | i1 0:0+30 | i2 1:0+30 | i3 1:30+30 | e 2:50+10"},
      {"f3 19: forced, height 250, end",
          "<div id=f style='display:flex;flex-direction:column;height:250px;justify-content:flex-end'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+100 2:0+50 | i1 1:60+30 | i2 2:0+30 | i3 2:30+30 | e 2:50+10"},
      {"f3 20: avoid 2-3",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3 style='break-before:avoid'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | i1 0:20+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f3 21: margins 10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='margin:10px 0'><div  style='height:20px;" M "'></div></div><div id=i2 style='margin:10px 0'><div  style='height:20px;" M "'></div></div><div id=i3 style='margin:10px 0'><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i1 0:60+20 | i2 1:0+20 | i3 1:40+20 | e 1:70+10"},
      {"f3 22: margin at the break",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='margin-bottom:20px'><div  style='height:40px;" M "'></div></div><div id=i2 style='margin-top:20px'><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | i1 0:50+40 | i2 1:30+20 | e 1:50+10"},
      {"f3 23: auto margin",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:200px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='margin-top:auto'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i1 0:50+30 | i2 2:20+30 | e 2:50+10"},
      {"f3 24: column-reverse",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column-reverse'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | i1 1:30+30 | i2 1:0+30 | i3 0:50+30 | e 1:60+10"},
      {"f3 25: column-reverse, height 250",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column-reverse;height:250px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 2:70+30 | i2 2:40+30 | i3 2:10+30 | e 3:0+10"},
      {"f3 26: padding and border",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;border:5px solid;padding:3px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+68 | i1 0:58+30 | i2 1:0+30 | i3 1:30+30 | e 1:68+10"},
      {"f3 27: clone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;border:5px solid;padding:3px;box-decoration-break:clone'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+76 | i1 0:58+30 | i2 1:8+30 | i3 1:38+30 | e 1:76+10"},
      {"f3 28: end edge has no room",
          "<div  style='height:65px;'></div><div id=f style='display:flex;flex-direction:column;border-bottom:10px solid'><div id=i1><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+40 | i1 1:0+30 | e 1:40+10"},
      {"f3 29: none fits",
          "<div  style='height:80px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+90 | i1 1:0+30 | i2 1:30+30 | i3 1:60+30 | e 1:90+10"},
      {"f3 30: monolith of 150",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:150px;" M "'></div></div><div id=i2><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+150 2:0+20 | i1 1:0+150 | i2 2:0+20 | e 2:20+10"},
      {"f3 31: wrap, height 100: two lines",
          "<div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:100px'><div id=i1><div  style='height:60px;" M "'></div></div><div id=i2><div  style='height:60px;" M "'></div></div><div id=i3><div  style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 | i1 0:0+60 | i2 0:0+60 | i3 0:0+60 | e 1:0+10"},
      {"f3 32: wrap, height 150 after 50",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:150px'><div id=i1><div  style='height:60px;" M "'></div></div><div id=i2><div  style='height:60px;" M "'></div></div><div id=i3><div  style='height:60px;" M "'></div></div><div id=i4><div  style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+50 | i1 1:0+60 | i2 2:0+60 | i3 1:0+60 | i4 2:0+60 | e 2:50+10"},
      {"f3 33: wrap, 14 lines beside",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:140px'><div id=i1 style='width:40px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2 style='width:40px'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | i1 0:50+50 1:0+90 | i2 0:50+30 | e 1:90+10"},
      {"f3 34: wrap, forced in the 2nd line",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:150px'><div id=i1><div  style='height:60px;" M "'></div></div><div id=i2><div  style='height:60px;" M "'></div></div><div id=i3><div  style='height:60px;" M "'></div></div><div id=i4 style='break-before:column'><div  style='height:60px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+50 | i1 1:0+60 | i2 2:0+60 | i3 1:0+60 | i4 2:0+60 | e 2:50+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}


TEST(FlexBreak, WhatMeetsAtABreak) {
  const Case rows[] = {
      {"f4 1: block: avoid 1-2 after 50",
          "<div  style='height:50px;'></div><div id=f><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:avoid'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+90 | i1 1:0+30 | i2 1:30+30 | i3 1:60+30 | e 1:90+10"},
      {"f4 2: column: avoid 1-2 after 50",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:avoid'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+90 | i1 1:0+30 | i2 1:30+30 | i3 1:60+30 | e 1:90+10"},
      {"f4 3: block: avoid 2-3 after 20",
          "<div  style='height:20px;'></div><div id=f><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3 style='break-before:avoid'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | i1 0:20+30 | i2 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f4 4: column gap 10, forced",
          "<div id=f style='display:flex;flex-direction:column;gap:10px'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+70 | i1 0:0+30 | i2 1:0+30 | i3 1:40+30 | e 1:70+10"},
      {"f4 5: row gap 10, forced",
          "<div id=f style='display:flex;flex-wrap:wrap;gap:10px'><div id=i1 style='width:60px;'><div  style='height:30px;" M "'></div></div><div id=i2 style='width:60px;break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+70 | i1 0:0+30 | i2 1:0+30 | i3 1:40+30 | e 1:70+10"},
      {"f4 6: column 250, space-between, i1 pushes",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px;justify-content:space-between'><div id=i1><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | i2 2:0+30 | e 3:0+10"},
      {"f4 7: column 250, end, i1 breaks by a push",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px;justify-content:flex-end'><div id=i1><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+0 | i1 2:0+90 | p 2:0+30 | q 2:30+60 | i2 3:0+30 | e 3:0+10"},
      {"f4 8: column 200, end margin auto, push",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:200px'><div id=i1><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2 style='margin-top:auto'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i1 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | i2 2:40+30 | e 2:50+10"},
      {"f4 9: column-reverse, break-before on i2",
          "<div id=f style='display:flex;flex-direction:column-reverse'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i1 1:30+30 | i2 1:0+30 | i3 0:0+30 | e 1:60+10"},
      {"f4 10: column-reverse, break-before on i1, the last",
          "<div id=f style='display:flex;flex-direction:column-reverse'><div id=i1 style='break-before:column'><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | i1 1:0+30 | i2 0:0+30 | e 1:30+10"},
      {"f4 11: column-reverse, avoid 2-3",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-direction:column-reverse'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2><div  style='height:30px;" M "'></div></div><div id=i3 style='break-before:avoid'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+30 | i1 1:0+30 | i2 0:50+30 | i3 0:20+30 | e 1:30+10"},
      {"f4 12: item avoids inside, alone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | i1 1:0+80 | e 1:80+10"},
      {"f4 13: item avoids, after one",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='break-inside:avoid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+80 | i1 0:20+30 | i2 1:0+80 | e 1:80+10"},
      {"f4 14: item 50% of 250",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:250px'><div id=i1 style='flex:1'><div id=p style='height:50%'></div></div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i1 0:50+50 1:0+100 2:0+70 | p 0:50+50 1:0+60 | i2 2:70+30 | e 3:0+10"},
      {"f4 15: row, item align end, line of 14, height 200",
          "<div  style='height:50px;'></div><div id=f style='display:flex;height:200px;align-items:flex-end'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | a 1:10+90 2:0+50 | b 2:20+30 | e 2:50+10"},
      {"f4 16: row, a pushes; b at the end",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b style='align-self:flex-end'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 1:10+30 | e 1:60+10"},
      {"f4 17: row, a pushes; b centered",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=b style='align-self:center'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+60 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | b 0:80+20 1:0+10 | e 1:60+10"},
      {"f4 18: two rows, a pushes in the 1st; space-between 300",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:300px;align-content:space-between'><div id=a style='width:60px;'><div id=p style='height:30px;" M "'></div><div id=q style='height:60px;" M "'></div></div><div id=i2 style='width:60px;'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+50 | a 0:50+50 1:0+60 | p 0:50+30 | q 1:0+60 | i2 2:0+30 | e 3:50+10"},
      {"f4 19: row, b monolith past the end by centering",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:center'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | a 0:50+50 1:0+90 | b 1:5+30 | e 1:90+10"},
      {"f4 20: row, b centered over the break",
          "<div  style='height:20px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:center'><div  style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | a 0:20+80 1:0+60 | b 1:0+40 | e 1:60+10"},
      {"f4 21: row, b lines centered over the break",
          "<div  style='height:20px;'></div><div id=f style='display:flex;'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='align-self:center'>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+60 | a 0:20+80 1:0+60 | b 0:70+30 1:0+20 | e 1:60+10"},
      {"f4 22: row clone and item clone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;box-decoration-break:clone;border:5px solid'><div id=a style='box-decoration-break:clone;border:5px solid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | a 0:55+40 1:5+90 2:5+40 | e 2:50+10"},
      {"f4 23: column clone, 14 lines",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;box-decoration-break:clone;border:5px solid'><div id=i1 style='box-decoration-break:clone;border:5px solid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+60 | i1 0:55+40 1:5+90 2:5+40 | i2 2:25+30 | e 2:60+10"},
      {"f4 24: column clone, 200 high",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;box-decoration-break:clone;height:200px;border:5px solid'><div id=i1>X<br>X<br>X</div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+80 | i1 0:55+30 | i2 1:5+30 | e 2:80+10"},
      {"f4 25: row clone, 200 high, box-sizing",
          "<div  style='height:50px;'></div><div id=f style='display:flex;box-decoration-break:clone;height:200px;box-sizing:border-box;border:5px solid'><div id=i1>X<br>X<br>X</div><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+70 | i1 0:55+40 1:5+90 2:5+60 | i2 0:55+40 1:5+90 2:5+60 | e 2:70+10"},
      {"f4 26: collapsed in a column",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='visibility:collapse'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | i1 0:50+30 | i2 0:80+0 | i3 1:0+30 | e 1:30+10"},
      {"f4 27: collapsed in a row, line grows by its strut",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=a style='width:40px'>X<br>X<br>X</div><div id=b style='width:20px;visibility:collapse'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+40 | a 0:50+50 1:0+40 | b 0:50+90 | e 1:40+10"},
      {"f4 28: table item, rows of 30",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><table id=i1><tr><td><div  style='height:30px;" M "'></div></td></tr><tr><td><div  style='height:30px;" M "'></div></td></tr><tr><td><div  style='height:30px;" M "'></div></td></tr></table><div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+90 | i1 0:50+50 1:0+60 | i2 1:60+30 | e 1:90+10"},
      {"f4 29: negative margin",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div  style='height:30px;" M "'></div></div><div id=i2 style='margin-top:-10px'><div  style='height:30px;" M "'></div></div><div id=i3><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+30 | i1 0:50+30 | i2 0:70+30 | i3 1:0+30 | e 1:30+10"},
      {"f4 30: text run",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<div id=i2><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | i2 2:0+30 | e 2:30+10"},
      {"f4 31: max-height 100, 3 of 50",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;max-height:100px'><div id=i1><div  style='height:50px;" M "'></div></div><div id=i2><div  style='height:50px;" M "'></div></div><div id=i3><div  style='height:50px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+50 | i1 0:50+50 | i2 1:0+50 | i3 1:50+50 | e 1:50+10"},
      {"f4 32: inline-flex",
          "<div  style='height:50px;'></div><div id=f style='display:inline-flex'><div id=a>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | a 1:0+80 | e 1:80+10"},
      {"f4 33: orthogonal container",
          "<div  style='height:50px;'></div><div id=f style='display:flex;writing-mode:vertical-rl;height:80px'><div id=a>X<br>X<br>X</div><div id=b>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+80 | a 1:0+10 | e 1:80+10"},
      {"f4 34: margin at the end, no room",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='margin-bottom:10px'><div  style='height:45px;" M "'></div></div><div id=i2><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+25 | i1 0:50+45 | i2 1:5+20 | e 1:25+10"},
      {"f4 35: margin at the end, block",
          "<div  style='height:50px;'></div><div id=f><div id=i1 style='margin-bottom:10px'><div  style='height:45px;" M "'></div></div><div id=i2><div  style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+20 | i1 0:50+45 | i2 1:0+20 | e 1:20+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// The same on pages of 400px, where Firefox takes forced breaks too.
TEST(FlexBreak, OnPages) {
  const Case rows[] = {
      {"p1 1: column, before 2nd",
          "<div id=f style='display:flex;flex-direction:column;'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+200 | i1 0:0+100 | i2 1:0+100 | i3 1:100+100 | e 1:200+10"},
      {"p1 2: column, before 1st",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='break-before:page;'><div id=n1 style='height:100px;" M "'></div></div><div id=i2><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+200 | i1 1:0+100 | i2 1:100+100 | e 1:200+10"},
      {"p1 3: column, after last",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-after:page'><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+200 | i1 0:50+100 | i2 0:150+100 | e 1:0+10"},
      {"p1 4: rows, before 2nd line",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:300px;'><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='width:300px;break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3 style='width:300px;'><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+200 | i1 0:0+100 | i2 1:0+100 | i3 1:100+100 | e 1:200+10"},
      {"p1 5: rows, before the 2nd item of line 2",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:300px;'><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='width:150px'><div id=n2 style='height:100px;" M "'></div></div><div id=i3 style='width:150px;break-before:page;'><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+100 | i1 0:0+100 | i2 1:0+100 | i3 1:0+100 | e 1:100+10"},
      {"p1 6: rows, before 1st line",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:300px;break-before:page;'><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='width:300px;'><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+200 | i1 1:0+100 | i2 1:100+100 | e 1:200+10"},
      {"p1 7: row, before 2nd item",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-before:page;'><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 | e 1:100+10"},
      {"p1 8: in an item of a row",
          "<div id=f style='display:flex;'><div id=i1><div id=p style='height:50px;" M "'></div><div id=q style='break-before:page;'><div  style='height:50px;" M "'></div></div></div><div id=i2><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+50 | i1 0:0+400 1:0+50 | p 0:0+50 | q 1:0+50 | i2 0:0+400 1:0+50 | e 1:50+10"},
      {"p1 9: in an item of a column",
          "<div id=f style='display:flex;flex-direction:column;'><div id=i1><div id=p style='height:50px;" M "'></div><div id=q style='break-before:page;'><div  style='height:50px;" M "'></div></div></div><div id=i2><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+150 | i1 0:0+400 1:0+50 | p 0:0+50 | q 1:0+50 | i2 1:50+100 | e 1:150+10"},
      {"p1 10: column gap 40, forced",
          "<div id=f style='display:flex;flex-direction:column;gap:40px'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+240 | i1 0:0+100 | i2 1:0+100 | i3 1:140+100 | e 1:240+10"},
      {"p1 11: column 1000 high, forced",
          "<div id=f style='display:flex;flex-direction:column;height:1000px'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+400 2:0+200 | i1 0:0+100 | i2 1:0+100 | i3 1:100+100 | e 2:200+10"},
      {"p1 12: column 1000 high, forced, end",
          "<div id=f style='display:flex;flex-direction:column;height:1000px;justify-content:flex-end'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+400 2:0+200 | i1 1:300+100 | i2 2:0+100 | i3 2:100+100 | e 2:200+10"},
      {"p1 13: wrap-reverse, before 2nd",
          "<div id=f style='display:flex;flex-wrap:wrap-reverse'><div id=i1 style='width:300px;'><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='width:300px;break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3 style='width:300px;'><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+200 | i1 1:100+100 | i2 1:0+100 | i3 0:0+100 | e 1:200+10"},
      {"p1 14: column-reverse, before 2nd",
          "<div id=f style='display:flex;flex-direction:column-reverse'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='break-before:page;'><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+400 1:0+200 | i1 1:100+100 | i2 1:0+100 | i3 0:0+100 | e 1:200+10"},
      {"p1 15: column 1000, space-between",
          "<div  style='height:200px;'></div><div id=f style='display:flex;flex-direction:column;height:1000px;justify-content:space-between'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+400 2:0+400 | i1 0:200+100 | i2 1:0+100 | i3 2:0+100 | e 3:0+10"},
      {"p1 16: rows 1000, center",
          "<div  style='height:200px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:1000px;align-content:center'><div id=i1 style='width:300px;'><div id=n1 style='height:100px;" M "'></div></div><div id=i2 style='width:300px;'><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+400 2:0+400 3:0+200 | i1 2:0+100 | i2 2:100+100 | e 3:200+10"},
      {"p1 17: gap 40, break in it",
          "<div  style='height:280px;'></div><div id=f style='display:flex;flex-direction:column;gap:40px'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:280+120 1:0+240 | i1 0:280+100 | i2 1:0+100 | i3 1:140+100 | e 1:240+10"},
      {"p1 18: margin at the break",
          "<div  style='height:200px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='margin-bottom:80px'><div id=n1 style='height:160px;" M "'></div></div><div id=i2 style='margin-top:80px'><div id=n2 style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+200 | i1 0:200+160 | i2 1:120+80 | e 1:200+10"},
      {"p1 19: column clone",
          "<div  style='height:200px;'></div><div id=f style='display:flex;flex-direction:column;box-decoration-break:clone;border:20px solid'><div id=i1><div id=n1 style='height:100px;" M "'></div></div><div id=i2><div id=n2 style='height:100px;" M "'></div></div><div id=i3><div id=n3 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+240 | i1 0:220+100 | i2 1:20+100 | i3 1:120+100 | e 1:240+10"},
      {"p1 20: item clone",
          "<div  style='height:200px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1 style='box-decoration-break:clone;border:20px solid'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2><div id=n2 style='height:100px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:200+200 1:0+400 2:0+100 | i1 0:200+200 1:0+400 2:0+80 | i2 2:0+100 | e 2:100+10"},
      {"p1 21: monolith of 600",
          "<div  style='height:200px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i1><div id=n1 style='height:600px;" M "'></div></div><div id=i2><div id=n2 style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+400 2:0+280 | i1 1:0+400 2:0+200 | i2 2:200+80 | e 2:280+10"},
      {"p1 22: monolith of 600 in a row",
          "<div  style='height:200px;'></div><div id=f style='display:flex;'><div id=i1><div id=n1 style='height:600px;" M "'></div></div><div id=i2><div id=n2 style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+400 2:0+200 | i1 1:0+400 2:0+200 | i2 1:0+400 2:0+200 | e 2:200+10"},
  };
  for (const Case & k : rows) {
    compare(k, 400, GLAY_FRAGMENTATION_PAGE);
  }
}

struct Laid {
  const char * name;
  std::string body, want;
  int32_t (*width)(size_t) = nullptr;
  bool pages = false;
};

void check(const Laid & k) {
  Flow f(k.body, kFlex);
  Rooms in;
  if (k.width) {
    in.width = k.width;
  }
  in.kind = k.pages ? GLAY_FRAGMENTATION_PAGE : GLAY_FRAGMENTATION_COLUMN;
  const Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
  EXPECT_EQ(places_of(f, b, k.want), k.want) << k.name;
  EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
}

std::string box(int high, const std::string & id = "", const std::string & style = "") {
  return "<div" + (id.empty() ? "" : " id=" + id) + " style='height:" + std::to_string(high) + "px;" + style + "'></div>";
}

std::string flex(const std::string & style, const std::string & items) {
  return "<div id=f style='display:flex;" + style + "'>" + items + "</div>";
}

// `margin-break: discard` cuts the margins that adjoin a break; `auto` and `keep` are the same here.
TEST(FlexBreak, DiscardedMargins) {
  const std::string d = "margin-break:discard;", col = "flex-direction:column";
  const Laid rows[] = {
      {"below a column's item", box(50) + flex(col, box(40, "a", d + "margin-bottom:30px;contain:size") + box(20, "b", "contain:size")) + box(10, "e"),
          "f 0:50+50 1:0+20 | a 0:50+40 | b 1:0+20 | e 1:20+10"},
      {"kept", box(50) + flex(col, box(40, "a", "margin-break:keep;margin-bottom:30px;contain:size") + box(20, "b", "contain:size")) + box(10, "e"),
          "f 0:50+50 1:0+40 | a 0:50+40 | b 1:20+20 | e 1:40+10"},
      {"above a column's item", box(50) + flex(col, box(40, "a", "contain:size") + box(20, "b", d + "margin-top:30px;contain:size")) + box(10, "e"),
          "f 0:50+50 1:0+20 | a 0:50+40 | b 1:0+20 | e 1:20+10"},
      {"above an item in a line", box(50) + flex("flex-wrap:wrap", box(40, "a", "width:100%;contain:size") + box(20, "b", d + "margin-top:30px;width:100%;contain:size")) + box(10, "e"),
          "f 0:50+50 1:0+40 | a 0:50+40 | b 1:0+20 | e 1:40+10"},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// An item that has no room goes on alone where a margin is above it, however small, and its line and the container stay (both pinned
// browsers). Without one its line moves (Chromium; Firefox leaves the items that fit).
TEST(FlexBreak, AnItemUnderAMarginGoesOnAlone) {
  const std::string w = "width:40px;contain:size;";
  const Laid rows[] = {
      {"alone in the container", box(50) + flex("", box(40, "c", w + "margin-top:30px")) + box(10, "e"),
          "f 0:50+50 1:0+40 | c 1:0+40 | e 1:40+10"},
      {"beside one that fits", box(50) + flex("", box(20, "b", w) + box(90, "c", w + "margin-top:1px")) + box(10, "e"),
          "f 0:50+50 1:0+90 | b 0:50+20 | c 1:0+90 | e 1:90+10"},
      {"in the second line", box(50) + flex("flex-wrap:wrap", box(20, "a", "width:100%;contain:size") + box(20, "b", w) + box(20, "c", w + "margin-top:20px")) + box(10, "e"),
          "f 0:50+50 1:0+20 | a 0:50+20 | b 0:70+20 | c 1:0+20 | e 1:20+10"},
      {"no margin", box(50) + flex("", box(20, "b", w) + box(60, "c", w)) + box(10, "e"),
          "f 1:0+60 | b 1:0+20 | c 1:0+60 | e 1:60+10"},
      {"beside one without a margin that has no room", box(50) + flex("", box(40, "c", w + "margin-top:30px") + box(60, "b", w)) + box(10, "e"),
          "f 1:0+70 | c 1:30+40 | b 1:0+60 | e 1:70+10"},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// Of web-platform-tests' css-break/flexbox, in columns 50px (021: 100px) wide.
TEST(FlexBreak, PagesOfTheTestSuite) {
  const std::string always = "contain:size;width:100%;break-before:always;";
  const Laid rows[] = {
      {"multi-line-row 046: a percentage of a stretched item", "<div style='width:50px'>" + flex("flex-wrap:wrap;min-height:200px",
           "<div id=a style='flex:0.5;width:50px'></div><div id=b style='flex:0.5'><div style='height:200%;width:50px'></div></div>") + "</div>",
          "f 0:0+100 1:0+100 2:0+0 3:0+0 | a 0:0+100 1:0+100 | b 0:0+100 1:0+100 2:0+0 3:0+0"},
      {"single-line-row 026: the same in one line", "<div style='width:50px'>" + flex("min-height:200px", "<div id=a style='flex:1'><div style='height:200%'></div></div>") + "</div>",
          "f 0:0+100 1:0+100 2:0+0 3:0+0 | a 0:0+100 1:0+100 2:0+0 3:0+0"},
      {"f11 18: 50% of it", "<div style='width:50px'>" + flex("min-height:200px", "<div id=a style='flex:1'><div id=c style='height:50%'></div></div>") + "</div>",
          "f 0:0+100 1:0+100 | a 0:0+100 1:0+100 | c 0:0+100"},
      {"f11 20: 200% of an item that ends with the fragmentainer", "<div style='width:50px'>" + flex("min-height:100px", "<div id=a style='flex:1'><div id=c style='height:200%'></div></div>") + "</div>",
          "f 0:0+100 1:0+0 | a 0:0+100 1:0+0 | c 0:0+100 1:0+100"},
      // The line is no longer than the container's `max-height` (CSS Flexbox 1, 9.4, step 8), and the item is as long as the line (step 11).
      {"f11 21: 300 in a line of at most 120", flex("max-height:120px", "<div id=a style='flex:1'><div id=c style='height:300px'></div></div>"),
          "f 0:0+100 1:0+20 2:0+0 | a 0:0+100 1:0+20 2:0+0 | c 0:0+100 1:0+100 2:0+100"},
      {"single-line-row 021: nothing at the end", box(100) + flex("", "<div id=a></div>"), "f 0:100+0 | a 0:100+0"},
      {"single-line-column 002: an item that overflows", flex("flex-direction:column;height:200px;width:50px",
           "<div id=a style='height:10px'><div style='height:10px'></div><div style='height:10px'></div><div style='height:180px'></div></div><div id=b style='height:10px'><div style='height:10px'></div></div>"),
          "f 0:0+100 1:0+100 | a 0:0+10 1:0+0 | b 0:10+10"},
      {"multi-line-row 067: forced breaks and a gap", flex("flex-wrap:wrap;row-gap:100px", box(50, "a", always) + box(50, "b", always + "break-after:avoid;") + box(50, "c", always) + box(50, "d", always)),
          "f 0:0+100 1:0+100 2:0+100 3:0+50 | a 0:0+50 | b 1:0+50 | c 2:0+50 | d 3:0+50"},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// The break values of the items at the container's ends are the container's, where only layout finds which they are too.
TEST(FlexBreak, BreakValuesAtTheEnds) {
  const std::string w = "width:100%;contain:size;", b = "break-before:column;", a = "break-after:column;";
  const Laid rows[] = {
      {"in a block, the second item of the first line that is wrapped to", box(20) + "<div id=o>" + flex("flex-wrap:wrap", box(30, "a", "width:40px") + box(30, "b", b + "width:40px") + box(30, "c", w)) + "</div>" + box(10, "e"),
          "o 1:0+60 | f 1:0+60 | a 1:0+30 | b 1:0+30 | c 1:30+30 | e 1:60+10"},
      {"after the last line, in a block", box(20) + "<div id=o>" + flex("flex-wrap:wrap", box(30, "a", w) + box(30, "b", a + "width:40px") + box(30, "c", "width:40px")) + "</div>" + box(10, "e"),
          "o 0:20+60 | f 0:20+60 | a 0:20+30 | b 0:50+30 | c 0:50+30 | e 1:0+10"},
      {"order: the last in the document is the first", box(20) + flex("flex-direction:column", box(30, "a", "contain:size") + box(30, "b", b + "order:-1")) + box(10, "e"),
          "f 1:0+60 | a 1:30+30 | b 1:0+30 | e 1:60+10"},
      {"order: the first in the document is not", box(20) + flex("flex-direction:column", box(30, "a", b + "order:1") + box(30, "b", "contain:size")) + box(10, "e"),
          "f 0:20+80 1:0+30 | a 1:0+30 | b 0:20+30 | e 1:30+10"},
      {"avoided after a line, taken before the container", box(20) + box(50, "p") + flex("", box(20, "a", "break-before:avoid;contain:size") + box(40, "b", "contain:size")) + box(10, "e"),
          "p 1:0+50 | f 1:50+40 | a 1:50+20 | b 1:50+40 | e 1:90+10"},
      {"a collapsed item asks for nothing", box(20) + flex("", box(30, "a", "contain:size") + box(30, "b", b + "visibility:collapse")) + box(10, "e"),
          "f 0:20+30 | a 0:20+30 | e 0:50+10"},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// "If the first fragment of the flex container is not at the top of the page, and none of its flex items fit in the remaining space on the
// page, the entire fragment is moved to the next page" (CSS Flexbox 1, "Fragmenting Flex Layout"). Both pinned browsers leave a container
// whose block size is given and has room where it is all the same, and its first item with it, as what begins a block of such a size. For
// an item beside the first, in its line or in another line of a column, Firefox stays, and Chromium moves the container: where none
// fits that is the sentence, and where some do the text is silent, so it is Chromium's answer that is expected.
TEST(FlexBreak, AGivenHeightHoldsItsFirstItem) {
  const Case rows[] = {
      {"f8 1: wrap 25, 1st 80, 2nd 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:75+10"},
      {"f8 2: wrap 50 (all there is), 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:50px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 1:0+10"},
      {"f8 3: wrap 51, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:51px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+51 2:0+0 | i1 1:0+80 | i2 2:0+80 | e 1:51+10"},
      {"f8 4: wrap auto, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+80 | i1 1:0+80 | i2 2:0+80 | e 2:80+10"},
      {"f8 5: wrap max-height 25, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;max-height:25px'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:75+10"},
      {"f8 6: wrap min-height 25, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;min-height:25px'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+80 | i1 1:0+80 | i2 2:0+80 | e 2:80+10"},
      {"f8 7: wrap 25, 150 only",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:150px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+150 | e 0:75+10"},
      {"f8 8: wrap 25, 80 only",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+80 | e 0:75+10"},
      {"f8 9: wrap 25, 30, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 0:50+30 | i2 1:0+80 | e 0:75+10"},
      {"f8 10: wrap 0, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:0px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+0 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:50+10"},
      {"f8 11: wrap 25 and border 5, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;border:5px solid'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+35 1:0+0 | i1 0:55+80 | i2 1:0+80 | e 0:85+10"},
      {"f8 12: wrap 45 and border 5, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:45px;border:5px solid'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+55 2:0+0 | i1 1:5+80 | i2 2:0+80 | e 1:55+10"},
      {"f8 13: nowrap 25, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+25 | e 0:75+10"},
      {"f8 14: nowrap 25, 150",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;'><div id=i1 style='width:60px;'><div style='height:150px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+25 | e 0:75+10"},
      {"f8 15: nowrap 51, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:51px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+51 | i1 1:0+51 | e 1:51+10"},
      {"f8 16: nowrap 25, 80 and 20",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+25 | i2 0:50+25 | e 0:75+10"},
      {"f8 17: nowrap 25, 80 and 20, end",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;align-items:end'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:-5+80 | i2 0:55+20 | e 0:75+10"},
      {"f8 18: column 25, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:25px;'><div id=i1 style='width:60px;flex:none'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;flex:none'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:75+10"},
      {"f8 19: column 51, 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:51px;'><div id=i1 style='width:60px;flex:none'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;flex:none'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+51 2:0+0 | i1 1:0+80 | i2 2:0+80 | e 1:51+10"},
      {"f8 20: column wrap 25, 80 | 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | i1 1:0+80 | i2 1:0+80 | e 1:25+10"},
      {"f8 21: a block of 25, 80, 80",
          "<div style='height:50px;'></div><div id=f style='height:25px'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:75+10"},
      {"f8 22: a block of 51, 80, 80",
          "<div style='height:50px;'></div><div id=f style='height:51px'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+51 2:0+0 | i1 1:0+80 | i2 2:0+80 | e 1:51+10"},
      {"f8 23: wrap 25, item is the monolith",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px'><div id=i1 style='contain:size;width:60px;height:80px'></div><div id=i2 style='contain:size;width:60px;height:80px'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:75+10"},
      {"f8 24: nowrap 25, item is the monolith",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px'><div id=i1 style='contain:size;width:60px;height:80px'></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+80 | e 0:75+10"},
      {"f8 25: wrap 25, avoid inside the 1st, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px'><div id=i1 style='width:60px;break-inside:avoid'><div style='height:40px;'></div><div style='height:40px;'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 2:0+0 | i1 1:0+80 | i2 2:0+80 | e 1:25+10"},
      {"f8 26: wrap 25, text 8 in the 1st, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 2:0+0 | i1 0:50+50 1:0+30 | i2 2:0+80 | e 0:75+10"},
      {"f8 27: wrap 25 in a block, 80, 80",
          "<div style='height:50px;'></div><div id=b><div id=f style='display:flex;flex-wrap:wrap;height:25px'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "b 0:50+25 1:0+0 | f 0:50+25 1:0+0 | i1 0:50+80 | i2 1:0+80 | e 0:75+10"},
      {"f8 28: wrap 25, 1st margin 60",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;margin-top:60px'><div style='height:20px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | i1 1:10+20 | i2 1:30+20 | e 0:75+10"},
      {"f8 29: wrap 25, two in line 1, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=a style='width:30px'><div style='height:20px;" M "'></div></div><div id=b style='width:30px'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 2:0+0 | a 1:0+80 | b 1:0+80 | i3 2:0+80 | e 1:25+10"},
      {"f9 1: line of 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 2:0+0 | a 1:0+80 | b 1:0+80 | i3 2:0+80 | e 1:25+10"},
      {"f9 2: line of 80, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;align-items:start;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 2:0+0 | a 1:0+80 | b 1:0+80 | i3 2:0+80 | e 1:25+10"},
      {"f9 3: line of 20, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;align-items:start;'><div id=a style='width:30px;'><div style='height:20px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 2:0+0 | a 1:0+20 | b 1:0+80 | i3 2:0+80 | e 1:25+10"},
      {"f9 4: line of 80, 20, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;align-items:start;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'><div style='height:20px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | a 0:50+80 | b 0:50+20 | i3 1:0+80 | e 0:75+10"},
      {"f9 5: line of 80, empty",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | a 0:50+80 | b 0:50+50 | i3 1:0+80 | e 0:75+10"},
      {"f9 6: line of 80, empty, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;align-items:start;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | a 0:50+80 | b 0:50+0 | i3 1:0+80 | e 0:75+10"},
      {"f9 8: line of 80 alone, 30 wide",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | a 1:0+80 | i3 1:0+80 | e 1:25+10"},
      {"f9 9: nowrap 25: 80, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;align-items:start;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | a 1:0+80 | b 1:0+80 | e 1:25+10"},
      {"f9 10: nowrap 25: 20, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;align-items:start;'><div id=a style='width:30px;'><div style='height:20px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | a 1:0+20 | b 1:0+80 | e 1:25+10"},
      {"f9 11: nowrap 25: 80, 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px;'><div id=a style='width:30px;'><div style='height:80px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | a 0:50+25 | b 0:50+25 | e 0:75+10"},
      {"f9 12: line of text 8, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;align-items:start;'><div id=a style='width:30px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 2:0+0 | a 1:0+80 | b 1:0+80 | i3 2:0+80 | e 1:25+10"},
      {"f9 13: line of text 8, text 3, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px;align-items:start;'><div id=a style='width:30px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='width:30px;'>X<br>X<br>X</div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 2:0+0 | a 0:50+50 1:0+30 | b 0:50+30 | i3 2:0+80 | e 0:75+10"},
      {"f9 14: auto: line of 20, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;align-items:start;'><div id=a style='width:30px;'><div style='height:20px;" M "'></div></div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+80 | a 1:0+20 | b 1:0+80 | i3 2:0+80 | e 2:80+10"},
      {"f9 15: auto: line of text 8, 80, start",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;align-items:start;'><div id=a style='width:30px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=b style='width:30px;'><div style='height:80px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+80 | a 1:0+80 | b 1:0+80 | i3 2:0+80 | e 2:80+10"},
      {"f9 16: column wrap 25: 80 alone",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;flex:none'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+80 | e 0:75+10"},
      {"f9 17: column wrap 25: 20 | 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:20px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | i1 1:0+20 | i2 1:0+80 | e 1:25+10"},
      {"f9 18: column wrap 25: 80 | 20",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 | i1 0:50+80 | i2 0:50+20 | e 0:75+10"},
      {"f9 19: column wrap 25: text 8 | 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i2 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | i1 1:0+80 | i2 1:0+80 | e 1:25+10"},
      {"f9 20: column wrap 25: 80 with 20 | 80",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:25px;'><div id=i1 style='width:60px;height:5px;flex:none'><div style='height:80px;" M "'></div></div><div id=i2 style='width:60px;height:5px;flex:none'><div style='height:20px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | i1 1:0+5 | i2 1:5+5 | i3 1:0+80 | e 1:25+10"},
      {"f9 21: nowrap 25: two items that are the monoliths",
          "<div style='height:50px;'></div><div id=f style='display:flex;height:25px'><div id=a style='contain:size;width:30px;height:80px'></div><div id=b style='contain:size;width:30px;height:80px'></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+25 | a 1:0+80 | b 1:0+80 | e 1:25+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// What the lines of a container in an item ask of the points before and after it, which nobody knows before it is laid out: "break values
// applied to children at the start/end of a parent are propagated to the parent" (CSS Fragmentation 4, "Break Propagation"), and by CSS
// Flexbox 1 from items to their line, and from the first and last line to the container. As Chromium; Firefox has no forced breaks to
// columns (Mozilla 1840944, "Implement break-before: column and break-after: column", open). In 31 Chromium stretches the lines of the
// inner container over the space that the break leaves; they are aligned as if there were none (csswg-drafts 6812).
TEST(FlexBreak, AnItemsLayoutAsksForBreaks) {
  const Case rows[] = {
      {"f8 30: inner: break-after on its last",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:column'><div style='height:30px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | n 0:0+60 | a 0:0+30 | b 0:30+30 | i3 1:0+30 | e 1:30+10"},
      {"f8 31: inner: break-after on its 1st of 2 lines",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-after:column'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | n 0:0+100 1:0+30 | a 0:0+30 | b 1:0+30 | i3 1:30+30 | e 1:60+10"},
      {"f8 32: inner: break-before on its 1st, line 2",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-before:column'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:30px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+60 | i3 0:0+30 | n 1:0+60 | a 1:0+30 | b 1:30+30 | e 1:60+10"},
      {"f8 33: inner: break-before on its 1st, line 1",
          "<div style='height:20px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-before:column'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+90 | n 1:0+60 | a 1:0+30 | b 1:30+30 | i3 1:60+30 | e 1:90+10"},
      {"f8 34: inner beside another: break-after",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;width:60px;width:30px'><div id=a style='width:60px;break-after:column;width:30px'><div style='height:30px;" M "'></div></div></div><div id=b style='width:30px'><div style='height:30px;" M "'></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | n 0:0+30 | a 0:0+30 | b 0:0+30 | i3 1:0+30 | e 1:30+10"},
      {"f8 35: inner beside another: break-before, line 2",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:30px'><div style='height:30px;" M "'></div></div><div id=n style='display:flex;flex-wrap:wrap;width:60px;width:30px'><div id=a style='width:60px;break-before:column;width:30px'><div style='height:30px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | i3 0:0+30 | b 0:0+30 | n 1:0+30 | a 1:0+30 | e 1:30+10"},
      {"f8 36: inner in a column: break-after",
          "<div id=f style='display:flex;flex-direction:column;'><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-after:column'><div style='height:30px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | n 0:0+30 | a 0:0+30 | i3 1:0+30 | e 1:30+10"},
      {"f8 37: inner in a column: break-before",
          "<div id=f style='display:flex;flex-direction:column;'><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-before:column'><div style='height:30px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | i3 0:0+30 | n 1:0+30 | a 1:0+30 | e 1:30+10"},
      {"f8 38: inner in a wrapping column: break-after",
          "<div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:90px'><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-after:column'><div style='height:30px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+90 1:0+0 | n 0:0+30 | a 0:0+30 | i3 1:0+30 | e 0:90+10"},
      {"f8 39: inner in a block in an item: break-after",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='width:60px;'><div><div id=p style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-after:column'><div style='height:30px;" M "'></div></div></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+30 | n 0:0+30 | p 0:0+30 | a 0:0+30 | i3 1:0+30 | e 1:30+10"},
      {"f8 40: inner, last line: break-after leaves the outer",
          "<div style='height:10px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;break-after:column'><div style='height:30px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:10+60 | i3 0:10+30 | n 0:40+30 | a 0:40+30 | e 1:0+10"},
      {"f8 41: inner lower by center: break-before, line 2",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:30px'><div style='height:60px;" M "'></div></div><div id=n style='display:flex;flex-wrap:wrap;width:60px;width:30px;align-self:center'><div id=a style='width:60px;break-before:column;width:30px'><div style='height:20px;" M "'></div></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+100 1:0+20 | i3 0:0+60 | b 0:0+60 | n 1:0+20 | a 1:0+20 | e 1:20+10"},
      {"f8 42: inner avoid after, after 60",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:avoid'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"an avoided break after the last line of a container in a column: the break before it is better",
          "<div style='height:20px;'></div><div id=f style='display:flex;flex-direction:column'><div id=o style='height:20px;" M "'></div><div id=n style='display:flex;flex-wrap:wrap;width:60px'><div id=a style='width:60px;break-after:avoid'><div style='height:30px;" M "'></div></div></div><div id=i style='height:60px;contain:size'></div></div>",
          "f 0:20+80 1:0+90 | o 0:20+20 | n 1:0+30 | a 1:0+30 | i 1:30+60"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Neither pinned browser goes back into a line, or into what is in it, where the break after it is avoided; Chromium does into an item of a
// column, and into a container in a block.
TEST(FlexBreak, NoPointInALineIsGoneBackTo) {
  const Case rows[] = {
      {"f10 1: n of 2 lines, i3 avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;break-before:avoid;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 2: n avoids itself",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;;width:60px;break-after:avoid;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 3: its last avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:avoid;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 4: block of 2, i3 avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;break-before:avoid;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 5: block of 2, its last avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:avoid;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 6: n is a column, i3 avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-direction:column;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;break-before:avoid;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 7: n is a column, its last avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=n style='display:flex;flex-direction:column;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:avoid;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+30 | n 0:40+50 | a 0:40+30 | b 0:70+20 | i3 1:0+30 | e 1:30+10"},
      {"f10 8: in a column: n, i3 avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;break-before:avoid;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+50 | n 0:40+60 1:0+20 | a 0:40+30 | b 1:0+20 | i3 1:20+30 | e 1:50+10"},
      {"f10 9: in a column: n, its last avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:avoid;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+50 | n 0:40+60 1:0+20 | a 0:40+30 | b 1:0+20 | i3 1:20+30 | e 1:50+10"},
      {"f10 10: in a column: block, i3 avoids",
          "<div style='height:40px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=n style='width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;break-before:avoid;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:40+60 1:0+50 | n 0:40+60 1:0+20 | a 0:40+30 | b 1:0+20 | i3 1:20+30 | e 1:50+10"},
      {"f10 11: in a block: n, i3 avoids",
          "<div style='height:40px;'></div><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;break-before:avoid;'><div style='height:30px;" M "'></div></div><div id=e style='height:10px;'></div>",
          "n 0:40+60 1:0+20 | a 0:40+30 | b 1:0+20 | i3 1:20+30 | e 1:50+10"},
      {"f10 12: in a block: n, its last avoids",
          "<div style='height:40px;'></div><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div><div id=b style='width:60px;break-after:avoid;'><div style='height:20px;" M "'></div></div></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div><div id=e style='height:10px;'></div>",
          "n 0:40+60 1:0+20 | a 0:40+30 | b 1:0+20 | i3 1:20+30 | e 1:50+10"},
      {"f10 13: in a column: two items, 2nd avoided after by its last, before is free",
          "<div style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=o style='height:20px;'></div><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;break-after:avoid;'><div style='height:30px;" M "'></div></div></div><div id=i style='height:60px;contain:size'></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+90 | o 0:20+20 | n 1:0+30 | a 1:0+30 | i 1:30+60 | e 1:90+10"},
      {"f10 14: the same, i avoids",
          "<div style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=o style='height:20px;'></div><div id=n style='display:flex;flex-wrap:wrap;;width:60px;'><div id=a style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=i style='height:60px;contain:size;break-before:avoid;'></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+90 | o 0:20+20 | n 1:0+30 | a 1:0+30 | i 1:30+60 | e 1:90+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// A line that ends past the fragmentainer with what overflows it there: the next line begins the next fragmentainer, and an item that was
// stretched to the line, and has no more in it, ends here (in Chromium with a fragment of no height more; Firefox stretches it on).
// In 20 its text goes on, and it is as long as the line, 30 more; Chromium does not stretch it, and has the next line at the end of its text.
TEST(FlexBreak, ALineEndsWithWhatOverflowsInIt) {
  const Case rows[] = {
      {"f10 15: at the start: 120 beside empty, then 30",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:30px'><div style='height:120px;" M "'></div></div><div id=b style='width:30px'></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+120 1:0+30 | a 0:0+120 | b 0:0+100 | i3 1:0+30 | e 1:30+10"},
      {"f10 16: at the start: 120 beside empty, start",
          "<div id=f style='display:flex;flex-wrap:wrap;align-items:start'><div id=a style='width:30px'><div style='height:120px;" M "'></div></div><div id=b style='width:30px'></div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+120 1:0+30 | a 0:0+120 | b 0:0+0 | i3 1:0+30 | e 1:30+10"},
      {"f10 17: at the start: 120 beside text 3, then 30",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:30px'><div style='height:120px;" M "'></div></div><div id=b style='width:30px'>X<br>X<br>X</div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+120 1:0+30 | a 0:0+120 | b 0:0+100 | i3 1:0+30 | e 1:30+10"},
      {"f10 18: at the start: 120 beside text 11, then 30",
          "<div id=f style='display:flex;flex-wrap:wrap;'><div id=a style='width:30px'><div style='height:120px;" M "'></div></div><div id=b style='width:30px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i3 style='width:60px;'><div style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+120 1:0+50 | a 0:0+120 | b 0:0+100 1:0+20 | i3 1:20+30 | e 1:50+10"},
      {"f10 19: height 25: 80 beside text 3",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px'><div id=a style='width:30px'><div style='height:80px;" M "'></div></div><div id=b style='width:30px'>X<br>X<br>X</div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 | a 0:50+80 | b 0:50+50 | i3 1:0+80 | e 0:75+10"},
      {"f10 20: height 25: 80 beside text 7",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;height:25px'><div id=a style='width:30px'><div style='height:80px;" M "'></div></div><div id=b style='width:30px'>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=i3 style='width:60px;'><div style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+25 1:0+0 2:0+0 | a 0:50+80 | b 0:50+50 1:0+30 | i3 2:0+80 | e 0:75+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// In a fragmentainer of another width the sizes are found again; a line that has begun keeps its items.
TEST(FlexBreak, OtherWidthsLater) {
  const std::string half = "width:40px;contain:size;";
  auto narrower = [](size_t i) { return i ? 60 * 64 : 100 * 64; };
  auto wider = [](size_t i) { return i ? 100 * 64 : 60 * 64; };
  const Laid rows[] = {
      {"two in a line, then one", box(50) + flex("flex-wrap:wrap", box(40, "a", half) + box(40, "b", half) + box(40, "c", half) + box(40, "d", half)) + box(10, "e"),
          "f 0:50+50 1:0+80 | a 0:50+40 | b 0:50+40 | c 1:0+40 | d 1:40+40 | e 1:80+10", narrower},
      {"one in a line, then two", box(50) + flex("flex-wrap:wrap", box(40, "a", half) + box(40, "b", half) + box(40, "c", half) + box(40, "d", half)) + box(10, "e"),
          "f 0:50+50 1:0+80 | a 0:50+40 | b 1:0+40 | c 1:0+40 | d 1:40+40 | e 1:80+10", wider},
      {"a line that has begun", box(50) + flex("flex-wrap:wrap", "<div id=a style='width:40px'>" + times("X<br>", 10) + "</div><div id=b style='width:40px'>" + times("X<br>", 8) + "</div>" + box(20, "c", "width:30px;contain:size")) + box(10, "e"),
          "f 0:50+50 1:0+70 | a 0:50+50 1:0+50 | b 0:50+50 1:0+50 | c 1:50+20 | e 1:70+10", narrower},
      {"wrap-reverse", box(50) + flex("flex-wrap:wrap-reverse", box(40, "a", half) + box(40, "b", half) + box(40, "c", half) + box(40, "d", half)) + box(10, "e"),
          "f 0:50+50 1:0+80 | a 1:40+40 | b 1:0+40 | c 0:50+40 | d 0:50+40 | e 1:80+10", narrower},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// What follows a column's item that repeats its edges begins as if it repeated none: over them, or above the fragment. What else
// makes the item longer moves it, and in a block, a table, a grid and between lines the repeated edges do too. As Chromium; Firefox
// has the same but where what follows breaks itself, for `widows`, and for a margin at the container's end.
TEST(FlexBreak, WhatFollowsAnItemThatRepeatsItsEdges) {
  const Case rows[] = {
      {"f5 5: column, clone 5",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+40 | i 0:50+50 1:0+100 2:0+30 | n 2:10+30 | e 2:40+10"},
      {"f5 6: column, clone 5, start only",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:0px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+45 | i 0:50+50 1:0+100 2:0+25 | n 2:15+30 | e 2:45+10"},
      {"f5 7: column, clone 5, end only",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:0px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+45 | i 0:50+50 1:0+100 2:0+25 | n 2:15+30 | e 2:45+10"},
      {"f5 8: column, clone padding",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;padding:5px 0'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+40 | i 0:50+50 1:0+100 2:0+30 | n 2:10+30 | e 2:40+10"},
      {"f5 9: column, clone 15",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+80 | i 0:50+50 1:0+100 2:0+80 | n 2:20+30 | e 2:80+10"},
      {"f5 10: column, clone 15, 11 lines: natural end before the last fragment",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+30 | e 2:50+10"},
      {"f5 12: column, clone 5, one break",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 | i 0:50+50 1:0+50 | n 1:40+30 | e 1:70+10"},
      {"f5 13: column, clone 5, three breaks",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+40 | i 0:50+50 1:0+100 2:0+100 3:0+40 | n 3:10+30 | e 3:40+10"},
      {"f5 15: column, border-box 150",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;box-sizing:border-box;height:150px'></div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | i 0:50+50 1:0+100 2:0+20 | n 2:0+30 | e 2:30+10"},
      {"f5 17: column, clone 5, a push",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'><div  style='height:30px;" M "'></div><div  style='height:60px;" M "'></div><div  style='height:10px;" M "'></div></div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | i 0:50+50 1:0+80 | n 1:70+30 | e 2:0+10"},
      {"f5 18: column, clone 5, a push in the 2nd",
          "<div  style='height:20px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<div  style='height:60px;" M "'></div><div  style='height:60px;" M "'></div></div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:20+80 1:0+100 2:0+80 | i 0:20+80 1:0+100 2:0+70 | n 2:50+30 | e 2:80+10"},
      {"f5 19: column, a cloned block in the item",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style=''><div id=q style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+60 | i 0:50+50 1:0+100 2:0+30 | q 0:50+50 1:0+100 2:0+30 | n 2:30+30 | e 2:60+10"},
      {"f5 20: column, a cloned block in the item, another after it",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style=''><div id=q style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=r style='height:10px;" M "'></div></div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+70 | i 0:50+50 1:0+100 2:0+40 | q 0:50+50 1:0+100 2:0+30 | r 2:30+10 | n 2:40+30 | e 2:70+10"},
      {"f5 21: column, gap 10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;gap:10px'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+30 | n 2:20+30 | e 2:50+10"},
      {"f5 23: column, two cloned",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=j style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+90 | i 0:50+50 1:0+100 2:0+30 | j 2:10+90 3:0+70 | n 3:60+30 | e 3:90+10"},
      {"f5 24: column, clone 5, text after",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i 0:50+50 1:0+100 2:0+30 | n 2:10+90 | e 3:0+10"},
      {"f5 25: column, container of clone alone",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'><div id=i style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+60 | i 0:55+40 1:5+90 2:5+20 | n 2:25+30 | e 2:60+10"},
      {"f5 34: row: a sibling as long as the line",
          "<div  style='height:50px;'></div><div id=f style='display:flex;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:5px;border-bottom-width:5px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+30 | i 0:50+50 1:0+100 2:0+30 | n 0:50+50 1:0+100 2:0+30 | e 2:30+10"},
      {"f6 1: negative margin at the start of a column, no edges",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style='margin-top:-40px'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+20 | i 0:50+50 1:0+100 2:0+20 | n 2:-20+30 | e 2:20+10"},
      {"f6 3: clone 15, n of lines, from -10",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+60 | e 2:50+10"},
      {"f6 4: clone 15, n of lines, 14",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+30 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+110 3:0+30 | e 3:30+10"},
      {"f6 5: clone 15, n monolith 110",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:110px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+100 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+110 | e 3:0+10"},
      {"f6 8: clone 15, two after",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:5px;" M "'></div></div><div id=o style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+5 | o 2:-5+30 | e 2:50+10"},
      {"f6 9: clone 15, margin 8 on n",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style='margin-top:8px'><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-2+30 | e 2:50+10"},
      {"f6 10: clone 15, margin-bottom 8 on i",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;margin-bottom:8px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+58 | i 0:50+50 1:0+100 2:0+50 | n 2:-2+30 | e 2:58+10"},
      {"f6 11: clone 15, gap 5",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;gap:5px'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-5+30 | e 2:50+10"},
      {"f6 12: clone 15, the last",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=n style=''><div  style='height:10px;" M "'></div></div><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+70 | n 0:50+10 | i 1:0+100 2:0+70 | e 2:70+10"},
      {"f6 13: clone 15, height 120 of the container",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;height:120px'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+70 2:0+0 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+30 | e 1:70+10"},
      {"f6 14: reversed, clone 15 first by place",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column-reverse'><div id=n style=''><div  style='height:30px;" M "'></div></div><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | n 2:-10+30 | i 0:50+50 1:0+100 2:0+50 | e 2:50+10"},
      {"f6 15: a cloned table as item",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><table id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'><tr><td>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</td></tr></table><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+30 | e 2:50+10"},
      {"f6 16: a cloned flex item, a flex container itself",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;display:flex'><div>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+30 | e 2:50+10"},
      {"f6 17: clone 15, clipped container",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;overflow:clip'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style=''><div  style='height:30px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+50 | i 0:50+50 1:0+100 2:0+50 | n 2:-10+30 | e 2:50+10"},
      {"f6 20: clone 15, two lines of the column",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:190px;align-content:start'><div id=i style='box-decoration-break:clone;border:0 solid;border-top-width:15px;border-bottom-width:15px;width:40px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=n style='width:40px'><div  style='height:30px;" M "'></div></div><div id=o style='width:40px'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+90 | i 1:0+100 2:0+70 | n 2:40+30 | o 1:0+80 | e 2:90+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

// Every fragment has the gaps that are in it, which say which of the container's `columns` and `rows` they are.
std::string gaps_of(const std::string & body, size_t columns, size_t rows) {
  Flow f(body, kFlex);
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
            const GLAY_LogicalRect & r = gaps->gaps[x][k].rect;
            out += std::to_string(i) + (x ? "r" : "c") + std::to_string(gaps->gaps[x][k].number) + ":" + px(glay_unit_to_raw(r.offset.inline_offset)) + "," +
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

// The first item of one of its lines has no room: the container moves, whatever its other lines could have placed.
TEST(FlexBreak, AColumnMovesForOneOfItsLines) {
  const Case rows[] = {
      {"f7 1: text 11 | mono 80",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px;'><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+50 | i 1:0+100 2:0+20 | o 1:0+80 | e 2:50+10"},
      {"f7 2: mono 80 | text 11",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px;'><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+50 | o 1:0+80 | i 1:0+100 2:0+20 | e 2:50+10"},
      {"f7 3: mono 40, 80 | mono 80",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px;'><div id=i style='width:40px;'><div  style='height:40px;" M "'></div></div><div id=j style='width:40px;'><div  style='height:80px;" M "'></div></div><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+50 | i 1:0+40 | j 2:0+80 | o 1:0+80 | e 2:50+10"},
      {"f7 4: mono 40 | mono 80, height 100",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:100px;'><div id=i style='width:40px;'><div  style='height:40px;" M "'></div></div><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 | i 1:0+40 | o 1:0+80 | e 2:0+10"},
      {"f7 5: mono 80 | mono 40, height 100",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:100px;'><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div><div id=i style='width:40px;'><div  style='height:40px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 | o 1:0+80 | i 1:0+40 | e 2:0+10"},
      {"f7 6: text 11 | block 80",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px;'><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=o style='width:40px;'><div  style='height:80px;'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 | i 0:50+50 1:0+60 | o 0:50+50 1:0+30 | e 2:0+10"},
      {"f7 7: text 11 | mono 80, lower by justify",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px;justify-content:end;'><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:50+50 1:0+100 2:0+0 | i 1:0+100 2:0+20 | o 1:20+80 | e 2:0+10"},
      {"f7 8: text 11 | text 3 | mono 80",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px;'><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=p style='width:20px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+50 | i 1:0+100 2:0+20 | p 1:0+100 2:0+30 | o 1:0+80 | e 2:50+10"},
      {"f7 9: at the start: text 11 | mono 120",
          "<div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;height:150px'><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=o style='width:40px;'><div  style='height:120px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 0:0+120 1:0+30 | i 0:0+100 1:0+20 | o 0:0+120 | e 1:30+10"},
      {"f7 10: height auto, max 150",
          "<div  style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;align-content:start;max-height:150px'><div id=i style='width:40px;'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div><div id=o style='width:40px;'><div  style='height:80px;" M "'></div></div></div><div id=e style='height:10px;'></div>",
          "f 1:0+100 2:0+20 | i 1:0+100 2:0+20 | o 1:0+80 | e 2:20+10"},
  };
  for (const Case & k : rows) {
    check(Laid{k.name, k.body, k.want});
  }
}

// A container's part is as long as an item's in it that a monolith makes longer than the fragmentainer, also where that item goes on.
TEST(FlexBreak, APartIsAsLongAsWhatOverflowsIt) {
  const Case rows[] = {
      {"f12 1: a row: a monolith of 130 beside 15 lines",
          "<div id=f style='display:flex;'><div id=a style='flex:none;width:30px'><div style='height:130px;" M "'></div></div><div id=b style='flex:none;width:30px'>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+50 | a 0:0+130 1:0+50 | b 0:0+100 1:0+50 | e 1:50+10"},
      {"f12 2: a row: a monolith of 130 and 40 after it in one item",
          "<div id=f style='display:flex;'><div id=a style='flex:none;width:30px'><div id=p style='height:130px;" M "'></div><div id=q style='height:40px;" M "'></div></div><div id=b style='flex:none;width:30px'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+40 | a 0:0+130 1:0+40 | p 0:0+130 | q 1:0+40 | b 0:0+100 1:0+40 | e 1:40+10"},
      {"f12 3: a column: a monolith of 130 and 40 after it in one item",
          "<div id=f style='display:flex;flex-direction:column'><div id=a style='flex:none;width:30px'><div id=p style='height:130px;" M "'></div><div id=q style='height:40px;" M "'></div></div><div id=b style='flex:none;width:30px'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+70 | a 0:0+130 1:0+40 | p 0:0+130 | q 1:0+40 | b 1:40+30 | e 1:70+10"},
      {"f12 4: lines: a monolith of 130 and 40 after it, a line after",
          "<div id=f style='display:flex;flex-wrap:wrap'><div id=a style='width:100px'><div id=p style='height:130px;" M "'></div><div id=q style='height:40px;" M "'></div></div><div id=b style='flex:none;width:30px'>X<br>X<br>X</div></div><div id=e style='height:10px;'></div>",
          "f 0:0+130 1:0+70 | a 0:0+130 1:0+40 | p 0:0+130 | q 1:0+40 | b 1:40+30 | e 1:70+10"},
  };
  for (const Case & k : rows) {
    compare(k);
  }
}

TEST(FlexBreak, GapsKeepTheirNumbers) {
  const std::string rules = "gap:10px;column-rule:1px solid;row-rule:1px solid;", i = "width:40px;contain:size;";
  EXPECT_EQ(gaps_of(flex(rules + "flex-wrap:wrap", times(box(30, "", i), 10)), 5, 4),
      "0c0:40,0+10x30 0c1:40,40+10x30 0r0:0,30+100x10 1c2:40,0+10x30 1c3:40,40+10x30 1r2:0,30+100x10 2c4:40,0+10x30 ");
  EXPECT_EQ(gaps_of(flex(rules + "flex-direction:column", times(box(30, "", i), 5)), 0, 4), "0r0:0,30+100x10 1r2:0,30+100x10 ");
  EXPECT_EQ(gaps_of(flex(rules + "flex-direction:column-reverse", times(box(30, "", i), 5)), 0, 4), "0r3:0,30+100x10 1r1:0,30+100x10 ");
  EXPECT_EQ(gaps_of(flex(rules, "<div style='width:40px;height:150px'></div><div style='width:40px'></div>"), 1, 0), "0c0:40,0+10x100 1c0:40,0+10x50 ");
  // The rules of a line go with an item of it that no break divides past the fragmentainer, and are not drawn again below.
  EXPECT_EQ(gaps_of(flex(rules, box(130, "", i) + "<div style='width:40px'>" + box(70) + box(70) + "</div>"), 1, 0), "0c0:40,0+10x130 1c0:40,30+10x10 ");
}

// What no break divides reaches past the fragmentainer in one line of a column: the container's part is that long, and what follows in the
// other lines begins that much higher than the same place in the flow would have it (both pinned browsers, FOLLOWS-BROWSERS.md).
TEST(FlexBreak, AColumnLineGoesOnFromWhatAnotherOverflows) {
  const std::string col = "flex-direction:column;flex-wrap:wrap;gap:10px;align-content:start;", w = "width:40px;";
  const auto lines = [&](int high, int mono, int c) {
    return flex(col + "height:" + std::to_string(high) + "px", box(mono, "a", w + "contain:size") + box(105, "b", w) + box(c, "c", w) + box(105, "d", w));
  };
  const Laid rows[] = {
      {"past by 5", lines(220, 105, 105), "f 0:0+105 1:0+100 2:0+15 | a 0:0+105 | b 1:0+100 2:0+5 | c 0:0+100 1:0+5 | d 1:10+90 2:0+15"},
      {"past by 100, above the fragmentainer", lines(320, 200, 105), "f 0:0+200 1:0+100 2:0+20 | a 0:0+200 | b 1:0+100 2:0+5 | c 0:0+100 1:0+5 | d 1:-85+105"},
      {"past by 5, an item over three", lines(365, 105, 250), "f 0:0+105 1:0+100 2:0+100 3:0+60 | a 0:0+105 | c 0:0+100 1:0+100 2:0+50 | d 2:55+45 3:0+60"},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// A container goes back to a better break before a line or in the one item of a row, once a fragmentainer.
TEST(FlexBreak, GoesBackToABetterBreak) {
  const std::string col = "flex-direction:column", av = "break-before:avoid;contain:size;", m = "contain:size;";
  const Laid rows[] = {
      {"before an item before the avoided one", box(10) + flex(col, box(30, "a", m) + box(30, "b", m) + box(20, "c", av) + box(20, "d", av)) + box(10, "e"),
          "f 0:10+90 1:0+70 | a 0:10+30 | b 1:0+30 | c 1:30+20 | d 1:50+20 | e 1:70+10"},
      {"in an item before it", flex(col, "<div id=a>" + box(40, "p", m) + box(40, "q", m) + "</div>" + box(30, "b", av)) + box(10, "e"),
          "f 0:0+100 1:0+70 | a 0:0+100 1:0+40 | p 0:0+40 | q 1:0+40 | b 1:40+30 | e 1:70+10"},
      {"what follows the container avoids it", flex(col, box(40, "a", m) + box(40, "b", m)) + box(30, "e", av),
          "f 0:0+100 1:0+40 | a 0:0+40 | b 1:0+40 | e 1:40+30"},
      {"in one of two lines of a column", box(10) + flex(col + ";flex-wrap:wrap;height:150px;align-content:start", box(40, "a", m + "width:20px") + box(30, "b", m + "width:20px") +
          box(30, "c", av + "width:20px") + "<div id=d style='width:20px'>" + times("X<br>", 15) + "</div>") + box(10, "e"),
          "f 0:10+90 1:0+60 | a 0:10+40 | b 1:0+30 | c 1:30+30 | d 0:10+90 1:0+60 | e 1:60+10"},
  };
  for (const Laid & k : rows) {
    check(k);
  }
}

// An item whose margin puts it past the end is below as much of its line as a fragmentainer holds, also of what overflows that beside it. As
// both browsers.
TEST(FlexBreak, AMarginIsUsedUpByWhatOverflowsBesideIt) {
  const Case fives[] = {
      {"f15 9: column 5, margin 25, item 10, beside 20",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:25px'></div><div id=j style='" M "height:20px'></div></div>",
          "f 0:0+20 1:0+5 2:0+10 | i 2:0+10 | j 0:0+20"},
      {"f15 10: column 5, margin 25, item 10",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:25px'></div></div>",
          "f 0:0+5 1:0+5 2:0+5 3:0+5 4:0+5 5:0+10 | i 5:0+10"},
      {"f15 11: column 5, margin 50, item 10, beside 20",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:50px'></div><div id=j style='" M "height:20px'></div></div>",
          "f 0:0+20 1:0+5 2:0+5 3:0+5 4:0+5 5:0+5 6:0+5 7:0+10 | i 7:0+10 | j 0:0+20"},
  };
  for (const Case & k : fives) {
    compare(k, 5);
  }
  const Case twenties[] = {
      {"f15 13: column 20, margin 5, item 10, beside 20",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:5px'></div><div id=j style='" M "height:20px'></div></div>",
          "f 0:0+20 | i 0:5+10 | j 0:0+20"},
      {"f15 15: column 20, margin 25, item 10, beside 20",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:25px'></div><div id=j style='" M "height:20px'></div></div>",
          "f 0:0+20 1:0+15 | i 1:5+10 | j 0:0+20"},
      {"f15 16: column 20, margin 25, item 10",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:25px'></div></div>",
          "f 0:0+20 1:0+15 | i 1:5+10"},
      {"f15 17: column 20, margin 50, item 10, beside 20",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:50px'></div><div id=j style='" M "height:20px'></div></div>",
          "f 0:0+20 1:0+20 2:0+20 | i 2:10+10 | j 0:0+20"},
      {"f15 18: column 20, margin 50, item 10",
          "<div id=f style='display:flex;'><div id=i style='" M "height:10px;margin-top:50px'></div></div>",
          "f 0:0+20 1:0+20 2:0+20 | i 2:10+10"},
  };
  for (const Case & k : twenties) {
    compare(k, 20);
  }
}

// Items that end before what overflows them does: that goes on beside the rows.
TEST(FlexBreak, OverflowGoesOnBesideTheRows) {
  check({"a short item of a tall text", flex("flex-direction:column", "<div id=a style='height:30px;min-height:0;flex:none'><div id=p>" + times("X<br>", 25) + "</div></div>" + box(90, "b", "contain:size;flex:none")) + box(10, "e"),
      "f 0:0+100 1:0+90 2:0+0 | a 0:0+30 1:0+0 2:0+0 | p 0:0+100 1:0+100 2:0+50 | b 1:0+90 | e 1:90+10"});
}

std::string random_flex(std::mt19937 & rng, int depth) {
  auto pick = [&](std::initializer_list<const char *> of) { return std::string(of.begin()[rng() % of.size()]); };
  const std::string style = pick({"", "", "flex-direction:column;", "flex-direction:column;", "flex-direction:row-reverse;", "flex-direction:column-reverse;"}) +
      pick({"", "flex-wrap:wrap;", "flex-wrap:wrap;", "flex-wrap:wrap-reverse;"}) + pick({"", "gap:7px;"}) +
      pick({"", "", "height:230px;", "min-height:120px;", "max-height:90px;", "height:40px;"}) +
      pick({"", "", "justify-content:center;", "justify-content:space-between;", "justify-content:flex-end;"}) +
      pick({"", "", "align-content:center;", "align-content:space-around;", "align-content:flex-end;"}) +
      pick({"", "", "align-items:center;", "align-items:flex-end;", "align-items:baseline;", "align-items:flex-start;"}) +
      pick({"", "", "border:5px solid;", "padding:9px 0;", "border:4px solid;box-decoration-break:clone;"});
  std::string items;
  for (size_t n = 1 + rng() % 6; n--;) {
    const std::string is = pick({"", "", "width:40px;", "width:100%;", "flex:1;", "flex:none;"}) + pick({"", "", "", "margin:6px 0;", "margin-top:auto;", "padding:5px 0;", "margin-top:-8px;"}) +
        pick({"", "", "", "height:60px;", "height:140px;", "min-height:0;"}) + pick({"", "", "", "", "break-inside:avoid;", "break-before:column;", "break-before:avoid;", "break-after:avoid;"}) +
        pick({"", "", "", "align-self:center;", "order:-1;", "visibility:collapse;", "box-decoration-break:clone;border:2px solid;", "margin-break:discard;"});
    items += "<div style='" + is + "'>" + (depth && rng() % 4 == 0 ? random_flex(rng, depth - 1) : times("X<br>", rng() % 9) + pick({"", "", "<div style='height:35px;contain:size'></div>", "<div style='height:70px'></div>"})) + "</div>";
  }
  return "<div style='display:flex;" + style + "'>" + items + "</div>";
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

// What a box keeps of its answers to a resume changes none of them.
TEST(FlexBreak, KeptAnswersAreTheAnswers) {
  std::mt19937 rng(11);
  for (int i = 0; i < 150; i++) {
    const std::string body = box(static_cast<int>(rng() % 90)) + random_flex(rng, 2) + box(10);
    Flow kept(body, kFlex), fresh(body, kFlex);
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

// Margins at a break. The start margin of its first item keeps a column in the fragmentainer, and the end margin of its last one overflows that.
// As Chromium, but for an end margin at a break that nothing forces (f16 21), which goes on over it as every margin does: "we will not truncate
// margins at any break when aligning globally" (csswg-drafts 6812, resolved), and so in Firefox.
TEST(FlexBreak, MarginsAtABreak) {
  const Case cases[] = {
      {"f16 1: 50, then margin 50, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:50px;'></div></div>",
          "f 0:50+50 1:0+100 | i 1:0+100"},
      {"f16 2: margin 40, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:40px;'></div></div>",
          "f 0:50+50 1:0+90 | i 0:90+10 1:0+90"},
      {"f16 3: margin 60, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:60px;'></div></div>",
          "f 0:50+50 1:0+100 2:0+10 | i 1:10+90 2:0+10"},
      {"f16 4: margin 60, monolith 30",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='" M "height:30px;margin-top:60px'></div></div>",
          "f 0:50+50 1:0+40 | i 1:10+30"},
      {"f16 5: margin 50, monolith 30",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='" M "height:30px;margin-top:50px'></div></div>",
          "f 0:50+50 1:0+30 | i 1:0+30"},
      {"f16 6: margin 40, monolith 30",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='" M "height:30px;margin-top:40px'></div></div>",
          "f 0:50+50 1:0+30 | i 1:0+30"},
      {"f16 7: margin 150, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:150px;'></div></div>",
          "f 0:50+50 1:0+100 2:0+100 | i 2:0+100"},
      {"f16 8: margin 250, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:250px;'></div></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+100 | i 3:0+100"},
      {"f16 9: margin 100, nothing before",
          "<div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:100px;'></div></div>",
          "f 0:0+100 1:0+100 | i 1:0+100"},
      {"f16 10: margin 150, nothing before",
          "<div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:150px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+50 | i 1:50+50 2:0+50"},
      {"f16 11: two items, margins 50 and 150",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:100px;margin-top:50px;'></div><div id=j style='height:150px;margin-top:150px;'></div></div>",
          "f 0:50+50 1:0+100 2:0+100 3:0+100 4:0+100 | i 1:0+100 | j 3:50+50 4:0+100"},
      {"f16 12: two lines, margins 50 and 0",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:150px'><div id=i style='height:100px;margin-top:50px;width:10px;'></div><div id=j style='height:100px;width:10px;'></div></div>",
          "f 0:50+50 1:0+100 | i 1:0+100 | j 0:50+50 1:0+50"},
      {"f16 13: two lines, margins 0 and 50",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:150px'><div id=i style='height:150px;width:10px;'></div><div id=j style='height:100px;margin-top:50px;width:10px;'></div></div>",
          "f 0:50+50 1:0+100 | i 0:50+50 1:0+100 | j 1:0+100"},
      {"f16 14: two lines, both 50",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:150px'><div id=i style='height:100px;margin-top:50px;width:10px;'></div><div id=j style='height:100px;margin-top:50px;width:10px;'></div></div>",
          "f 0:50+50 1:0+100 | i 1:0+100 | j 1:0+100"},
      {"f16 15: padding 50, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:50px'><div id=i style='height:100px;'></div></div>",
          "f 0:50+50 1:0+100 | i 1:0+100"},
      {"f16 16: padding 20, margin 30",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:20px'><div id=i style='height:100px;margin-top:30px;'></div></div>",
          "f 0:50+50 1:0+100 | i 1:0+100"},
      {"f16 17: break-before: avoid of the container, margin 50",
          "<div style='height:20px;'></div><div id=b style='height:30px;'></div><div id=f style='display:flex;flex-direction:column;break-before:avoid'><div id=i style='height:100px;margin-top:50px;'></div></div>",
          "b 0:20+30 | f 0:50+50 1:0+100 | i 1:0+100"},
      {"f16 18: a row, margin 50, item 100",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=i style='height:100px;margin-top:50px;'></div><div id=j style='height:100px;margin-top:50px;'></div></div>",
          "f 0:50+50 1:0+100 | i 1:0+100 | j 1:0+100"},
      {"f16 19: a row, margin 60, monolith",
          "<div style='height:50px;'></div><div id=f style='display:flex;'><div id=i style='" M "height:30px;margin-top:60px'></div></div>",
          "f 0:50+50 1:0+40 | i 1:10+30"},
      {"f16 20: a grid, margin 60",
          "<div style='height:50px;'></div><div id=f style='display:grid'><div id=i style='height:100px;margin-top:60px;'></div></div>",
          "f 1:0+100 2:0+60 | i 1:60+40 2:0+60"},
      {"f16 21: end margin 60 of the first, item 100",
          "<div id=f style='display:flex;flex-direction:column;'><div id=h style='height:50px;margin-bottom:60px'></div><div id=i style='height:100px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+10 | h 0:0+50 | i 1:10+90 2:0+10"},
      {"f16 22: forced, margin 100, item 50",
          "<div id=f style='display:flex;flex-direction:column;height:500px'><div id=h style='height:50px;'></div><div id=i style='height:50px;margin-top:100px;break-before:column;'></div><div id=j style='height:200px;margin-top:50px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | h 0:0+50 | i 2:0+50 | j 3:0+100 4:0+100"},
      {"f16 23: forced, margin 50",
          "<div id=f style='display:flex;flex-direction:column;height:500px'><div id=h style='height:50px;'></div><div id=i style='height:50px;margin-top:50px;break-before:column;'></div><div id=j style='height:50px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | h 0:0+50 | i 1:50+50 | j 2:0+50"},
      {"f16 24: forced, margin 100, auto height",
          "<div id=f style='display:flex;flex-direction:column;'><div id=h style='height:50px;'></div><div id=i style='height:50px;margin-top:100px;break-before:column;'></div><div id=j style='height:200px;margin-top:50px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | h 0:0+50 | i 2:0+50 | j 3:0+100 4:0+100"},
      {"f16 25: forced, end margin 30 before, margin 20",
          "<div id=f style='display:flex;flex-direction:column;'><div id=h style='height:50px;margin-bottom:30px'></div><div id=i style='height:50px;margin-top:20px;break-before:column;'></div></div>",
          "f 0:0+100 1:0+70 | h 0:0+50 | i 1:20+50"},
      {"f16 26: forced, end margin 80 before",
          "<div id=f style='display:flex;flex-direction:column;'><div id=h style='height:50px;margin-bottom:80px'></div><div id=i style='height:50px;break-before:column;'></div></div>",
          "f 0:0+130 1:0+50 | h 0:0+50 | i 1:0+50"},
      {"f16 27: 039, one line",
          "<div id=f style='display:flex;flex-direction:column;height:500px'><div id=h style='height:50px;'></div><div id=i style='height:50px;margin-top:100px;break-before:column;'></div><div id=j style='height:200px;margin-top:50px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | h 0:0+50 | i 2:0+50 | j 3:0+100 4:0+100"},
      {"f16 28: forced, two lines",
          "<div id=f style='display:flex;flex-direction:column;flex-wrap:wrap;height:500px'><div id=h style='height:50px;width:10px;'></div><div id=i style='height:50px;margin-top:100px;width:10px;break-before:column;'></div><div id=j style='height:200px;margin-top:50px;width:10px;'></div><div id=k style='height:50px;width:10px;'></div></div>",
          "f 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 5:0+0 | h 0:0+50 | i 2:0+50 | j 3:0+100 4:0+100 | k 5:0+50"},
      {"f16 29: a row, end margin 150 in a block (040)",
          "<div id=f style='display:flex'><div id=i style='margin-bottom:150px'><div style='height:50px;" M "'></div></div></div><div id=e style='height:100px;'></div>",
          "f 0:0+200 | i 0:0+50 | e 1:0+100"},
      {"f16 30: a row, end margin 150, the last",
          "<div id=f style='display:flex'><div id=i style='margin-bottom:150px'><div style='height:50px;" M "'></div></div></div>",
          "f 0:0+200 | i 0:0+50"},
      {"f16 31: a column, end margin 150",
          "<div id=f style='display:flex;flex-direction:column'><div id=i style='margin-bottom:150px'><div style='height:50px;" M "'></div></div></div><div id=e style='height:100px;'></div>",
          "f 0:0+200 | i 0:0+50 | e 1:0+100"},
      {"f16 32: a grid, end margin 150",
          "<div id=f style='display:grid'><div id=i style='margin-bottom:150px'><div style='height:50px;" M "'></div></div></div><div id=e style='height:100px;'></div>",
          "f 0:0+100 1:0+100 | i 0:0+50 | e 2:0+100"},
      {"f16 33: a block, end margin 150",
          "<div id=i style='height:50px;margin-bottom:150px'></div><div id=e style='height:100px;'></div>",
          "i 0:0+50 | e 1:0+100"},
      {"f17 1: column: 100 before, margin 40",
          "<div style='height:100px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:50px;margin-top:40px;'></div></div>",
          "f 1:0+90 | i 1:40+50"},
      {"f17 2: column: 100 before, no margin",
          "<div style='height:100px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:50px;'></div></div>",
          "f 1:0+50 | i 1:0+50"},
      {"f17 3: column: 100 before, margin 140",
          "<div style='height:100px;'></div><div id=f style='display:flex;flex-direction:column;'><div id=i style='height:50px;margin-top:140px;'></div></div>",
          "f 1:0+100 2:0+90 | i 2:40+50"},
      {"f17 4: column: 50 before, padding 50, margin 40",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-direction:column;padding-top:50px'><div id=i style='height:50px;margin-top:40px;'></div></div>",
          "f 0:50+50 1:0+90 | i 1:40+50"},
      {"f17 5: row: 100 before, margin 40",
          "<div style='height:100px;'></div><div id=f style='display:flex;'><div id=i style='height:50px;margin-top:40px;'></div></div>",
          "f 1:0+90 | i 1:40+50"},
      {"f17 6: row: 100 before, no margin",
          "<div style='height:100px;'></div><div id=f style='display:flex;'><div id=i style='height:50px;'></div></div>",
          "f 1:0+50 | i 1:0+50"},
      {"f17 7: row: 100 before, margin 140",
          "<div style='height:100px;'></div><div id=f style='display:flex;'><div id=i style='height:50px;margin-top:140px;'></div></div>",
          "f 1:0+100 2:0+90 | i 2:40+50"},
      {"f17 8: row: 50 before, padding 50, margin 40",
          "<div style='height:50px;'></div><div id=f style='display:flex;padding-top:50px'><div id=i style='height:50px;margin-top:40px;'></div></div>",
          "f 1:0+100 2:0+40 | i 1:90+10 2:0+40"},
      {"f17 9: row that wraps: 100 before, margin 40",
          "<div style='height:100px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i style='height:50px;margin-top:40px;'></div></div>",
          "f 1:0+90 | i 1:40+50"},
      {"f17 10: row that wraps: 100 before, no margin",
          "<div style='height:100px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i style='height:50px;'></div></div>",
          "f 1:0+50 | i 1:0+50"},
      {"f17 11: row that wraps: 100 before, margin 140",
          "<div style='height:100px;'></div><div id=f style='display:flex;flex-wrap:wrap;'><div id=i style='height:50px;margin-top:140px;'></div></div>",
          "f 1:0+100 2:0+90 | i 2:40+50"},
      {"f17 12: row that wraps: 50 before, padding 50, margin 40",
          "<div style='height:50px;'></div><div id=f style='display:flex;flex-wrap:wrap;padding-top:50px'><div id=i style='height:50px;margin-top:40px;'></div></div>",
          "f 1:0+100 2:0+40 | i 1:90+10 2:0+40"},
  };
  for (const Case & k : cases) {
    compare(k, 100);
  }
}

// The break values of the first item of a later line of a column: the container's, as those of the first line are, and a forced break is one in
// the line as well where a margin or alignment leaves a gap above the item. As Chromium; the text can be read both ways.
TEST(FlexBreak, BreakValuesAtTheStartOfALaterLine) {
  const Case cases[] = {
      {"f18 1: forced, at the top",
          "<div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:column;'></div><div id=d style='" M "height:30px;'></div></div>",
          "f 0:0+60 | a 0:0+30 | b 0:30+30 | c 0:0+30 | d 0:30+30"},
      {"f18 2: forced, 20 before",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:column;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+20 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:0+30 | d 1:30+30"},
      {"f18 3: forced, both lines",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;break-before:column;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:column;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+20 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:0+30 | d 1:30+30"},
      {"f18 4: forced after the last of the first line",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;break-after:column;'></div><div id=c style='" M "height:30px;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+20 | f 0:20+60 | a 0:20+30 | b 0:50+30 | c 0:20+30 | d 0:50+30"},
      {"f18 5: forced, wrap-reverse",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap-reverse;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:column;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+20 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:0+30 | d 1:30+30"},
      {"f18 6: forced, column-reverse",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column-reverse wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;'></div><div id=d style='" M "height:30px;break-before:column;'></div></div>",
          "x 0:0+20 | f 1:0+60 | a 1:30+30 | b 1:0+30 | c 1:30+30 | d 1:0+30"},
      {"f18 7: forced, a margin of 20 on it",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:80px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:column;margin-top:20px;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+20 | f 1:0+80 2:0+0 | a 1:0+30 | b 1:30+30 | c 2:20+30 | d 2:50+30"},
      {"f18 8: forced in its child",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='width:20px;'><div id=e style='height:30px;break-before:column;'></div></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+20 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:0+30 | e 1:0+30 | d 1:30+30"},
      {"f18 9: forced, aligned to the end",
          "<div id=x style='height:20px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;justify-content:end;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:column;'></div></div>",
          "x 0:0+20 | f 1:0+60 2:0+0 | a 1:0+30 | b 1:30+30 | c 2:30+30"},
      {"f18 10: avoided by the second line, 80 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:avoid;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | b 1:70+30 | c 1:40+30 | d 1:70+30"},
      {"f18 11: avoided by the first line, 80 before",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+60 | a 1:40+30 | b 1:70+30 | c 1:40+30 | d 1:70+30"},
      {"f18 12: none avoided",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:60px;'><div id=a style='" M "height:30px;'></div><div id=b style='" M "height:30px;'></div><div id=c style='" M "height:30px;'></div><div id=d style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 0:40+40 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:0+30 | d 1:30+30"},
      {"f18 13: avoided by the second line, one item in each",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:30px;'><div id=a style='" M "height:30px;'></div><div id=c style='" M "height:30px;break-before:avoid;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | c 1:40+30"},
      {"f18 14: avoided by the first line, one item in each",
          "<div id=x style='height:40px;'></div><div id=y style='height:40px;'></div><div id=f style='display:flex;flex-flow:column wrap;align-content:start;height:30px;'><div id=a style='" M "height:30px;break-before:avoid;'></div><div id=c style='" M "height:30px;'></div></div>",
          "x 0:0+40 | y 1:0+40 | f 1:40+30 | a 1:40+30 | c 1:40+30"},
  };
  for (const Case & k : cases) {
    compare(k, 100);
  }
}

TEST(FlexBreak, NothingIsLostOrRepeated) {
  std::mt19937 rng(7);
  size_t broken = 0;
  for (int i = 0; i < 700; i++) {
    const std::string body = box(static_cast<int>(rng() % 90)) + random_flex(rng, 2) + box(10);
    Flow f(body, kFlex);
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
      // Columns follow the content's height. In columns of 1px there are up to 1.62 for each px of it here: lines that cannot be
      // parted wait for a column of their own, and repeated edges take room again in each.
      ASSERT_LE(b.pieces.size(), 2 * high_whole) << high << "\n" << body;
      broken += b.pieces.size() > 1;
    }
  }
  EXPECT_GT(broken, 2500u);
}

size_t cost(const std::string & body, size_t * count = nullptr) {
  Flow f(body, kFlex);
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

TEST(FlexBreak, WorkIsLinear) {
  for (const char * style : {"flex-direction:column", "flex-wrap:wrap", "flex-wrap:wrap-reverse;gap:1px"}) {
    auto rows = [&](size_t n) { return flex(style, times("<div style='width:100%;height:20px'></div>", n)); };
    size_t few = 0, many = 0;
    const size_t a = cost(rows(100)), b = cost(rows(200), &few), c = cost(rows(400), &many);
    EXPECT_GE(many, few * 19 / 10) << style;
    EXPECT_LT(c - b, (b - a) * 21 / 10) << style;
  }
  // One row in as many fragmentainers.
  const size_t d = cost(flex("height:5000px", "<div>X</div><div></div>")), e = cost(flex("height:10000px", "<div>X</div><div></div>"));
  EXPECT_LT(e, d * 21 / 10);
}

// A nest adds columns and layouts for each container, and does not multiply them: also where each is asked twice in a fragmentainer,
// because a break makes its line longer than it, and where alignment leaves it space that a break could take.
TEST(FlexBreak, ANestAddsLayoutsAndDoesNotMultiplyThem) {
  auto beside = [](const std::string & in, int deep, const std::string & style) {
    return "<div style='display:flex;" + style + "'><div>" + in + "</div><div style='width:5px'><div style='height:60px;contain:size'></div><div style='height:" +
        std::to_string(41 + 2 * deep) + "px;contain:size'></div></div></div>";
  };
  const struct {
    const char * name;
    size_t grows; // by how much a level makes the content higher, in px
    std::function<std::string(const std::string &, int)> wrap;
  } nests[] = {
      {"each longer by a break", 2, [&](const std::string & in, int deep) { return beside(in, deep, ""); }},
      {"in lines", 2, [&](const std::string & in, int deep) { return beside(in, deep, "flex-wrap:wrap"); }},
      {"at the end", 2, [&](const std::string & in, int deep) { return beside("<div style='orphans:9;widows:9'>" + in + "</div>", deep, "align-items:end"); }},
      {"repeated edges", 2, [&](const std::string & in, int deep) { return beside("<div style='box-decoration-break:clone;border:solid;border-width:1px 0'>" + in + "</div>", deep, ""); }},
      {"in columns", 40, [](const std::string & in, int) { return "<div style='display:flex;flex-direction:column'><div>X</div><div>" + in + "</div><div style='break-before:avoid'>X</div></div>"; }},
      {"in tables too", 2, [&](const std::string & in, int deep) { return deep % 2 ? beside(in, deep, "") : "<table><td>" + in + "<td style='height:9px'></table>"; }},
  };
  for (const auto & k : nests) {
    for (int high : {100, 35, 1}) {
      Resumes at[3];
      std::string body = times("X<br>", 12);
      for (int deep = 1; deep <= 12; deep++) {
        body = k.wrap(body, deep);
        if (deep % 4 == 0) {
          at[deep / 4 - 1] = resumes_of(body, kFlex, high);
        }
      }
      EXPECT_LE(at[2].layouts - at[1].layouts, 2 * (at[1].layouts - at[0].layouts) + 24) << k.name << " " << high;
      EXPECT_LE(at[2].columns, at[1].columns + 4 * k.grows) << k.name << " " << high;
    }
  }
}

TEST(FlexBreak, FailedAllocationsLeaveTheTokenUsable) {
  const std::string body = "<div style='height:50px'></div><div id=f style='display:flex;flex-wrap:wrap;column-rule:1px solid;gap:4px'><div id=a style='width:40px'>"
      "<div style='height:30px'></div></div><div id=b style='width:40px'><div style='height:70px'></div></div><div id=c style='width:40px'></div><div id=d style='width:40px;height:30px'></div></div>";
  const char * want = "f 0:50+50 1:0+54 | a 0:50+50 1:0+20 | b 0:50+50 1:0+20 | c 1:24+30 | d 1:24+30";
  fail_each(body, [&](const Flow & f, const Broken & b) { return places_of(f, b, want); }, want);
  const std::string column = "<div id=f style='display:flex;flex-flow:column wrap;height:160px;align-content:start'><div id=a style='flex:none;height:120px;width:20px'></div>"
      "<div id=b style='flex:none;height:30px;width:20px'></div><div id=c style='flex:none;height:130px;width:20px'></div></div>";
  const char * columns = "f 0:0+100 1:0+60 | a 0:0+100 1:0+20 | b 1:20+30 | c 0:0+100 1:0+30";
  fail_each(column, [&](const Flow & f, const Broken & b) { return places_of(f, b, columns); }, columns);
}

// After an avoided break, a box is laid out again to break inside it rather than before its row. A container in it that would then hold none
// of what does not divide has no point to break at, and the box begins the next fragmentainer (both pinned browsers).
TEST(FlexBreak, AnAvoidedBreakIsNotTakenForAnEmptyContainer) {
  const std::string tall = "<div id=d style='height:25px;" M "'></div>", low = "<div id=e style='height:5px;width:20px'></div>";
  const struct {
    const char * inner, * inside, * want;
  } rows[] = {
      {"display:flex", "", "b 1:0+25 | c 1:0+25 | d 1:0+25"},
      {"display:flex", "low", "b 1:0+25 | c 1:0+25 | d 1:0+25"},
      {"display:flex;flex-wrap:wrap", "", "b 1:0+25 | c 1:0+25 | d 1:0+25"},
      {"display:flex;flex-direction:column", "", "b 1:0+25 | c 1:0+25 | d 1:0+25"},
      {"display:grid", "", "b 1:0+25 | c 1:0+25 | d 1:0+25"},
  };
  for (const auto & k : rows) {
    for (const char * avoid : {"break-after:avoid", ""}) {
      const std::string body = std::string("<div style='height:10px'></div><div style='display:flex;flex-wrap:wrap'><div style='width:100%;height:20px;") + avoid +
          "'></div><div id=b style='width:100%'><div id=c style='" + k.inner + "'>" + tall + (*k.inside ? low : std::string()) + "</div></div></div>";
      const std::string name = std::string(k.inner) + " " + k.inside + " " + avoid;
      compare(Case{name.c_str(), body.c_str(), k.want}, 50);
    }
  }
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
