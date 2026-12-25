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

// Floats broken across fragmentainers (CSS Fragmentation 3, 5.1 and 5.2; design.md section 16).

extern "C" {
#include "../../src/core/fragment_internal.h"
}

#include "fragments.h"

using namespace fragments;

namespace {

// Every element's rectangles, as `fragmentainer:left,start+height`, `left` where it is not 0, in the order of `like`.
std::string places(const Flow & f, const Broken & b, const std::string & like) {
  std::map<std::string, std::string> all;
  std::map<const void *, std::string> ids;
  for (const char * n = Flow::kIds; *n; n++) {
    if (const void * el = f.p.el((std::string("#") + *n).c_str())) {
      ids[el] = std::string(1, *n);
    }
  }
  struct At {
    const GLAY_Fragment * f;
    int32_t x, y;
  };
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::vector<At> todo{{glay_layout_result_fragment(b.pieces[i]), 0, 0}};
    while (!todo.empty()) {
      const At at = todo.back();
      todo.pop_back();
      auto it = glay_fragment_box(at.f) ? ids.find(glay_box_node(glay_fragment_box(at.f))) : ids.end();
      if (it != ids.end()) {
        std::string & s = all[it->second];
        s += (s.empty() ? "" : " ") + std::to_string(i) + ":" + (at.x ? px(at.x) + "," : "") + px(at.y) + "+" +
            px(glay_unit_to_raw(glay_fragment_size(at.f).block_size));
      }
      for (size_t k = glay_fragment_child_count(at.f); k-- > 0;) {
        const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, k);
        todo.push_back({glay_fragment_child(at.f, k), at.x + glay_unit_to_raw(o.inline_offset), at.y + glay_unit_to_raw(o.block_offset)});
      }
    }
  }
  std::string out;
  std::istringstream in(like);
  bool first = true;
  for (std::string word; in >> word; first = word == "|") {
    if (first) {
      out += (out.empty() ? "" : " | ") + word + " " + all[word];
    }
  }
  return out;
}

struct Probe {
  const char * name, * body, * want;
};

// What Chromium lays out in columns 100px wide and high; or, where a comment says so, the text. Boxes of class `m` are monolithic.
const Probe kFloats[] = {
    {"whole float, no room",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=f style="float:left;width:30px;height:40px;"></di)"
         R"(v><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+80 | f 1:0+40 | b 0:80+10"},
    {"whole float, no room, then more",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=f style="float:left;width:30px;height:40px;"></di)"
         R"(v><div class=m id=b style="height:10px;"></div><div class=m id=c style="height:30px;"></div>)",
     "z 0:0+80 | f 1:0+40 | b 0:80+10 | c 1:0+30"},
    {"whole, taller than a column",
     R"(<div class=m id=z style="height:50px;"></div><div class=m id=f style="float:left;width:30px;height:150px;"></d)"
         R"(iv><div class=m id=b style="height:10px;"></div><div class=m id=c style="height:100px;"></div>)",
     "z 0:0+50 | f 1:0+150 | b 0:50+10 | c 1:0+100"},
    {"float of blocks breaks",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div class=m id=b style="height:10px;"></div><div class=m id=c style="height:1)"
         R"(00px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | b 0:50+10 | c 1:0+100"},
    {"float plain height breaks",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:150px;"></div><div )"
         R"(class=m id=b style="height:10px;"></div><div class=m id=c style="height:100px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+100 | b 0:50+10 | c 1:0+100"},
    {"beside: width in 2nd",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=b style="display:flow-root"><div id=w style="line-height:20px;orphans:)"
         R"(1;widows:1">aa<br>aa<br>aa<br>aa<br>aa<br>aa</div></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | b 0:30,50+50 1:30,0+80 | w 0:30,50+50 1:30,0+80"},
    {"float in a parent that ends",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="height:20px"><div id=f style="float:left;width:3)"
         R"(0px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=c style="height:100px;"></)"
         R"(div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 0:50+50 1:0+90 | c 1:0+100"},
    {"float in auto parent",
     R"(<div class=m id=z style="height:50px;"></div><div id=p><div id=f style="float:left;width:30px;"><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div></div></div><div class=m id=c style="height:100px;"></div>)",
     "z 0:0+50 | p 0:50+0 1:0+0 | f 0:50+50 1:0+90 | c 1:0+100"},
    {"float in flow-root",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root"><div id=f style="float:left;w)"
         R"(idth:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style)"
         R"(="height:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=c style="height:20px)"
         R"(;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+90 | f 0:50+50 1:0+90 | c 2:0+20"},
    {"float pushed in a flow-root",
     R"(<div class=m id=z style="height:80px;"></div><div id=p style="display:flow-root"><div class=m id=f style="floa)"
         R"(t:left;width:30px;height:40px;"></div><div class=m id=q style="height:10px;"></div></div><div class=m id=c sty)"
         R"(le="height:20px;"></div>)",
     "z 0:0+80 | p 0:80+20 1:0+40 | f 1:0+40 | q 0:80+10 | c 1:40+20"},
    {"clear after a broken float",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div class=m id=b style="height:10px;"></div><div class=m id=c style="height:2)"
         R"(0px;clear:left"></div><div class=m id=d style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | b 0:50+10 | c 2:0+20 | d 2:20+10"},
    {"clear after a pushed float",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=f style="float:left;width:30px;height:40px;"></di)"
         R"(v><div class=m id=c style="height:10px;clear:left"></div><div class=m id=d style="height:10px;"></div>)",
     "z 0:0+80 | f 1:0+40 | c 1:40+10 | d 1:50+10"},
    {"second float after a pushed one",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=f style="float:left;width:30px;height:40px;"></di)"
         R"(v><div class=m id=g style="float:left;width:30px;height:10px;"></div><div class=m id=c style="height:10px;"></)"
         R"(div>)",
     "z 0:0+80 | f 1:0+40 | g 1:30,0+10 | c 0:80+10"},
    {"second right after pushed",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=f style="float:left;width:30px;height:40px;"></di)"
         R"(v><div class=m id=g style="float:left;width:30px;height:10px;float:right"></div><div class=m id=c style="heigh)"
         R"(t:10px;"></div>)",
     "z 0:0+80 | f 1:0+40 | g 1:70,0+10 | c 0:80+10"},
    {"margin-top of a pushed float",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=f style="float:left;width:30px;height:40px;margin)"
         R"(-top:15px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+80 | f 1:15+40 | c 0:80+10"},
    // By the text, as Firefox has it: the margin is counted once.
    {"margin-top of a float after break in flow",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=y style="height:40px;"></div><div class=m id=f st)"
         R"(yle="float:left;width:30px;height:40px;margin-top:15px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+80 | y 1:0+40 | f 1:55+40 | c 1:40+10"},
    {"margin-bottom reaching the break",
     R"(<div class=m id=z style="height:50px;"></div><div class=m id=f style="float:left;width:30px;height:40px;margin)"
         R"(-bottom:30px"></div><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:10px;clear:le)"
         R"(ft"></div>)",
     "z 0:0+50 | f 1:0+40 | c 0:50+10 | d 1:70+10"},
    {"broken with margin-top",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;margin-top:10px"><div clas)"
         R"(s=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div)"
         R"(><div class=m style="height:30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:60+40 1:0+90 | c 0:50+10"},
    {"no room but margin alone",
     R"(<div class=m id=z style="height:90px;"></div><div class=m id=f style="float:left;width:30px;height:40px;margin)"
         R"(-top:20px"></div><div class=m id=c style="height:5px;"></div>)",
     "z 0:0+90 | f 1:20+40 | c 0:90+5"},
    {"break-before on a float",
     R"(<div class=m id=z style="height:20px;"></div><div class=m id=f style="float:left;width:30px;height:40px;break-)"
         R"(before:column"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+20 | f 0:20+40 | c 0:20+10"},
    {"break-after on a float",
     R"(<div class=m id=z style="height:20px;"></div><div class=m id=f style="float:left;width:30px;height:40px;break-)"
         R"(after:column"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+20 | f 0:20+40 | c 0:20+10"},
    {"break-inside avoid",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;break-inside:avoid"><div c)"
         R"(lass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></)"
         R"(div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+90 | c 0:50+10"},
    {"break-inside avoid, taller",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;break-inside:avoid"><div c)"
         R"(lass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></)"
         R"(div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=c st)"
         R"(yle="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+100 2:0+60 | c 0:50+10"},
    {"forced break in a float",
     R"(<div class=m id=z style="height:20px;"></div><div id=f style="float:left;width:30px"><div class=m id=a style=")"
         R"(height:20px;"></div><div class=m id=b style="height:20px;break-before:column"></div></div><div class=m id=c st)"
         R"(yle="height:10px;"></div><div class=m id=d style="height:10px;"></div>)",
     "z 0:0+20 | f 0:20+80 1:0+20 | a 0:20+20 | b 1:0+20 | c 0:20+10 | d 0:30+10"},
    {"float first, taller, at the start",
     R"(<div class=m id=f style="float:left;width:30px;height:150px;"></div><div class=m id=c style="height:10px;"></d)"
         R"(iv><div class=m id=d style="height:100px;"></div>)",
     "f 0:0+150 | c 0:0+10 | d 1:0+100"},
    {"float whose first row has no room",
     R"(<div class=m id=z style="height:80px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div cla)"
         R"(ss=m id=c style="height:10px;"></div>)",
     "z 0:0+80 | f 1:0+90 | c 0:80+10"},
    {"two broken floats",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=g style="float:left;width:30px;"><div class=m style="height:30px;"></d)"
         R"(iv><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=c sty)"
         R"(le="height:60px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | g 0:30,50+50 1:30,0+60 | c 1:0+60"},
    {"broken float through three columns, clear",
     R"(<div id=f style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30)"
         R"(px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style=)"
         R"("height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div clas)"
         R"(s=m style="height:30px;"></div></div><div class=m id=c style="height:10px;"></div><div class=m id=d style="hei)"
         R"(ght:10px;clear:both"></div>)",
     "f 0:0+100 1:0+100 2:0+60 | c 0:0+10 | d 2:60+10"},
    {"float below a break in the flow",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=b style="height:60px;"></div><di)"
         R"(v id=g style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;)"
         R"("></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+30 | b 1:0+60 | g 1:60+40 2:0+30 | c 1:60+10"},
    {"empty pushed: only float after",
     R"(<div class=m id=z style="height:100px;"></div><div class=m id=f style="float:left;width:30px;height:40px;"></d)"
         R"(iv><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | f 1:0+40 | c 1:0+10"},
    // As the break is between the boxes in flow, a float after it is after the break (Chromium; Firefox forces none in columns).
    {"float after a box with a break after it",
     R"(<div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+20 | f 1:0+40 | c 1:0+10"},
    {"float after such a break, nothing in flow",
     R"(<div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div>)",
     "z 0:0+20 | f 1:0+40"},
    {"two floats after such a break",
     R"(<div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=g style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+20 | f 1:0+40 | g 1:30,0+40 | c 1:0+10"},
    {"floats before and after such a break",
     R"(<div class=m id=z style="height:20px;"></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=y style="height:20px;break-after:column"></div><div class=m id=g style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+20 | f 0:20+40 | y 0:20+20 | g 1:0+40 | c 1:0+10"},
    {"float between two breaks that are one",
     R"(<div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;break-before:column"></div>)",
     "z 0:0+20 | f 1:0+40 | c 1:0+10"},
    {"float before a box with a break before it",
     R"(<div class=m id=z style="height:20px;"></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;break-before:column"></div>)",
     "z 0:0+20 | f 0:20+40 | c 1:0+10"},
    {"float after a last child with a break after it",
     R"(<div id=p><div class=m id=z style="height:20px;break-after:column"></div></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+20 | z 0:0+20 | f 1:0+40 | c 1:0+10"},
    {"float last in a block, after such a break",
     R"(<div id=p><div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+20 1:0+0 | z 0:0+20 | f 1:0+40 | c 1:0+10"},
    {"clear below a float after such a break",
     R"(<div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div><div class=m id=c style="height:10px;clear:left"></div>)",
     "z 0:0+20 | f 1:0+40 | c 1:40+10"},
    {"block of a float after such a break",
     R"(<div class=m id=z style="height:20px;break-after:column"></div><div id=p><div class=m id=f style="float:left;width:30px;height:40px"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+20 | p 1:0+0 | f 1:0+40 | c 1:0+10"},
    {"last in a flow root (by the text, it holds the float)",
     R"(<div id=p style="display:flow-root"><div class=m id=z style="height:20px;break-after:column"></div><div class=m id=f style="float:left;width:30px;height:40px"></div></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+100 1:0+40 | z 0:0+20 | f 1:0+40 | c 1:40+10"},
    {"float after a forced break",
     R"(<div class=m id=z style="height:20px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div class=m id=b style="height:10px;break-before:column"></div><div class=m i)"
         R"(d=c style="height:10px;"></div>)",
     "z 0:0+20 | f 0:20+80 1:0+60 | b 1:0+10 | c 1:10+10"},
    {"img float, no room",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;">)"
         R"(<div class=m id=c style="height:10px;"></div>)",
     "z 0:0+80 | f 1:0+40 | c 0:80+10"},
    {"img float, taller",
     R"(<div class=m id=z style="height:50px;"></div><img id=f src="a.png" style="float:left;width:30px;height:150px;")"
         R"(><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:100px;"></div>)",
     "z 0:0+50 | f 1:0+150 | c 0:50+10 | d 1:0+100"},
    {"img, margin-bottom reaches the break",
     R"(<div class=m id=z style="height:50px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;ma)"
         R"(rgin-bottom:30px"><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:10px;clear:left)"
         R"("></div>)",
     "z 0:0+50 | f 1:0+40 | c 0:50+10 | d 1:70+10"},
    {"blocks, margin-bottom reaches",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;margin-bottom:30px"><div c)"
         R"(lass=m style="height:40px;"></div></div><div class=m id=c style="height:10px;"></div><div class=m id=d style=")"
         R"(height:10px;clear:left"></div>)",
     "z 0:0+50 | f 1:0+40 | c 0:50+10 | d 1:70+10"},
    {"blocks broken, margin-bottom",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;margin-bottom:30px"><div c)"
         R"(lass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></)"
         R"(div></div><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:10px;clear:left"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+60 | c 0:50+10 | d 1:90+10"},
    {"blocks broken, margin-bottom reaches",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;margin-bottom:30px"><div c)"
         R"(lass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></)"
         R"(div><div class=m style="height:30px;"></div></div><div class=m id=c style="height:10px;"></div><div class=m id)"
         R"(=d style="height:10px;clear:left"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | c 0:50+10 | d 2:0+10"},
    {"img margin-top in the 2nd, fits",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=y style="height:40px;"></div><img id=f src="a.png)"
         R"(" style="float:left;width:30px;height:40px;margin-top:15px"><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+80 | y 1:0+40 | f 1:55+40 | c 1:40+10"},
    {"same, no break before",
     R"(<div class=m id=y style="height:40px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;ma)"
         R"(rgin-top:15px"><div class=m id=c style="height:10px;"></div>)",
     "y 0:0+40 | f 0:55+40 | c 0:40+10"},
    {"same, blocks",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=y style="height:40px;"></div><div id=f style="flo)"
         R"(at:left;width:30px;margin-top:15px"><div class=m style="height:40px;"></div></div><div class=m id=c style="hei)"
         R"(ght:10px;"></div>)",
     "z 0:0+80 | y 1:0+40 | f 1:55+40 | c 1:40+10"},
    {"same, margin 5",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=y style="height:40px;"></div><div id=f style="flo)"
         R"(at:left;width:30px;margin-top:5px"><div class=m style="height:40px;"></div></div><div class=m id=c style="heig)"
         R"(ht:10px;"></div>)",
     "z 0:0+80 | y 1:0+40 | f 1:45+40 | c 1:40+10"},
    {"same, no margin",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=y style="height:40px;"></div><div id=f style="flo)"
         R"(at:left;width:30px;"><div class=m style="height:40px;"></div></div><div class=m id=c style="height:10px;"></di)"
         R"(v>)",
     "z 0:0+80 | y 1:0+40 | f 1:40+40 | c 1:40+10"},
    {"same, margin 25",
     R"(<div class=m id=z style="height:80px;"></div><div class=m id=y style="height:40px;"></div><div id=f style="flo)"
         R"(at:left;width:30px;margin-top:25px"><div class=m style="height:40px;"></div></div><div class=m id=c style="hei)"
         R"(ght:10px;"></div>)",
     "z 0:0+80 | y 1:0+40 | f 2:25+40 | c 1:40+10"},
    {"negative margin-top",
     R"(<div class=m id=z style="height:90px;"></div><div id=f style="float:left;width:30px;margin-top:-35px"><div cla)"
         R"(ss=m style="height:40px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+90 | f 0:55+40 | c 0:90+10"},
    {"clear:left float after a broken one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div id=)"
         R"(g style="float:left;width:30px;clear:left"><div class=m style="height:30px;"></div><div class=m style="height:)"
         R"(30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+60 | g 1:60+40 2:0+30 | c 0:50+10"},
    {"three floats, two rows",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;width:60px"><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=g style="float:left;width:30px;width:60px"><div class=m style="height:)"
         R"(30px;"></div><div class=m style="height:30px;"></div></div><div id=h style="float:left;width:30px;width:60px">)"
         R"(<div class=m style="height:30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+30 | g 1:0+60 | h 1:60+30 | c 0:50+10"},
    {"floats wrap below, pushed",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;width:60px"><div class=m s)"
         R"(tyle="height:40px;"></div></div><div id=g style="float:left;width:30px;width:60px"><div class=m style="height:)"
         R"(40px;"></div></div><div id=h style="float:left;width:30px;width:60px"><div class=m style="height:10px;"></div>)"
         R"(</div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+40 | g 1:0+40 | h 1:40+10 | c 0:50+10"},
    {"float in line 2, room",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>a<div id=f style="float:left;width:30px;"><div cl)"
         R"(ass=m style="height:20px;"></div><div class=m style="height:20px;"></div></div>a<br>aa<br>aa<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+20 | f 0:20+40"},
    {"float in line 4, breaks",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>a<div id=f style="float:left;width:30)"
         R"(px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m style="heigh)"
         R"(t:20px;"></div></div>a<br>aa<br>aa<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+60 | f 0:60+40 1:0+20"},
    {"float in line 5, whole",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa<br>a<img id=f src="a.png" style="f)"
         R"(loat:left;width:30px;height:40px;">a<br>aa<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+60 | f 1:0+40"},
    {"float in line 5, blocks no room for first",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa<br>a<div id=f style="float:left;wi)"
         R"(dth:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div>a<br>aa<br>aa)"
         R"(<br>aa</div>)",
     "p 0:0+100 1:0+60 | f 1:0+60"},
    {"float in line 6",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa<br>aa<br>a<div id=f style="float:l)"
         R"(eft;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div>a<br>aa)"
         R"(<br>aa</div>)",
     "p 0:0+100 1:0+60 | f 1:0+60"},
    {"two in line 4",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>a<div id=f style="float:left;width:30)"
         R"(px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m style="heigh)"
         R"(t:20px;"></div></div><div id=g style="float:left;width:30px;"><div class=m style="height:50px;"></div></div>a<)"
         R"(br>aa<br>aa<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+60 | f 0:60+40 1:0+20 | g 1:30,0+50"},
    {"float wide in line 4: goes below",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>a<div id=f style="float:left;width:30)"
         R"(px;width:80px"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m st)"
         R"(yle="height:20px;"></div></div>a<br>aa<br>aa<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+100 | f 0:60+40 1:0+20"},
    {"float text then block clear",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>a<div id=f style="float:left;width:30)"
         R"(px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m style="heigh)"
         R"(t:20px;"></div></div>a</div><div class=m id=c style="height:10px;clear:left"></div>)",
     "p 0:0+80 1:0+0 | f 0:60+40 1:0+20 | c 1:20+10"},
    {"float text then block",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>a<div id=f style="float:left;width:30)"
         R"(px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m style="heigh)"
         R"(t:20px;"></div></div>a</div><div id=q style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa</div>)",
     "p 0:0+80 1:0+0 | f 0:60+40 1:0+20 | q 0:80+20 1:0+60"},
    {"float text in ended box",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;height:60px">aa<br>aa<br>aa<br>a<div id=f style="float:le)"
         R"(ft;width:30px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m s)"
         R"(tyle="height:20px;"></div></div>a</div><div id=q style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<b)"
         R"(r>aa</div>)",
     "p 0:0+60 1:0+0 | f 0:60+40 1:0+20 | q 0:60+40 1:0+40"},
    {"float before lines whose lines move by orphans",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:3;widows:3"><div id=f s)"
         R"(tyle="float:left;width:30px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div>)"
         R"(</div>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+70 | p 1:0+80 | f 1:0+40"},
    {"float in moved lines",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:3;widows:3">a<div id=f )"
         R"(style="float:left;width:30px;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div)"
         R"(></div>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+70 | p 1:0+80 | f 1:0+40"},
    {"float in 2nd line taken by widows",
     R"(<div id=p style="line-height:20px;orphans:2;widows:3">aa<br>aa<br>aa<br>a<div id=f style="float:left;width:30p)"
         R"(x;"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div></div>a<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+60 | f 1:0+40"},
    {"shape-outside goes on",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;width:60px;shape-outside:p)"
         R"x(olygon(0 0,100% 0,0 100%)"><div class=m style="height:20px;"></div><div class=m style="height:20px;"></div><di)x"
         R"(v class=m style="height:20px;"></div><div class=m style="height:20px;"></div><div class=m style="height:20px;")"
         R"(></div></div><div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>)"
         R"(aa</div>)",
     "z 0:0+50 | f 0:50+50 1:0+60 | p 0:50+50 1:0+100 2:0+20"},
    {"nested: float in block in block, all end",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="height:20px"><div id=q style="height:10px"><div )"
         R"(id=f style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;">)"
         R"(</div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div></div><div c)"
         R"(lass=m id=c style="height:60px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | q 0:50+10 1:0+0 | f 0:50+50 1:0+90 | c 1:0+60"},
    {"float in li at the end of a flow, pushed",
     R"(<div class=m id=z style="height:80px;"></div><div id=p><img id=f src="a.png" style="float:left;width:30px;heig)"
         R"(ht:40px;"><div class=m id=q style="height:30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+80 | p 1:0+30 | f 1:0+40 | q 1:0+30 | c 1:30+10"},
    {"all pushed, parent alone",
     R"(<div class=m id=z style="height:100px;"></div><div id=p><img id=f src="a.png" style="float:left;width:30px;hei)"
         R"(ght:40px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | p 0:100+0 1:0+0 | f 1:0+40 | c 1:0+10"},
    {"two left, first ends first",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div></div><div id=g style="float:left;width:30px;"><div cl)"
         R"(ass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></d)"
         R"(iv><div class=m style="height:30px;"></div></div><div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>)"
         R"(aa<br>aa<br>aa</div>)",
     "z 0:0+50 | f 0:50+50 1:0+30 | g 0:30,50+50 1:30,0+90 | p 0:50+50 1:0+40"},
    {"three left, first and second end",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div></div><div id=g style="float:left;width:30px;"><div cl)"
         R"(ass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></d)"
         R"(iv></div><div id=h style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style=")"
         R"(height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class)"
         R"(=m style="height:30px;"></div></div><div class=m id=c style="height:60px;"></div><div id=e style="float:left;w)"
         R"(idth:30px;"><div class=m style="height:20px;"></div></div>)",
     "z 0:0+50 | f 0:50+50 1:0+30 | g 0:30,50+50 1:30,0+60 | h 0:60,50+50 1:60,0+100 2:0+30 | c 1:0+60 | e 2:30,0+20"},
    {"right and left",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;float:right"><div class=m )"
         R"(style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><di)"
         R"(v class=m style="height:30px;"></div></div><div id=g style="float:left;width:30px;"><div class=m style="height)"
         R"(:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div id=p )"
         R"(style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+50 | f 0:70,50+50 1:70,0+90 | g 0:50+50 1:0+60 | p 0:50+50 1:0+80"},
    {"new float beside a broken one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=y style="height:60px;")"
         R"(></div><div id=g style="float:left;width:30px;"><div class=m style="height:30px;"></div></div>)",
     "z 0:0+50 | f 0:50+50 1:0+100 2:0+30 | y 1:0+60 | g 1:30,60+30"},
    {"pushed ones side by side",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;">)"
         R"(<img id=g src="a.png" style="float:left;width:30px;height:30px;"><img id=h src="a.png" style="float:left;width)"
         R"(:30px;height:50px;"><img id=e src="a.png" style="float:left;width:30px;height:10px;"><div class=m id=c style=")"
         R"(height:5px;"></div>)",
     "z 0:0+80 | f 1:0+40 | g 1:30,0+30 | h 1:60,0+50 | e 1:50+10 | c 0:80+5"},
    {"pushed, then in the next column a new one",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;">)"
         R"(<div class=m id=y style="height:30px;"></div><img id=g src="a.png" style="float:left;width:30px;height:30px;">)",
     "z 0:0+80 | f 1:0+40 | y 1:0+30 | g 1:30,30+30"},
    {"N pushed one a column",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:70px;wi)"
         R"(dth:60px"><img id=g src="a.png" style="float:left;width:30px;height:70px;width:60px"><img id=h src="a.png" sty)"
         R"(le="float:left;width:30px;height:70px;width:60px"><div class=m id=c style="height:5px;"></div>)",
     "z 0:0+80 | f 1:0+70 | g 2:0+70 | h 3:0+70 | c 0:80+5"},
    {"N parents pushed",
     R"(<div class=m id=z style="height:80px;"></div><div id=p><img id=f src="a.png" style="float:left;width:30px;heig)"
         R"(ht:70px;width:60px"></div><div id=q><img id=g src="a.png" style="float:left;width:30px;height:70px;width:60px")"
         R"(></div><div id=r><img id=h src="a.png" style="float:left;width:30px;height:70px;width:60px"></div><div class=m)"
         R"( id=c style="height:5px;"></div>)",
     "z 0:0+80 | p 0:80+0 1:0+0 | f 1:0+70 | q 0:80+0 1:0+0 2:0+0 | g 2:0+70 | r 0:80+0 1:0+0 2:0+0 3:0+0 | h 3:0+70 | c 0:80+5"},
    {"border of parent, whole float as tall as a column",
     R"(<div id=p style="border-top:10px solid"><img id=f src="a.png" style="float:left;width:30px;height:95px;"></div)"
         R"(><div class=m id=c style="height:5px;"></div>)",
     "p 0:0+10 1:0+0 | f 1:0+95 | c 0:10+5"},
    {"same at 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="border-top:10px solid"><img id=f src="a.png" sty)"
         R"(le="float:left;width:30px;height:60px;"></div><div class=m id=c style="height:5px;"></div>)",
     "z 0:0+50 | p 0:50+10 1:0+0 | f 1:0+60 | c 0:60+5"},
    {"clear:left after pushed right",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;fl)"
         R"(oat:right"><div class=m id=c style="height:10px;clear:left"></div><div class=m id=d style="height:5px;clear:ri)"
         R"(ght"></div>)",
     "z 0:0+80 | f 1:70,0+40 | c 0:80+10 | d 1:40+5"},
    {"clear in a nested box",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p><div class=m id=b style="height:10px;"></div><div class=m id=c style)"
         R"(="height:10px;clear:left"></div><div class=m id=d style="height:10px;"></div></div><div class=m id=e style="he)"
         R"(ight:5px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 0:50+50 1:0+100 2:0+10 | b 0:50+10 | c 1:90+10 | d 2:0+10 | e 2:10+5"},
    {"cleared first child",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p><div class=m id=c style="height:10px;clear:left"></div><div class=m )"
         R"(id=d style="height:10px;"></div></div><div class=m id=e style="height:5px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 0:50+50 1:0+100 2:0+10 | c 1:90+10 | d 2:0+10 | e 2:10+5"},
    {"cleared first child, bordered",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p style="border:solid;border-width:5px 0"><div class=m id=c style="hei)"
         R"(ght:10px;clear:left"></div><div class=m id=d style="height:10px;"></div></div><div class=m id=e style="height:)"
         R"(5px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 0:50+50 1:0+100 2:0+15 | c 1:90+10 | d 2:0+10 | e 2:15+5"},
    {"cleared, parent of a height",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p style="height:20px"><div class=m id=c style="height:10px;clear:left")"
         R"(></div><div class=m id=d style="height:10px;"></div></div><div class=m id=e style="height:5px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 0:50+20 1:0+0 2:0+0 | c 1:90+10 | d 2:0+10 | e 0:70+5"},
    // By the text again: the first line is not left alone, though the second cannot follow it in the next one either.
    {"br clear",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p style="line-height:20px">aa<br style="clear:left">aa</div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 1:0+100 2:0+20"},
    {"flow-root does not fit beside",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;width:60px"><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div></div><div id=p style="display:flow-root;width:60px;height:20px"></div><di)"
         R"(v class=m id=e style="height:5px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 1:90+10 2:0+10 | e 2:10+5"},
    {"text does not fit beside",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;width:90px"><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div></div><div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa</div)"
         R"(>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 0:50+50 1:0+100 2:0+40"},
    {"flow-root beside a pushed one",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;wi)"
         R"(dth:60px"><div id=p style="display:flow-root;width:60px;height:15px"></div><div class=m id=e style="height:5px)"
         R"(;"></div>)",
     "z 0:0+80 | f 1:0+40 | p 0:80+15 | e 0:95+5"},
    {"float with border breaks",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;border:solid;border-width:)"
         R"(5px 0"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="hei)"
         R"(ght:30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+65 | c 0:50+10"},
    {"cloned float",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;border:solid;border-width:)"
         R"(5px 0;box-decoration-break:clone"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></)"
         R"(div><div class=m style="height:30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+70 | c 0:50+10"},
    {"float in flow-root of a height",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;height:40px"><div id=f style=")"
         R"(float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div c)"
         R"(lass=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=c style=)"
         R"("height:60px;"></div>)",
     "z 0:0+50 | p 0:50+40 1:0+0 | f 0:50+50 1:0+90 | c 1:0+60"},
    {"float in a cloned box",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;border:solid;border-width:5px )"
         R"(0;box-decoration-break:clone"><div id=f style="float:left;width:30px;"><div class=m style="height:30px;"></div)"
         R"(><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30)"
         R"(px;"></div></div><div class=m id=q style="height:10px;"></div></div><div class=m id=c style="height:60px;"></d)"
         R"(iv>)",
     "z 0:0+50 | p 0:50+50 1:0+100 | f 0:55+40 1:5+90 | q 0:55+10 | c 2:0+60"},
    {"height of 200 with a float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="height:200px"><div id=f style="float:left;width:)"
         R"(30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=q)"
         R"( style="height:10px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+100 2:0+50 | f 0:50+50 1:0+30 | q 0:50+10 | c 2:50+10"},
    {"float in a float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="float:left;width:80px"><div id=f style="float:le)"
         R"(ft;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=q style="height:10px;")"
         R"(></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+90 | f 0:50+50 1:0+90 | q 0:50+10 | c 0:50+10"},
    {"margin of the next at an ended float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p><div id=f style="float:left;width:30px;"><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div></div></div><div class=m id=c style="height:60px;margin-top:10px"></div>)",
     "z 0:0+50 | p 0:50+0 1:0+0 | f 0:50+50 1:0+90 | c 1:0+60"},
    {"orphans in a float",
     R"(<div class=m id=z style="height:70px;"></div><div id=f style="float:left;width:50px;line-height:20px;orphans:2)"
         R"(;widows:2">aa<br>aa<br>aa<br>aa</div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+70 | f 1:0+80 | c 0:70+10"},
    // By the text, as in the flow: three lines that keep two and two together are not divided.
    {"orphans 1 row of 3 in a float",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;line-height:20px;orphans:2)"
         R"(;widows:2">aa<br>aa<br>aa</div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+60 | c 0:50+10"},
    {"float avoid between children",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px"><div class=m id=a style=")"
         R"(height:30px;"></div><div class=m id=b style="height:30px;break-before:avoid"></div></div><div class=m id=c sty)"
         R"(le="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+60 | a 1:0+30 | b 1:30+30 | c 0:50+10"},
    {"float table",
     R"(<div class=m id=z style="height:50px;"></div><table id=f style="float:left;border-spacing:0"><tr><td style="pa)"
         R"(dding:0"><div class=m id=a style="height:30px;"></div><tr><td style="padding:0"><div class=m id=b style="heigh)"
         R"(t:30px;"></div></table><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 0:50+50 1:0+30 1:0+30 | a 0:50+30 | b 1:0+30 | c 0:50+10"},
    {"flow-root, whole float taller",
     R"(<div id=p style="display:flow-root;"><img id=f src="a.png" style="float:left;width:30px;height:150px;"></div><)"
         R"(div class=m id=c style="height:10px;"></div><div class=m id=d style="height:100px;"></div>)",
     "p 0:0+150 | f 0:0+150 | c 1:0+10 | d 2:0+100"},
    {"same after 20",
     R"(<div class=m id=z style="height:20px;"></div><div id=p style="display:flow-root;"><img id=f src="a.png" style=)"
         R"("float:left;width:30px;height:150px;"></div><div class=m id=c style="height:10px;"></div><div class=m id=d sty)"
         R"(le="height:100px;"></div>)",
     "z 0:0+20 | p 0:20+80 1:0+150 | f 1:0+150 | c 2:0+10 | d 3:0+100"},
    {"whole taller, clear after",
     R"(<img id=f src="a.png" style="float:left;width:30px;height:150px;"><div class=m id=c style="height:10px;"></div)"
         R"(><div class=m id=d style="height:10px;clear:left"></div>)",
     "f 0:0+150 | c 0:0+10 | d 1:0+10"},
    {"avoid parent, broken float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="break-inside:avoid"><div id=f style="float:left;)"
         R"(width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m styl)"
         R"(e="height:30px;"></div></div><div class=m id=q style="height:10px;"></div></div><div class=m id=c style="heigh)"
         R"(t:10px;"></div>)",
     "z 0:0+50 | p 1:0+10 | f 1:0+90 | q 1:0+10 | c 1:10+10"},
    {"avoid flow-root, broken float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;break-inside:avoid"><div id=f )"
         R"(style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div)"
         R"(></div><div class=m id=q style="height:10px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 1:0+60 | f 1:0+60 | q 1:0+10 | c 1:60+10"},
    {"avoid parent, pushed float",
     R"(<div class=m id=z style="height:80px;"></div><div id=p style="break-inside:avoid"><img id=f src="a.png" style=)"
         R"("float:left;width:30px;height:40px;"><div class=m id=q style="height:10px;"></div></div><div class=m id=c styl)"
         R"(e="height:10px;"></div>)",
     "z 0:0+80 | p 1:0+10 | f 1:0+40 | q 1:0+10 | c 1:10+10"},
    {"flow-root with edges, pushed float",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="display:flow-root;border:solid;border-width:5px )"
         R"(0"><img id=f src="a.png" style="float:left;width:30px;height:40px;"><div class=m id=q style="height:10px;"></d)"
         R"(iv></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+70 | p 0:70+30 1:0+45 | f 1:0+40 | q 0:75+10 | c 1:45+10"},
    {"flow-root with edges, broken float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;border:solid;border-width:5px )"
         R"(0;margin-bottom:10px"><div id=f style="float:left;width:30px;"><div class=m style="height:30px;"></div><div cl)"
         R"(ass=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=c style=")"
         R"(height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+65 | f 0:55+45 1:0+60 | c 1:75+10"},
    {"flow-root in flow-root, broken float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;"><div id=q style="display:flo)"
         R"(w-root;"><div id=f style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style=")"
         R"(height:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=a style="height:10px;")"
         R"(></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+70 | q 0:50+50 1:0+60 | f 0:50+50 1:0+60 | a 1:60+10 | c 1:70+10"},
    {"flow-root max-height",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;max-height:70px"><div id=f sty)"
         R"(le="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><d)"
         R"(iv class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=c st)"
         R"(yle="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+20 | f 0:50+50 1:0+90 | c 1:20+10"},
    {"flow-root min-height",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;min-height:170px"><div id=f st)"
         R"(yle="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><)"
         R"(/div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+100 2:0+20 | f 0:50+50 1:0+30 | c 2:20+10"},
    {"flow-root height 70",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;height:70px"><div id=f style=")"
         R"(float:left;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div c)"
         R"(lass=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></)"
         R"(div></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+20 2:0+0 | f 0:50+50 1:0+100 2:0+30 | c 1:20+10"},
    {"ended float whose content overflows, clear",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:20px"><div class=m )"
         R"(id=a style="height:30px;"></div><div class=m id=b style="height:30px;"></div><div class=m id=e style="height:3)"
         R"(0px;"></div></div><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:10px;clear:left)"
         R"("></div>)",
     "z 0:0+50 | f 0:50+20 1:0+0 | a 0:50+30 | b 1:0+30 | e 1:30+30 | c 0:50+10 | d 0:70+10"},
    {"ended float whose content overflows, a next float",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:20px"><div class=m )"
         R"(id=a style="height:30px;"></div><div class=m id=b style="height:30px;"></div><div class=m id=e style="height:3)"
         R"(0px;"></div></div><div id=g style="float:left;width:30px;"><div class=m style="height:30px;"></div><div class=)"
         R"(m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=c style="height:10p)"
         R"(x;"></div>)",
     "z 0:0+50 | f 0:50+20 1:0+0 | a 0:50+30 | b 1:0+30 | e 1:30+30 | g 0:30,50+50 1:0+60 | c 0:50+10"},
    {"overflow:hidden beside a broken one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p style="overflow:hidden"><div class=m id=q style="height:70px;"></div)"
         R"(></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 1:30,0+70 | q 1:30,0+70 | c 1:70+10"},
    {"overflow:hidden beside, no room",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m s)"
         R"(tyle="height:30px;"></div></div><div id=p style="overflow:hidden;width:80px"><div class=m id=q style="height:3)"
         R"(0px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 2:0+30 | q 2:0+30 | c 2:30+10"},
    {"flow-root of no height does not fit",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;width:60px"><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div></div><div id=p style="display:flow-root;width:60px;height:0"></div><div c)"
         R"(lass=m id=e style="height:5px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+90 | p 0:100+0 | e 1:0+5"},
    {"relative float",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;position:relative;top:5px;)"
         R"(left:7px"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style=")"
         R"(height:30px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:7,55+50 1:7,5+60 | c 0:50+10"},
    {"right, two, first ends",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;float:right"><div class=m )"
         R"(style="height:30px;"></div><div class=m style="height:30px;"></div></div><div id=g style="float:left;width:30p)"
         R"(x;float:right"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m st)"
         R"(yle="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=c style="height:10px;">)"
         R"(</div>)",
     "z 0:0+50 | f 0:70,50+50 1:70,0+30 | g 0:40,50+50 1:40,0+90 | c 0:50+10"},
    {"inset",
     R"x(<div style="float:left;width:60px;height:100px;shape-outside:inset(30px 0 0 0)" id=f></div><div id=p style="li)x"
         R"(ne-height:20px;orphans:1;widows:1;"><span id=a>a</span><br><span id=b>a</span><br><span id=c>a</span><br><span)"
         R"( id=d>a</span><br><span id=e>a</span><br><span id=g>a</span></div>)",
     "f 0:0+100 | p 0:0+100 1:0+20 | a 0:0+20 | b 0:60,20+20 | c 0:60,40+20 | d 0:60,60+20 | e 0:60,80+20 | g 1:0+20"},
    {"polygon goes on",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:60px;height:100px;shape-outside)"
         R"x(:polygon(0 0,100% 0,0 100%)"></div><div id=p style="line-height:20px;orphans:1;widows:1;"><span id=a>a</span><)x"
         R"(br><span id=b>a</span><br><span id=c>a</span><br><span id=d>a</span><br><span id=e>a</span><br><span id=g>a</s)"
         R"(pan><br><span id=h>a</span><br><span id=s>a</span></div>)",
     "z 0:0+50 | f 0:50+50 1:0+50 | p 0:50+50 1:0+100 2:0+20 | a 0:60,50+20 | b 0:36,70+20 | c 1:60,0+20 | d 1:36,20+20 | e 1:12,40+20 | g 1:60+20 | h 1:80+20 | s 2:0+20"},
    {"polygon not broken",
     R"x(<div id=f style="float:left;width:60px;height:100px;shape-outside:polygon(0 0,100% 0,0 100%)"></div><div id=p )x"
         R"(style="line-height:20px;orphans:1;widows:1;"><span id=a>a</span><br><span id=b>a</span><br><span id=c>a</span>)"
         R"(<br><span id=d>a</span><br><span id=e>a</span></div>)",
     "f 0:0+100 | p 0:0+100 | a 0:60,0+20 | b 0:48,20+20 | c 0:36,40+20 | d 0:24,60+20 | e 0:12,80+20"},
    {"circle goes on",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:60px;height:100px;shape-outside)"
         R"x(:circle(50px at 0 50px)"></div><div id=p style="line-height:20px;orphans:1;widows:1;"><span id=a>a</span><br><)x"
         R"(span id=b>a</span><br><span id=c>a</span><br><span id=d>a</span><br><span id=e>a</span><br><span id=g>a</span>)"
         R"(<br><span id=h>a</span><br><span id=s>a</span></div>)",
     "z 0:0+50 | f 0:50+50 1:0+50 | p 0:50+50 1:0+100 2:0+20 | a 0:40,50+20 | b 0:48.984375,70+20 | c 1:40,0+20 | d 1:48.984375,20+20 | e 1:50,40+20 | g 1:60+20 | h 1:80+20 | s 2:0+20"},
    // As Firefox has it: the margins at the break are no part of the shape.
    {"ellipse box, margins",
     R"(<div class=m id=z style="height:40px;"></div><div id=f style="float:left;margin:10px 0;width:60px;height:100px)"
         R"x(;shape-outside:ellipse()"></div><div id=p style="line-height:20px;orphans:1;widows:1;"><span id=a>a</span><br>)x"
         R"(<span id=b>a</span><br><span id=c>a</span><br><span id=d>a</span><br><span id=e>a</span><br><span id=g>a</span)"
         R"(><br><span id=h>a</span><br><span id=s>a</span></div>)",
     "z 0:0+40 | f 0:50+50 1:0+50 | p 0:40+60 1:0+100 | a 0:58.28125,40+20 | b 0:60,60+20 | c 0:58.28125,80+20 | d 1:58.28125,0+20 | e 1:60,20+20 | g 1:58.28125,40+20 | h 1:60+20 | s 1:80+20"},
    {"content-box, padding",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:80px;padding:10px;s)"
         R"(hape-outside:content-box"></div><div id=p style="line-height:20px;orphans:1;widows:1;"><span id=a>a</span><br>)"
         R"(<span id=b>a</span><br><span id=c>a</span><br><span id=d>a</span><br><span id=e>a</span><br><span id=g>a</span)"
         R"(><br><span id=h>a</span><br><span id=s>a</span></div>)",
     "z 0:0+50 | f 0:50+50 1:0+50 | p 0:50+50 1:0+100 2:0+20 | a 0:40,50+20 | b 0:40,70+20 | c 1:40,0+20 | d 1:40,20+20 | e 1:40+20 | g 1:60+20 | h 1:80+20 | s 2:0+20"},
    {"inset 30 of a broken one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:60px;height:100px;shape-outside)"
         R"x(:inset(0 0 30px 0)"></div><div id=p style="line-height:20px;orphans:1;widows:1;"><span id=a>a</span><br><span )x"
         R"(id=b>a</span><br><span id=c>a</span><br><span id=d>a</span><br><span id=e>a</span><br><span id=g>a</span><br><)"
         R"(span id=h>a</span><br><span id=s>a</span></div>)",
     "z 0:0+50 | f 0:50+50 1:0+50 | p 0:50+50 1:0+100 2:0+20 | a 0:60,50+20 | b 0:70+20 | c 1:60,0+20 | d 1:20+20 | e 1:40+20 | g 1:60+20 | h 1:80+20 | s 2:0+20"},
    {"clear:left on a pushed row",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;">)"
         R"(<img id=g src="a.png" style="float:left;width:30px;height:10px;clear:left"><div class=m id=c style="height:5px)"
         R"(;"></div>)",
     "z 0:0+80 | f 1:0+40 | g 1:40+10 | c 0:80+5"},
    {"pushed, clear on a parent",
     R"(<div class=m id=z style="height:80px;"></div><img id=f src="a.png" style="float:left;width:30px;height:40px;">)"
         R"(<div id=p style="clear:left"><div class=m id=c style="height:10px;"></div></div><div class=m id=d style="heigh)"
         R"(t:5px;"></div>)",
     "z 0:0+80 | f 1:0+40 | p 1:40+10 | c 1:40+10 | d 1:50+5"},
    {"clear in the ended parent",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="height:20px"><div id=f style="float:left;width:3)"
         R"(0px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="heig)"
         R"(ht:30px;"></div></div><div class=m id=b style="height:5px;clear:left"></div></div><div class=m id=c style="hei)"
         R"(ght:30px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 0:50+50 1:0+60 | b 1:60+5 | c 0:70+30"},
    {"clear, zero height",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div cla)"
         R"(ss=m id=b style="height:0px;clear:left"></div><div class=m id=c style="height:30px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+60 | b 1:60+0 | c 1:60+30"},
    {"clear, zero height, end",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;"><div class=m style="heig)"
         R"(ht:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div cla)"
         R"(ss=m id=c style="height:30px;"></div><div class=m id=b style="height:0px;clear:left"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+60 | c 0:50+30 | b 1:60+0"},
    {"floats 5 parents deep break before",
     R"(<div class=m id=z style="height:90px;"></div><div id=p><div id=q><div id=f style="float:left;width:30px;"><div)"
         R"( class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=b style="hei)"
         R"(ght:5px;"></div></div></div><div class=m id=c style="height:5px;"></div>)",
     "z 0:0+90 | p 0:90+5 1:0+0 | q 0:90+5 1:0+0 | f 1:0+60 | b 0:90+5 | c 0:95+5"},
    {"margin 60 at the start",
     R"(<div id=f style="float:left;width:50px;margin-top:60px;height:60px;"></div><div class=m id=c style="height:10p)"
         R"(x;"></div>)",
     "f 0:60+40 1:0+20 | c 0:0+10"},
    {"margin 60 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:60px;height:60p)"
         R"(x;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:60+40 2:0+20 | c 0:50+10"},
    {"margin 60 after 100",
     R"(<div class=m id=z style="height:100px;"></div><div id=f style="float:left;width:50px;margin-top:60px;height:60)"
         R"(px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | f 1:60+40 2:0+20 | c 1:0+10"},
    {"margin 60 at the start, whole",
     R"(<div id=f style="float:left;width:50px;margin-top:60px;height:60px;contain:size;overflow:hidden"></div><div cl)"
         R"(ass=m id=c style="height:10px;"></div>)",
     "f 0:60+60 | c 0:0+10"},
    {"margin 60 after 50, whole",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:60px;height:60p)"
         R"(x;contain:size;overflow:hidden"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:60+60 | c 0:50+10"},
    {"flow: margin 60 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="margin-top:60px;height:60px"></div><div class=m )"
         R"(id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+60 | c 1:60+10"},
    {"margin 100 at the start",
     R"(<div id=f style="float:left;width:50px;margin-top:100px;height:60px;"></div><div class=m id=c style="height:10)"
         R"(px;"></div>)",
     "f 0:100+0 1:0+60 | c 0:0+10"},
    {"margin 100 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:100px;height:60)"
         R"(px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:100+0 2:0+60 | c 0:50+10"},
    {"margin 100 after 100",
     R"(<div class=m id=z style="height:100px;"></div><div id=f style="float:left;width:50px;margin-top:100px;height:6)"
         R"(0px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | f 1:100+0 2:0+60 | c 1:0+10"},
    {"margin 100 at the start, whole",
     R"(<div id=f style="float:left;width:50px;margin-top:100px;height:60px;contain:size;overflow:hidden"></div><div c)"
         R"(lass=m id=c style="height:10px;"></div>)",
     "f 0:100+60 | c 0:0+10"},
    {"margin 100 after 50, whole",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:100px;height:60)"
         R"(px;contain:size;overflow:hidden"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:100+60 | c 0:50+10"},
    {"flow: margin 100 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="margin-top:100px;height:60px"></div><div class=m)"
         R"( id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+60 | c 1:60+10"},
    {"margin 120 at the start",
     R"(<div id=f style="float:left;width:50px;margin-top:120px;height:60px;"></div><div class=m id=c style="height:10)"
         R"(px;"></div>)",
     "f 0:120+0 1:0+60 | c 0:0+10"},
    {"margin 120 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:120px;height:60)"
         R"(px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:120+0 2:0+60 | c 0:50+10"},
    {"margin 120 after 100",
     R"(<div class=m id=z style="height:100px;"></div><div id=f style="float:left;width:50px;margin-top:120px;height:6)"
         R"(0px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | f 1:120+0 2:0+60 | c 1:0+10"},
    {"margin 120 at the start, whole",
     R"(<div id=f style="float:left;width:50px;margin-top:120px;height:60px;contain:size;overflow:hidden"></div><div c)"
         R"(lass=m id=c style="height:10px;"></div>)",
     "f 0:120+60 | c 0:0+10"},
    {"margin 120 after 50, whole",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:120px;height:60)"
         R"(px;contain:size;overflow:hidden"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:120+60 | c 0:50+10"},
    {"flow: margin 120 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="margin-top:120px;height:60px"></div><div class=m)"
         R"( id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+60 | c 1:60+10"},
    {"margin 220 at the start",
     R"(<div id=f style="float:left;width:50px;margin-top:220px;height:60px;"></div><div class=m id=c style="height:10)"
         R"(px;"></div>)",
     "f 0:220+0 1:0+60 | c 0:0+10"},
    {"margin 220 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:220px;height:60)"
         R"(px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:220+0 2:0+60 | c 0:50+10"},
    {"margin 220 after 100",
     R"(<div class=m id=z style="height:100px;"></div><div id=f style="float:left;width:50px;margin-top:220px;height:6)"
         R"(0px;"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | f 1:220+0 2:0+60 | c 1:0+10"},
    {"margin 220 at the start, whole",
     R"(<div id=f style="float:left;width:50px;margin-top:220px;height:60px;contain:size;overflow:hidden"></div><div c)"
         R"(lass=m id=c style="height:10px;"></div>)",
     "f 0:220+60 | c 0:0+10"},
    {"margin 220 after 50, whole",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:50px;margin-top:220px;height:60)"
         R"(px;contain:size;overflow:hidden"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:220+60 | c 0:50+10"},
    {"flow: margin 220 after 50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="margin-top:220px;height:60px"></div><div class=m)"
         R"( id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 1:0+60 | c 1:60+10"},
    {"better break before an avoided one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px"><div class=m id=a style=")"
         R"(height:30px;"></div><div class=m id=b style="height:15px;"></div><div id=d class=m style="height:20px;break-be)"
         R"(fore:avoid"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+35 | a 0:50+30 | b 1:0+15 | d 1:15+20 | c 0:50+10"},
    // (A table is two boxes, its wrapper and its grid.)
    {"table narrower than it was asked for",
     R"(<div class=m id=z style="height:50px;"></div><div id=s class=m style="float:left;width:60px;height:30px"></div)"
         R"(><table id=f style="float:left;border-spacing:0"><col style="width:30px"><col style="width:30px;visibility:col)"
         R"(lapse"><tr><td id=a style="padding:0;height:30px"></td><td style="padding:0"></td></tr><tr><td id=b style="pad)"
         R"(ding:0;height:30px"></td><td style="padding:0"></td></tr></table><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | s 0:50+30 | f 0:60,50+50 0:60,50+50 1:0+10 1:0+10 | a 0:60,50+30 | b 0:60,80+20 1:0+10 | c 0:50+10"},
    {"flow root round a margin that reaches the break",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root"><div id=f class=m style="floa)"
         R"(t:left;width:50px;height:40px;margin-bottom:20px"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | f 1:0+40 | c 1:60+10"},
    {"the same in lines",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="display:flow-root;line-height:20px">XX<b id=f cl)"
         R"(ass=m style="float:left;width:50px;height:40px;margin-bottom:20px"></b></div><div class=m id=c style="height:1)"
         R"(0px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | f 1:0+40 | c 1:60+10"},
    {"float of no height clears a broken one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:90px"></div><div id)"
         R"(=g style="float:left;clear:left;width:10px;height:0"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+40 | g 1:40+0 | c 0:50+10"},
    {"block of no height clears one broken in lines",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px">XX<b id=f style="float:left;wi)"
         R"(dth:30px;height:90px"></b></div><div id=d style="clear:left;height:0"></div><div class=m id=c style="height:10)"
         R"(px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 0:50+50 1:0+40 | d 1:40+0 | c 1:40+10"},
    {"block of no height clears one put off in lines",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px">XX<b id=f class=m style="float)"
         R"(:left;width:30px;height:60px"></b></div><div id=d style="clear:left;height:0"></div><div class=m id=c style="h)"
         R"(eight:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 1:0+60 | d 1:60+0 | c 1:60+10"},
    {"block that clears the other side of one put off",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px">XX<b id=f class=m style="float)"
         R"(:left;width:30px;height:60px"></b></div><div id=d style="clear:right;height:10px"></div><div class=m id=c styl)"
         R"(e="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 1:0+60 | d 0:70+10 | c 0:80+10"},
    {"float after one put off in lines",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px">XX<b id=f class=m style="float)"
         R"(:left;width:30px;height:60px"></b></div><div id=g class=m style="float:right;width:30px;height:10px"></div><di)"
         R"(v class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 1:0+60 | g 1:70,0+10 | c 0:70+10"},
    {"line of no height clears over two",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:190px"></div><div i)"
         R"(d=p style="line-height:20px;orphans:1;widows:1">XX<br>XX<br style="clear:left"><span id=s style="display:inlin)"
         R"(e-block;width:10px;height:0;line-height:0;vertical-align:top"></span></div><div class=m id=c style="height:10p)"
         R"(x;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+100 2:0+40 | p 0:50+50 1:0+100 2:0+60 | s 2:40+0 | c 2:60+10"},
    {"float in lines moved by the answer of one before it",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=f sty)"
         R"(le="float:left;width:80px;"><i id=a style="display:block;height:10px"></i><i id=b style="display:block;break-b)"
         R"(efore:column;height:10px"></i></b><b id=g style="float:left;width:80px;height:70px"></b>X</div><div class=m id)"
         R"(=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 0:50+50 1:0+10 | a 0:50+10 | b 1:0+10 | g 1:10+70 | c 0:70+10"},
    {"left waits, right does not: cleared",
     R"(<div class=m id=z style="height:80px;"></div><div id=f class=m style="float:left;width:30px;height:40px"></div)"
         R"(><div id=g class=m style="float:right;width:30px;height:40px"></div><div id=h class=m style="float:right;width)"
         R"(:30px;height:70px"></div><div id=d style="clear:right;height:10px"></div><div class=m id=c style="height:5px;")"
         R"(></div>)",
     "z 0:0+80 | f 1:0+40 | g 1:70,0+40 | h 1:40,0+70 | d 1:70+10 | c 1:80+5"},
    {"many wait, the last on the right, cleared later",
     R"(<div class=m id=z style="height:80px;"></div><div id=a class=m style="float:left;width:80px;height:90px"></div)"
         R"(><div id=b class=m style="float:left;width:80px;height:90px"></div><div id=e class=m style="float:left;width:8)"
         R"(0px;height:90px"></div><div id=g class=m style="float:right;width:30px;height:20px"></div><div id=p style="hei)"
         R"(ght:130px"></div><div id=d style="clear:right;height:10px"></div>)",
     "z 0:0+80 | a 1:0+90 | b 2:0+90 | e 3:0+90 | g 4:70,0+20 | p 0:80+20 1:0+100 2:0+10 | d 4:20+10"},
    // By the text, as Firefox has it: below a float is below all of it.
    {"float, negative margin, below a broken one",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:80px;height:90px"></div><div id)"
         R"(=g style="float:right;width:80px;height:10px;margin-top:-5px"></div><div class=m id=c style="height:10px;"></d)"
         R"(iv>)",
     "z 0:0+50 | f 0:50+50 1:0+40 | g 1:20,35+10 | c 0:50+10"},
    // By the text, as Firefox has it: below a float is below all of it.
    {"the same, whole",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:80px;height:90px"></div><div id)"
         R"(=g class=m style="float:right;width:80px;height:10px;margin-top:-10px"></div><div class=m id=c style="height:1)"
         R"(0px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+40 | g 1:20,30+10 | c 0:50+10"},
    {"the same, clear",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:80px;height:90px"></div><div id)"
         R"(=g style="float:right;clear:left;width:10px;height:10px;margin-top:-10px"></div><div class=m id=c style="heigh)"
         R"(t:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+40 | g 1:90,30+10 | c 0:50+10"},
    // By the text, as Firefox has it: below a float is below all of it.
    {"the same in lines",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=f sty)"
         R"(le="float:left;width:80px;height:90px"></b><b id=g style="float:right;width:80px;height:10px;margin-top:-10px")"
         R"(></b>X</div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 0:50+50 1:0+40 | g 1:20,30+10 | c 0:70+10"},
    {"at the end of the flow, nothing goes on",
     R"(<div class=m id=z style="height:100px;"></div><div id=g class=m style="float:right;width:80px;height:10px;marg)"
         R"(in-top:-10px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+100 | g 0:20,90+10 | c 1:0+10"},
    // The end margin of a float is not cut, and what holds the float reaches over the end with it (both browsers).
    {"end margin cut, in a flow root",
     R"(<div id=p style="display:flow-root"><div class=m id=f style="height:100px;float:left;width:30px;margin-bottom:)"
         R"(20px"></div></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+120 | f 0:0+100 | c 1:0+10"},
    // As Firefox has it: the margin is in the last fragment.
    {"the same, divided",
     R"(<div id=p style="display:flow-root"><div id=f style="height:150px;float:left;width:30px;margin-bottom:20px"></)"
         R"(div></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+100 1:0+70 | f 0:0+100 1:0+50 | c 1:70+10"},
    {"margin half cut",
     R"(<div id=p style="display:flow-root"><div class=m id=f style="height:90px;float:left;width:30px;margin-bottom:2)"
         R"(0px"></div></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+110 | f 0:0+90 | c 1:0+10"},
    {"the same in lines",
     R"(<div id=p style="display:flow-root;line-height:20px"><b class=m id=f style="height:100px;float:left;width:30px)"
         R"(;margin-bottom:20px"></b></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+120 | f 0:0+100 | c 1:0+10"},
    {"margin half cut in lines",
     R"(<div id=p style="display:flow-root;line-height:20px"><b class=m id=f style="height:90px;float:left;width:30px;)"
         R"(margin-bottom:20px"></b></div><div class=m id=c style="height:10px;"></div>)",
     "p 0:0+110 | f 0:0+90 | c 1:0+10"},
    // A whole float is as high as its margin box, and one that may be divided as its border box.
    {"whole, blocks, at 50, 80 high, -50",
     R"(<div class=m id=z style="height:50px;"></div><div class=m id=f style="float:left;width:30px;height:80px;margin)"
         R"(-bottom:-50px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+80 | c 0:50+10"},
    {"whole, lines, at 50, 80 high, -50",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px"><b class=m id=f style="float:l)"
         R"(eft;width:30px;height:80px;margin-bottom:-50px"></b>aa</div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 | f 0:50+80 | c 0:70+10"},
    {"whole, blocks, at 0, 130 high, -50",
     R"(<div class=m id=f style="float:left;width:30px;height:130px;margin-bottom:-50px"></div><div class=m id=c style)"
         R"(="height:10px;"></div><div class=m id=d style="height:10px;clear:left"></div>)",
     "f 0:0+130 | c 0:0+10 | d 0:80+10"},
    {"whole, lines, at 0, 130 high, -50",
     R"(<div id=p style="line-height:20px"><b class=m id=f style="float:left;width:30px;height:130px;margin-bottom:-50)"
         R"(px"></b>aa</div><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:10px;clear:left">)"
         R"(</div>)",
     "p 0:0+20 | f 0:0+130 | c 0:20+10 | d 0:80+10"},
    {"divided, blocks, at 50, 80 high, -50",
     R"(<div class=m id=z style="height:50px;"></div><div id=f style="float:left;width:30px;height:80px;margin-bottom:)"
         R"(-50px"></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | f 0:50+50 1:0+30 | c 0:50+10"},
    {"divided, lines, at 50, 80 high, -50",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px"><b id=f style="float:left;widt)"
         R"(h:30px;height:80px;margin-bottom:-50px"></b>aa</div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+20 1:0+0 | f 0:50+50 1:0+30 | c 0:70+10"},
    {"divided, blocks, at 0, 130 high, -50",
     R"(<div id=f style="float:left;width:30px;height:130px;margin-bottom:-50px"></div><div class=m id=c style="height)"
         R"(:10px;"></div><div class=m id=d style="height:10px;clear:left"></div>)",
     "f 0:0+100 1:0+30 | c 0:0+10 | d 1:0+10"},
    {"divided, lines, at 0, 130 high, -50",
     R"(<div id=p style="line-height:20px"><b id=f style="float:left;width:30px;height:130px;margin-bottom:-50px"></b>)"
         R"(aa</div><div class=m id=c style="height:10px;"></div><div class=m id=d style="height:10px;clear:left"></div>)",
     "p 0:0+20 1:0+0 | f 0:0+100 1:0+30 | c 0:20+10 | d 1:0+10"},
    // What goes on is beside a float that goes on there too, one wider than what holds them as well.
    {"goes on below a float: 130 high, margin 10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 10px;height:130px"></div></div></div>)",
     "a 0:0+100 1:0+60 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+60 | f 0:50,0+10 | p 0:50,20+80 1:50,0+50"},
    {"goes on below a float: 160 high, margin 10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 10px;height:160px"></div></div></div>)",
     "a 0:0+100 1:0+90 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+90 | f 0:50,0+10 | p 0:50,20+80 1:50,0+80"},
    {"goes on below a float: 165 high, margin 10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 10px;height:165px"></div></div></div>)",
     "a 0:0+100 1:0+95 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+95 | f 0:50,0+10 | p 0:50,20+80 1:50,0+85"},
    {"goes on below a float: 170 high, margin 10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 10px;height:170px"></div></div></div>)",
     "a 0:0+100 1:0+100 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+100 | f 0:50,0+10 | p 0:50,20+80 1:50,0+90"},
    {"goes on below a float: 190 high, margin 10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 10px;height:190px"></div></div></div>)",
     "a 0:0+100 1:0+100 2:0+20 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+100 2:0+20 | f 0:50,0+10 | p 0:50,20+80 1:50,0+100 2:30,0+10"},
    {"goes on below a float: 165 high, margin 0",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 0px;height:165px"></div></div></div>)",
     "a 0:0+100 1:0+85 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+85 | f 0:50,0+10 | p 0:50,20+80 1:50,0+85"},
    {"goes on below a float: 165 high, margin -10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 -10px;height:165px"></div></div></div>)",
     "a 0:0+100 1:0+75 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+75 | f 0:50,0+10 | p 0:50,20+80 1:50,0+85"},
    {"goes on below a float: 260 high, margin 10",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root"><div class=m id=f style="height:10px;">)"
         R"(</div><div id=p style="float:right;margin:10px 0 10px;height:260px"></div></div></div>)",
     "a 0:0+100 1:0+100 2:0+90 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+100 2:0+90 | f 0:50,0+10 | p 0:50,20+80 1:50,0+100 2:30,0+80"},
    {"the same in text: 130 high",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root;line-height:20px"><b id=p style="float:r)"
         R"(ight;margin:10px 0;height:130px"></b></div></div>)",
     "a 0:0+100 1:0+50 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+50 | p 0:50,10+90 1:50,0+40"},
    {"the same in text: 165 high",
     R"(<div id=a style="width:30px"><div id=b style="float:left;width:30px;height:90px"></div><div id=c style="float:)"
         R"(left;width:50px;height:30px"></div><div id=d style="display:flow-root;line-height:20px"><b id=p style="float:r)"
         R"(ight;margin:10px 0;height:165px"></b></div></div>)",
     "a 0:0+100 1:0+85 | b 0:0+90 | c 0:90+10 1:0+20 | d 0:50,0+100 1:50,0+85 | p 0:50,10+90 1:50,0+75"},
    {"the float is narrower: context 40 wide, float 30",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:30px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:40px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 0:30,0+100 1:30,0+50 | e 0:30,0+100 1:30,0+50"},
    {"the float is narrower: context 60 wide, float 30",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:30px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:60px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 0:30,0+100 1:30,0+50 | e 0:30,0+100 1:30,0+50"},
    {"the float is narrower: context 70 wide, float 30",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:30px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:70px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 0:30,0+100 1:30,0+50 | e 0:30,0+100 1:30,0+50"},
    {"the float is narrower: context 100 wide, float 30",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:30px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:100px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 1:30+70 2:0+80 | e 1:30+70 2:0+80"},
    {"the float is wider: context 40 wide, float 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:40px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 0:60,0+100 1:60,0+50 | e 0:60,0+100 1:60,0+50"},
    {"the float is wider: context 60 wide, float 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:60px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 1:30+70 2:0+80 | e 1:30+70 2:0+80"},
    {"the float is wider: context 70 wide, float 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:70px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 1:30+70 2:0+80 | e 1:30+70 2:0+80"},
    {"the float is wider: context 100 wide, float 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:100px"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 1:30+70 2:0+80 | e 1:30+70 2:0+80"},
    {"auto width, float of 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 0:60,0+100 1:60,0+50 | e 0:60,0+100 1:60,0+50"},
    {"auto width, lines",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;line-height:20px">XX XX XX XX XX XX XX XX XX XX XX</div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 0:60,0+100 1:60,0+100 2:0+20"},
    {"clear on it too",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:60px;clear:right"><div id=e style="height:150px"></d)"
         R"(iv></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 1:30+70 2:0+80 | e 1:30+70 2:0+80"},
    {"what follows it",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div id=g style="float:left;clear:left;width:60px;he)"
         R"(ight:40px"></div><div id=d style="display:flow-root;width:60px"><div id=e style="height:110px"></div></div><di)"
         R"(v id=h style="display:flow-root;width:60px"><div class=m id=q style="height:10px;"></div></div>)",
     "b 0:0+90 | g 0:90+10 1:0+30 | d 1:30+70 2:0+40 | e 1:30+70 2:0+40 | h 2:40+10 | q 2:40+10"},
    // The first float leaves the line, and the second is where the line without it is: what is known of it is not of there.
    {"a later one moved by the first: 20 high, margin -15px 0 5px",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;"><b id=f style="float:right;margin:10px 0"><div style="h)"
         R"(eight:90px;width:40px"></div></b>XX XX XX <b id=g style="float:right;width:90px;margin:-15px 0 5px"><div style)"
         R"(="height:20px"></div></b>XX</div>)",
     "p 0:0+80 1:0+0 | f 0:60,10+90 | g 0:10,95+5 1:10,0+15"},
    {"a later one moved by the first: 40 high, margin -15px 0 5px",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;"><b id=f style="float:right;margin:10px 0"><div style="h)"
         R"(eight:90px;width:40px"></div></b>XX XX XX <b id=g style="float:right;width:90px;margin:-15px 0 5px"><div style)"
         R"(="height:40px"></div></b>XX</div>)",
     "p 0:0+80 1:0+0 | f 0:60,10+90 | g 0:10,95+5 1:10,0+35"},
    {"one put off with the first",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">X<br style="clear:left">X<br><b id=f class=m style="flo)"
         R"(at:left;width:50px;height:90px"></b>X<br style="clear:left"><b id=g style="float:left;width:30px;margin:-15px )"
         R"(0 5px"><div style="height:50px"></div></b>XX</div>)",
     "p 0:0+100 1:0+100 2:0+20 | f 1:0+90 | g 2:-15+50"},
    {"context 40 wide, a pushed float of 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:60px"></div><div id=d style="display:flow-root;width:40px"><div id=e style="height:150px"></div><)"
         R"(/div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:60,0+50 | e 0:30,0+100 1:60,0+50"},
    {"context auto, a pushed float of 60",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:60px"></div><div id=d style="display:flow-root"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:60,0+50 | e 0:30,0+100 1:60,0+50"},
    {"context 40 wide, a pushed float of 70",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=e style="height:150px"></div><)"
         R"(/div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+50 | e 0:30,0+100 1:40+50"},
    {"context auto, a pushed float of 70",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:70,0+50 | e 0:30,0+100 1:70,0+50"},
    {"context 40 wide, a pushed float of 100",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:100px"></div><div id=d style="display:flow-root;width:40px"><div id=e style="height:150px"></div>)"
         R"(</div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+50 | e 0:30,0+100 1:40+50"},
    // A width of nothing has room beside any float, at the top as anywhere.
    {"context auto, a pushed float of 100",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:100px"></div><div id=d style="display:flow-root"><div id=e style="height:150px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:100,0+50 | e 0:30,0+100 1:100,0+50"},
    {"the pushed one at the right, 70",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:right;cle)"
         R"(ar:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=e style="height:150px"></div>)"
         R"(</div>)",
     "b 0:0+90 | g 1:30,0+40 | d 0:30,0+100 1:40+50 | e 0:30,0+100 1:40+50"},
    {"lines in it, a pushed float of 70",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;line-height:20px">XX XX XX XX XX XX XX XX XX XX XX)"
         R"(</div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:70,0+100 2:0+20"},
    {"a float in it, a pushed float of 70",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><b id=p style="float:left;width:20px;h)"
         R"(eight:165px;margin-bottom:10px"></b></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+60 2:0+15 | p 0:30,0+100 1:40+60 2:0+5"},
    // A float that has begun is not put off for want of room for its end margin.
    {"a float that goes on below another: 150 high, margin 10",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=p style="float:left;width:20px)"
         R"(;height:150px;margin-bottom:10px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+60 | p 0:30,0+100 1:40+50"},
    {"a float that goes on below another: 155 high, margin 10",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=p style="float:left;width:20px)"
         R"(;height:155px;margin-bottom:10px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+65 | p 0:30,0+100 1:40+55"},
    {"a float that goes on below another: 160 high, margin 10",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=p style="float:left;width:20px)"
         R"(;height:160px;margin-bottom:10px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+70 | p 0:30,0+100 1:40+60"},
    {"a float that goes on below another: 165 high, margin 10",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=p style="float:left;width:20px)"
         R"(;height:165px;margin-bottom:10px"></div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+60 2:0+15 | p 0:30,0+100 1:40+60 2:0+5"},
    {"the same in text: 155 high, margin 10",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px;line-height:20px"><b id=p style="float:)"
         R"(left;width:20px;height:155px;margin-bottom:10px"></b>X</div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+65 | p 0:30,0+100 1:40+55"},
    {"the same in text: 165 high, margin 10",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px;line-height:20px"><b id=p style="float:)"
         R"(left;width:20px;height:165px;margin-bottom:10px"></b>X</div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+60 2:0+15 | p 0:30,0+100 1:40+60 2:0+5"},
    {"blocks in it",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=p style="float:left;width:20px)"
         R"(;margin-bottom:10px"><div class=m id=q style="height:100px"></div><div class=m id=y style="height:55px"></div>)"
         R"(</div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+65 | p 0:30,0+100 1:40+55 | q 0:30,0+100 | y 1:40+55"},
    {"blocks in it, 65",
     R"(<div id=b style="float:left;width:30px;height:90px"></div><div class=m id=g style="height:40px;float:left;clea)"
         R"(r:left;width:70px"></div><div id=d style="display:flow-root;width:40px"><div id=p style="float:left;width:20px)"
         R"(;margin-bottom:10px"><div class=m id=q style="height:100px"></div><div class=m id=y style="height:65px"></div>)"
         R"(</div></div>)",
     "b 0:0+90 | g 1:0+40 | d 0:30,0+100 1:40+60 2:0+75 | p 0:30,0+100 1:40+60 2:0+65 | q 0:30,0+100 | y 2:0+65"},
    {"a float at the start of a line that has no room, margin 0",
     R"(<div class=m id=z style="height:90px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=g sty)"
         R"(le="float:left;width:30px;margin-top:0px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+90 | p 1:0+20 | g 1:0+50"},
    {"the same, second line, margin 0",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(g style="float:left;width:30px;margin-top:0px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+20 | g 1:0+50"},
    {"the same after text, margin 0",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br>X<b id)"
         R"(=g style="float:left;width:30px;margin-top:0px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+20 | g 1:0+50"},
    {"a float at the start of a line that has no room, margin -15",
     R"(<div class=m id=z style="height:90px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=g sty)"
         R"(le="float:left;width:30px;margin-top:-15px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+90 | p 1:0+20 | g 1:-15+50"},
    {"the same, second line, margin -15",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(g style="float:left;width:30px;margin-top:-15px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+20 | g 1:-15+50"},
    {"the same after text, margin -15",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br>X<b id)"
         R"(=g style="float:left;width:30px;margin-top:-15px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+20 | g 1:-15+50"},
    {"a float at the start of a line that has no room, margin -5",
     R"(<div class=m id=z style="height:90px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=g sty)"
         R"(le="float:left;width:30px;margin-top:-5px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+90 | p 1:0+20 | g 1:-5+50"},
    {"the same, second line, margin -5",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(g style="float:left;width:30px;margin-top:-5px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+20 | g 1:-5+50"},
    {"the same after text, margin -5",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br>X<b id)"
         R"(=g style="float:left;width:30px;margin-top:-5px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+20 | g 1:-5+50"},
    {"after a clear in a line, margin 0",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=f cla)"
         R"(ss=m style="float:left;width:50px;height:30px"></b>X<br style="clear:left"><b id=g style="float:left;width:30p)"
         R"(x;margin-top:0px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+60 | p 0:60+40 1:0+20 | f 0:60+30 | g 1:0+50"},
    {"after a clear in a line, margin -15",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=f cla)"
         R"(ss=m style="float:left;width:50px;height:30px"></b>X<br style="clear:left"><b id=g style="float:left;width:30p)"
         R"(x;margin-top:-15px;"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+60 | p 0:60+40 1:0+20 | f 0:60+30 | g 1:-15+50"},
    {"a cleared line that has room, its float goes on",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1"><b id=f cla)"
         R"(ss=m style="float:left;width:50px;height:30px"></b>X<br style="clear:left"><b id=g style="float:left;width:30p)"
         R"(x;margin-top:0px;"><div style="height:50px"></div></b>XX<br>XX<br>XX</div>)",
     "z 0:0+50 | p 0:50+50 1:0+40 | f 0:50+30 | g 0:80+20 1:0+30"},
    {"no clear",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(g style="float:left;width:30px;margin-top:0px;"><div style="height:50px"></div></b>XX<br>XX<br>XX</div>)",
     "z 0:0+50 | p 0:50+50 1:0+40 | g 0:70+30 1:0+20"},
    // A float on the first line goes where that line does, also when what it clears keeps the line down.
    {"a float put off, 90 high, and one after a clear of it, margin 0",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:90px"></b>X<br style="clear:left"><b id=g style="float:left;widt)"
         R"(h:30px;margin-top:0px"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+90 | g 2:0+50"},
    {"a float put off, 90 high, and one after a clear of it, margin -15",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:90px"></b>X<br style="clear:left"><b id=g style="float:left;widt)"
         R"(h:30px;margin-top:-15px"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+90 | g 2:-15+50"},
    {"a float put off, 85 high, and one after a clear of it, margin 0",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:85px"></b>X<br style="clear:left"><b id=g style="float:left;widt)"
         R"(h:30px;margin-top:0px"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+85 | g 2:0+50"},
    {"a float put off, 85 high, and one after a clear of it, margin -15",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:85px"></b>X<br style="clear:left"><b id=g style="float:left;widt)"
         R"(h:30px;margin-top:-15px"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+85 | g 2:-15+50"},
    {"a float put off, 80 high, and one after a clear of it, margin 0",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:80px"></b>X<br style="clear:left"><b id=g style="float:left;widt)"
         R"(h:30px;margin-top:0px"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+0 | f 1:0+80 | g 1:80+20 2:0+30"},
    {"a float put off, 80 high, and one after a clear of it, margin -15",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:80px"></b>X<br style="clear:left"><b id=g style="float:left;widt)"
         R"(h:30px;margin-top:-15px"><div style="height:50px"></div></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+0 | f 1:0+80 | g 1:65+35 2:0+15"},
    {"a whole one after it",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:90px"></b>X<br style="clear:left"><b id=g class=m style="float:l)"
         R"(eft;width:30px;height:10px"></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+90 | g 2:0+10"},
    {"a whole one after it, on the other side",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:90px"></b>X<br style="clear:left"><b id=g class=m style="float:r)"
         R"(ight;width:30px;height:10px"></b>XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+90 | g 2:70,0+10"},
    {"nothing after it",
     R"(<div class=m id=z style="height:70px;"></div><div id=p style="line-height:20px;orphans:1;widows:1">X<br><b id=)"
         R"(f class=m style="float:left;width:50px;height:90px"></b>X<br style="clear:left">XX</div>)",
     "z 0:0+70 | p 0:70+30 1:0+100 2:0+20 | f 1:0+90"},
    {"br-clear-all",
     R"(<div id=f style="float:left;width:50%;height:350px"></div><div id=b style="line-height:20px"><br clear="all"><)"
         R"(/div><div id=c style="height:50px"></div>)",
     "f 0:0+100 1:0+100 2:0+100 3:0+50 | b 0:0+100 1:0+100 2:0+100 3:0+50 | c 3:50+50"},
    {"class-c 000",
     R"(<div id=a style="height:50px"></div><div id=b><div id=f style="float:left;width:100%;height:50px"></div><div i)"
         R"(d=d style="break-inside:avoid;clear:left"><div id=g style="float:left;width:100%;height:10px"></div><div id=e )"
         R"(style="height:10px"></div><div id=h style="height:90px"></div></div></div>)",
     "a 0:0+50 | b 0:50+50 1:0+100 | f 0:50+50 | d 1:0+100 | g 1:0+10 | e 1:0+10 | h 1:10+90"},
    {"class-c 001",
     R"(<div id=a style="height:50px"></div><div id=f style="float:left;width:100%;height:50px"></div><div id=b><div i)"
         R"(d=d style="clear:both;height:10px"><div id=g style="float:left;width:100%;height:100px"></div></div></div>)",
     "a 0:0+50 | f 0:50+50 | b 0:50+50 1:0+10 | d 1:0+10 | g 1:0+100"},
    {"class-c 002",
     R"(<div id=p style="width:200%"><div id=a style="width:50%;height:50px"></div><div id=f style="float:left;width:5)"
         R"(0%;height:40px"></div><div id=b style="clear:both;width:50%"><div id=g style="float:left;width:10px;height:10p)"
         R"(x"></div><div id=c style="clear:both;display:flow-root;break-inside:avoid;height:100px"></div></div></div>)",
     "p 0:0+100 1:0+100 | a 0:0+50 | f 0:50+40 | b 0:90+10 1:0+100 | g 0:90+10 | c 1:0+100"},
    {"class-c 003",
     R"(<div id=p style="width:200%"><div id=a style="width:50%;height:50px"></div><div id=f style="float:left;width:5)"
         R"(0%;height:40px"></div><div id=b style="clear:both;width:50%"><div id=g style="float:left;width:100%;height:5px)"
         R"("></div><div id=c style="display:flow-root;break-inside:avoid;width:50px;height:100px"></div></div></div>)",
     "p 0:0+100 1:0+100 | a 0:0+50 | f 0:50+40 | b 0:90+10 1:0+100 | g 0:90+5 | c 1:0+100"},
    {"float 005, 007, 008: 100",
     R"(<div id=a style="height:70px"></div><div id=f style="float:left;break-inside:avoid;width:100%;height:100px"></)"
         R"(div><div id=d style="display:flow-root;width:100%;height:230px"></div>)",
     "a 0:0+70 | f 1:0+100 | d 0:70+30 1:100+0 2:0+100 3:0+100"},
    {"float 005, 007, 008: 150",
     R"(<div id=a style="height:70px"></div><div id=f style="float:left;break-inside:avoid;width:100%;height:150px"></)"
         R"(div><div id=d style="display:flow-root;width:100%;height:180px"></div>)",
     "a 0:0+70 | f 1:0+100 2:0+50 | d 0:70+30 1:100+0 2:50+50 3:0+100"},
    {"float 005, 007, 008: 250",
     R"(<div id=a style="height:70px"></div><div id=f style="float:left;break-inside:avoid;width:100%;height:250px"></)"
         R"(div><div id=d style="display:flow-root;width:100%;height:80px"></div>)",
     "a 0:0+70 | f 1:0+100 2:0+100 3:0+50 | d 0:70+30 1:100+0 2:100+0 3:50+50"},
    {"float 015 (200 high)",
     R"(<div id=a style="height:50px"></div><div id=f style="float:left;margin-bottom:1px;width:100%;height:50px"><div)"
         R"( id=b style="height:75px"></div></div>)",
     "a 0:0+50 | f 1:0+50 | b 1:0+75"},
    {"inline-with-float 004",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span><div id=f sty)"
         R"(le="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b style="display:inline-block;vertical-)"
         R"(align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-block;vertical-align:top;width:100%;he)"
         R"(ight:25px"></b><br><b id=d style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b i)"
         R"(d=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=g style="display:inli)"
         R"(ne-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style="display:inline-block;vertical-align)"
         R"(:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;vertical-align:top;width:100%;height:)"
         R"(25px"></b><br><b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=z s)"
         R"(tyle="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"floats-clear-multicol 000",
     R"(<div id=p style="width:100%"><div id=f style="float:left;width:15px;height:250px"></div><div id=g style="float)"
         R"(:right;width:15px;height:250px"></div></div><div id=c style="border-bottom:3px solid;line-height:20px"><br cle)"
         R"(ar="all"></div>)",
     "p 0:0+0 1:0+0 2:0+0 | f 0:0+100 1:0+100 2:0+50 | g 0:85,0+100 1:85,0+100 2:85,0+50 | c 0:0+100 1:0+100 2:0+53"},
    {"floats-clear-multicol 001",
     R"(<div id=p style="width:100%;line-height:20px"><div id=f style="float:left;width:15px;height:250px"></div><div )"
         R"(id=g style="float:right;width:15px;height:250px"></div><br clear="all"></div><div id=c style="border-bottom:3p)"
         R"(x solid"></div>)",
     "p 0:0+100 1:0+100 2:0+50 | f 0:0+100 1:0+100 2:0+50 | g 0:85,0+100 1:85,0+100 2:85,0+50 | c 2:50+3"},
    {"inline-with-float 004, relative",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="position:relative;top:-10px;height:150p)"
         R"(x"></div><span style="position:relative;top:-10px;"><div id=f style="float:left;break-inside:avoid;width:100%;)"
         R"(height:125px"></div><b id=b style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b )"
         R"(id=c style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=d style="display:inl)"
         R"(ine-block;vertical-align:top;width:100%;height:25px"></b><br><b id=e style="display:inline-block;vertical-alig)"
         R"(n:top;width:100%;height:25px"></b><br><b id=g style="display:inline-block;vertical-align:top;width:100%;height)"
         R"(:25px"></b><br><b id=h style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=q )"
         R"(style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=y style="display:inline-b)"
         R"(lock;vertical-align:top;width:100%;height:25px"></b><br><b id=z style="display:inline-block;vertical-align:top)"
         R"(;width:100%;height:25px"></b><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:-10+100 1:-10+50 | f 2:-10+100 3:-10+25 | b 1:40+25 | c 1:65+25 | d 3:15+25 | e 3:40+25 | g 3:65+25 | h 4:-10+25 | q 4:15+25 | y 4:40+25 | z 4:65+25"},
    {"inline-with-float 004, the span alone",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span style="positi)"
         R"(on:relative;top:-10px;"><div id=f style="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b )"
         R"(style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-b)"
         R"(lock;vertical-align:top;width:100%;height:25px"></b><br><b id=d style="display:inline-block;vertical-align:top)"
         R"(;width:100%;height:25px"></b><br><b id=e style="display:inline-block;vertical-align:top;width:100%;height:25px)"
         R"("></b><br><b id=g style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style)"
         R"(="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;)"
         R"(vertical-align:top;width:100%;height:25px"></b><br><b id=y style="display:inline-block;vertical-align:top;widt)"
         R"(h:100%;height:25px"></b><br><b id=z style="display:inline-block;vertical-align:top;width:100%;height:25px"></b)"
         R"(><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:-10+100 3:-10+25 | b 1:40+25 | c 1:65+25 | d 3:15+25 | e 3:40+25 | g 3:65+25 | h 4:-10+25 | q 4:15+25 | y 4:40+25 | z 4:65+25"},
    {"inline-with-float 004, the block alone",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="position:relative;top:-10px;height:150p)"
         R"(x"></div><span><div id=f style="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b style="di)"
         R"(splay:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-block;vert)"
         R"(ical-align:top;width:100%;height:25px"></b><br><b id=d style="display:inline-block;vertical-align:top;width:10)"
         R"(0%;height:25px"></b><br><b id=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br)"
         R"(><b id=g style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style="display)"
         R"(:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;vertical-)"
         R"(align:top;width:100%;height:25px"></b><br><b id=y style="display:inline-block;vertical-align:top;width:100%;he)"
         R"(ight:25px"></b><br><b id=z style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br></sp)"
         R"(an></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:-10+100 1:-10+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"a whole float in a relative span",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:50px"></div><span style="positio)"
         R"(n:relative;top:-10px;"><b class=m id=f style="float:left;width:30px;height:60px"></b>XX<br>XX<br>XX<br>XX<br>X)"
         R"(X</span></div>)",
     "p 0:0+100 1:0+60 | a 0:0+50 | f 1:-10+60"},
    {"a divided float in a relative span",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:50px"></div><span style="positio)"
         R"(n:relative;top:-10px;"><b id=f style="float:left;width:30px;height:80px"></b>XX<br>XX<br>XX<br>XX<br>XX</span>)"
         R"(</div>)",
     "p 0:0+100 1:0+60 | a 0:0+50 | f 0:40+50 1:-10+30"},
    {"align-content start",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:start"><div id=d style="height)"
         R"(:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c style="heig)"
         R"(ht:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avoid;width)"
         R"(:30px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g style=")"
         R"(float:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content center",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:center"><div id=d style="heigh)"
         R"(t:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c style="hei)"
         R"(ght:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avoid;widt)"
         R"(h:30px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g style=)"
         R"("float:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content end",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:end"><div id=d style="height:0)"
         R"("><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c style="height)"
         R"(:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avoid;width:3)"
         R"(0px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g style="fl)"
         R"(oat:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content baseline",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:baseline"><div id=d style="hei)"
         R"(ght:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c style="h)"
         R"(eight:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avoid;wi)"
         R"(dth:30px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g styl)"
         R"(e="float:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content last baseline",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:last baseline"><div id=d style)"
         R"(="height:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c sty)"
         R"(le="height:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avo)"
         R"(id;width:30px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g)"
         R"( style="float:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content unsafe center",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:unsafe center"><div id=d style)"
         R"(="height:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c sty)"
         R"(le="height:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avo)"
         R"(id;width:30px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g)"
         R"( style="float:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content unsafe end",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:unsafe end"><div id=d style="h)"
         R"(eight:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c style=)"
         R"("height:50px;break-inside:avoid"></div></div>X<br><div id=f style="float:right;height:50px;break-inside:avoid;)"
         R"(width:30px"></div>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div id=q>X<br>X<br>X<div id=g st)"
         R"(yle="float:right;height:50px;break-inside:avoid;width:30px"></div></div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | f 2:70,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20 | g 3:70,0+50"},
    {"align-content center, no float",
     R"(<div id=p style="height:390px;line-height:20px;orphans:1;widows:1;align-content:center"><div id=d style="heigh)"
         R"(t:0"><div id=s style="padding:4px"><div id=b style="height:50px;break-inside:avoid"></div><div id=c style="hei)"
         R"(ght:50px;break-inside:avoid"></div></div>X<br>X<br>X<div id=h style="border:1px solid;margin:10px"></div><div )"
         R"(id=q>X<br>X<br>X</div>X</div></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+90 | d 0:0+0 1:0+0 2:0+0 3:0+0 | s 0:0+100 1:0+54 | b 0:4,4+50 | c 1:4,0+50 | h 2:10,30+2 | q 2:42+58 3:0+20"},
    {"white space at the start of the span",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span> <div id=f st)"
         R"(yle="float:left;break-inside:avoid;width:100%;height:125px"></div> <b id=b style="display:inline-block;vertica)"
         R"(l-align:top;width:100%;height:25px"></b><br> <b id=c style="display:inline-block;vertical-align:top;width:100%)"
         R"(;height:25px"></b><br> <b id=d style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br>)"
         R"( <b id=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br> <b id=g style="displa)"
         R"(y:inline-block;vertical-align:top;width:100%;height:25px"></b><br> <b id=h style="display:inline-block;vertica)"
         R"(l-align:top;width:100%;height:25px"></b><br> <b id=q style="display:inline-block;vertical-align:top;width:100%)"
         R"(;height:25px"></b><br> <b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br>)"
         R"( <b id=z style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br> </span> </div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"white space before the float",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span> <div id=f st)"
         R"(yle="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b style="display:inline-block;vertical)"
         R"(-align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-block;vertical-align:top;width:100%;h)"
         R"(eight:25px"></b><br><b id=d style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b )"
         R"(id=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=g style="display:inl)"
         R"(ine-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style="display:inline-block;vertical-alig)"
         R"(n:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;vertical-align:top;width:100%;height)"
         R"(:25px"></b><br><b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=z )"
         R"(style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"white space after the float",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span><div id=f sty)"
         R"(le="float:left;break-inside:avoid;width:100%;height:125px"></div> <b id=b style="display:inline-block;vertical)"
         R"(-align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-block;vertical-align:top;width:100%;h)"
         R"(eight:25px"></b><br><b id=d style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b )"
         R"(id=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=g style="display:inl)"
         R"(ine-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style="display:inline-block;vertical-alig)"
         R"(n:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;vertical-align:top;width:100%;height)"
         R"(:25px"></b><br><b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=z )"
         R"(style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"white space at the end",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span><div id=f sty)"
         R"(le="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b style="display:inline-block;vertical-)"
         R"(align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-block;vertical-align:top;width:100%;he)"
         R"(ight:25px"></b><br><b id=d style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b i)"
         R"(d=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=g style="display:inli)"
         R"(ne-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style="display:inline-block;vertical-align)"
         R"(:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;vertical-align:top;width:100%;height:)"
         R"(25px"></b><br><b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=z s)"
         R"(tyle="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br> </span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"white space between lines",
     R"(<div id=p style="orphans:1;widows:1;line-height:20px"><div id=a style="height:150px"></div><span><div id=f sty)"
         R"(le="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b style="display:inline-block;vertical-)"
         R"(align:top;width:100%;height:25px"></b><br> <b id=c style="display:inline-block;vertical-align:top;width:100%;h)"
         R"(eight:25px"></b><br> <b id=d style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br> <)"
         R"(b id=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br> <b id=g style="display:)"
         R"(inline-block;vertical-align:top;width:100%;height:25px"></b><br> <b id=h style="display:inline-block;vertical-)"
         R"(align:top;width:100%;height:25px"></b><br> <b id=q style="display:inline-block;vertical-align:top;width:100%;h)"
         R"(eight:25px"></b><br> <b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br> <)"
         R"(b id=z style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"a line-height of normal",
     R"(<div id=p style="orphans:1;widows:1;line-height:normal;font-size:16px"><div id=a style="height:150px"></div><s)"
         R"(pan><div id=f style="float:left;break-inside:avoid;width:100%;height:125px"></div><b id=b style="display:inlin)"
         R"(e-block;vertical-align:top;width:100%;height:25px"></b><br><b id=c style="display:inline-block;vertical-align:)"
         R"(top;width:100%;height:25px"></b><br><b id=d style="display:inline-block;vertical-align:top;width:100%;height:2)"
         R"(5px"></b><br><b id=e style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=g st)"
         R"(yle="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br><b id=h style="display:inline-blo)"
         R"(ck;vertical-align:top;width:100%;height:25px"></b><br><b id=q style="display:inline-block;vertical-align:top;w)"
         R"(idth:100%;height:25px"></b><br><b id=y style="display:inline-block;vertical-align:top;width:100%;height:25px">)"
         R"(</b><br><b id=z style="display:inline-block;vertical-align:top;width:100%;height:25px"></b><br></span></div>)",
     "p 0:0+100 1:0+100 2:0+100 3:0+100 4:0+100 | a 0:0+100 1:0+50 | f 2:0+100 3:0+25 | b 1:50+25 | c 1:75+25 | d 3:25+25 | e 3:50+25 | g 3:75+25 | h 4:0+25 | q 4:25+25 | y 4:50+25 | z 4:75+25"},
    {"one line that ends in a break that clears, after a box",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=a style="height:20px"></div><div id=b style=)"
         R"("line-height:20px">X<br clear="all"></div><div id=c style="height:30px"></div>)",
     "f 0:0+100 1:0+100 2:0+50 | a 0:0+20 | b 0:20+80 1:0+100 2:0+50 | c 2:50+30"},
    {"two lines, the last clears, after a box",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=a style="height:20px"></div><div id=b style=)"
         R"("line-height:20px">X<br>X<br clear="all"></div><div id=c style="height:30px"></div>)",
     "f 0:0+100 1:0+100 2:0+50 | a 0:0+20 | b 0:20+80 1:0+100 2:0+50 | c 2:50+30"},
    {"a box of a height in a cleared one",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=b style="clear:left"><div id=c style="height)"
         R"(:30px"></div></div>)",
     "f 0:0+100 1:0+100 2:0+50 | b 2:50+30 | c 2:50+30"},
    {"a box of a height, three deep, in a cleared one",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=b style="clear:left"><div id=d><div id=c sty)"
         R"(le="height:30px"></div></div></div>)",
     "f 0:0+100 1:0+100 2:0+50 | b 2:50+30 | d 2:50+30 | c 2:50+30"},
    {"a flow root in a cleared box",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=b style="clear:left"><div id=c style="height)"
         R"(:30px;display:flow-root"></div></div>)",
     "f 0:0+100 1:0+100 2:0+50 | b 2:50+30 | c 2:50+30"},
    {"a flow root with a border in a cleared box",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=b style="clear:left"><div id=c style="border)"
         R"(:5px solid;display:flow-root"><div id=d style="height:20px"></div></div></div>)",
     "f 0:0+100 1:0+100 2:0+50 | b 2:50+30 | c 2:50+30 | d 2:5,55+20"},
    {"text in a cleared box",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=b style="clear:left;line-height:20px">X<br>X)"
         R"(</div><div id=c style="height:30px"></div>)",
     "f 0:0+100 1:0+100 2:0+50 | b 2:50+40 | c 2:90+10 3:0+20"},
    {"a cleared box of a height with a border",
     R"(<div id=f style="float:left;width:50%;height:250px"></div><div id=b style="clear:left;border:5px solid;height:)"
         R"(60px"><div id=c style="height:30px"></div></div>)",
     "f 0:0+100 1:0+100 2:0+50 | b 2:50+50 3:0+20 | c 2:5,55+30"},
    // By the text alone: `widows` is of the lines there are in the next fragmentainer, beside what goes on there.
    {"lines left beside a float that goes on, in the text",
     R"(<div id=z style="height:60px"></div><div style="line-height:20px;orphans:1;widows:2"><b id=f style=")"
         R"(float:left;width:50%;height:60px"></b><b id=b style="display:inline-block;vertical-align:top;width:4)"
         R"(0px;height:20px"></b> <b id=c style="display:inline-block;vertical-align:top;width:40px;height:20px")"
         R"(></b> <b id=d style="display:inline-block;vertical-align:top;width:40px;height:20px"></b> <b id=e st)"
         R"(yle="display:inline-block;vertical-align:top;width:40px;height:20px"></b> </div>)",
     "z 0:0+60 | f 0:60+40 1:0+20 | b 0:50,60+20 | c 0:50,80+20 | d 1:50,0+20 | e 1:20+20"},
    {"lines left beside a float that goes on, before the text",
     R"(<div id=z style="height:60px"></div><div id=f style="float:left;width:50%;height:60px"></div><div st)"
         R"(yle="line-height:20px;orphans:1;widows:2"><b id=b style="display:inline-block;vertical-align:top;wid)"
         R"(th:40px;height:20px"></b> <b id=c style="display:inline-block;vertical-align:top;width:40px;height:2)"
         R"(0px"></b> <b id=d style="display:inline-block;vertical-align:top;width:40px;height:20px"></b> <b id=)"
         R"(e style="display:inline-block;vertical-align:top;width:40px;height:20px"></b> </div>)",
     "z 0:0+60 | f 0:60+40 1:0+20 | b 0:50,60+20 | c 0:50,80+20 | d 1:50,0+20 | e 1:20+20"},
    {"lines left beside a float that goes on, as high as what is in it",
     R"(<div id=z style="height:60px"></div><div id=f style="float:left;width:50%"><div style="height:60px">)"
         R"(</div></div><div style="line-height:20px;orphans:1;widows:2"><b id=b style="display:inline-block;ver)"
         R"(tical-align:top;width:40px;height:20px"></b> <b id=c style="display:inline-block;vertical-align:top;)"
         R"(width:40px;height:20px"></b> <b id=d style="display:inline-block;vertical-align:top;width:40px;heigh)"
         R"(t:20px"></b> <b id=e style="display:inline-block;vertical-align:top;width:40px;height:20px"></b> </d)"
         R"(iv>)",
     "z 0:0+60 | f 0:60+40 1:0+20 | b 0:50,60+20 | c 0:50,80+20 | d 1:50,0+20 | e 1:20+20"},
    {"fewer lines left where such a float ends",
     R"(<div id=z style="height:60px"></div><div style="line-height:20px;orphans:1;widows:3"><b id=f style=")"
         R"(float:left;width:50%;height:50px"></b><b id=b style="display:inline-block;vertical-align:top;width:4)"
         R"(0px;height:20px"></b> <b id=c style="display:inline-block;vertical-align:top;width:40px;height:20px")"
         R"(></b> <b id=d style="display:inline-block;vertical-align:top;width:40px;height:20px"></b> <b id=e st)"
         R"(yle="display:inline-block;vertical-align:top;width:40px;height:20px"></b> <b id=g style="display:inl)"
         R"(ine-block;vertical-align:top;width:40px;height:20px"></b> </div>)",
     "z 0:0+60 | f 0:60+40 1:0+10 | b 0:50,60+20 | c 1:50,0+20 | d 1:20+20 | e 1:60,20+20 | g 1:40+20"},
};

TEST(FragmentFloats, OfBlocksGoOnBesideTheFlow) {
  for (const Probe & k : kFloats) {
    Flow f(k.body);
    ASSERT_NE(f.root, nullptr) << k.name;
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field << " " << b.message;
    EXPECT_EQ(places(f, b, k.want), k.want) << k.name << "\n  " << k.body;
    EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
  }
}

std::string all_of(const Flow & f, const Broken & b) {
  std::string out;
  for (const auto & [id, where] : rects(f, b)) {
    out += id + " " + where + " | ";
  }
  return out + std::to_string(b.pieces.size());
}

// Floats of every kind among nested blocks and in text: whole ones, ones that may be divided, with boxes and with text in them.
std::string page_of(std::mt19937 & rng) {
  auto one = [&](std::initializer_list<const char *> of) { return std::string(*(of.begin() + rng() % of.size())); };
  auto chance = [&](unsigned percent) { return rng() % 100 < percent; };
  const char * next = "sabcdefpyzghqt";
  std::function<std::string(int, bool)> box = [&](int depth, bool text) -> std::string {
    if (!*next) {
      return "";
    }
    std::string out = std::string(text ? "<b id=" : "<div id=") + *next++, style;
    const bool floats = text || chance(50);
    if (floats) {
      style = "float:" + one({"left", "right"}) + ";width:" + one({"20", "30", "50", "80"}) + "px;";
    }
    if (chance(20)) {
      style += "clear:" + one({"left", "right", "both"}) + ";";
    }
    if (chance(30)) {
      style += "margin:" + one({"5", "10", "-5"}) + "px 0 " + one({"5", "10", "-5"}) + "px;";
    }
    const char * end = text ? "</b>" : "</div>";
    if (chance(35)) {
      return out + " class=m style=\"" + style + "height:" + one({"10", "30", "50", "70", "90"}) + "px\">" + end;
    }
    if (chance(20)) {
      return out + " style=\"" + style + "height:" + one({"10", "50", "90", "130", "240"}) + "px\">" + end;
    }
    if (!text && chance(40)) {
      out += " style=\"" + style + "line-height:20px;orphans:1;widows:1\">";
      for (unsigned k = 1 + rng() % 7; k; k--) {
        out += "XX" + (chance(30) ? box(3, true) : "") + (chance(20) ? "<br style=\"clear:both\">" : "<br>");
      }
      return out + end;
    }
    if (chance(15)) {
      style += "display:flow-root;";
    }
    out += " style=\"" + style + "\">";
    for (unsigned k = depth < 3 ? rng() % 4 : 0; k; k--) {
      out += box(depth + 1, false);
    }
    return out + end;
  };
  std::string all;
  while (*next) {
    all += box(0, false);
  }
  return all;
}

// With room for all of it, being in a fragmentainer changes nothing; and in less nothing is lost: every box is there, a whole one
// once, in fragments that follow one another.
TEST(FragmentFloats, RandomPages) {
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  size_t divided = 0;
  for (unsigned seed = 0; seed < 300; seed++) {
    std::mt19937 rng(seed);
    const std::string body = page_of(rng);
    Flow f(body), g(body);
    const Broken a = lay(f, none), b = lay(g, high_of(100000 * 64));
    ASSERT_EQ(b.result, GLAY_OK) << b.message << " " << seed << " " << body;
    ASSERT_EQ(all_of(f, a), all_of(g, b)) << seed << " " << body;
    const auto whole = rects(f, a);
    for (int room : {100, 61, 173, 30}) {
      const Broken c = lay(g, high_of(room * 64));
      ASSERT_EQ(c.result, GLAY_OK) << c.message << " " << seed << " " << room << " " << body;
      ASSERT_TRUE(c.refused.empty()) << c.refused[0] << " " << seed << " " << body;
      const auto parts = rects(g, c);
      ASSERT_EQ(parts.size(), whole.size()) << seed << " " << room << " " << body;
      for (const auto & [id, where] : parts) {
        std::istringstream in(where);
        int last = -1;
        size_t n = 0;
        for (std::string at; in >> at; n++) {
          const int piece = std::stoi(at);
          ASSERT_TRUE(last < 0 || piece == last + 1) << id << " " << where << " " << seed << " " << room << " " << body;
          last = piece;
        }
        if (body.find("id=" + id + " class=m") != std::string::npos) {
          ASSERT_EQ(n, 1u) << id << " " << where << " " << seed << " " << room << " " << body;
        }
        divided += n > 1;
      }
    }
  }
  EXPECT_GT(divided, 1000u);
}

// On pages the rest of a whole float that is taller than one is on the next, and what clears it is below that.
TEST(FragmentFloats, WholeOnesAreSlicedOnPages) {
  const struct {
    const char * body, * want;
  } rows[] = {
      {R"(<div id=f class=m style="float:left;width:50px;height:130px"></div><div id=c class=m style="height:10px"></div><div id=d class=m style="clear:left;height:10px"></div>)",
          "c 0:0+10 | d 1:30+10"},
      {R"(<div id=p style="line-height:20px">XX<b id=f class=m style="float:left;width:50px;height:130px"></b><br style="clear:left">XX</div>)", "p 0:0+100 1:0+50"},
  };
  for (const auto & row : rows) {
    Flow f(row.body);
    Rooms in;
    in.kind = GLAY_FRAGMENTATION_PAGE;
    const Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << b.message;
    EXPECT_TRUE(b.refused.empty()) << b.refused[0];
    EXPECT_EQ(places(f, b, row.want), row.want) << row.body << "\n  " << all_of(f, b);
  }
}

// Its end margin is in its last fragment alone, whether it is in a block or in text.
TEST(FragmentFloats, ASlicedOneHasItsEndMarginOnItsLastPage) {
  for (const char * body : {R"(<div id=f class=m style="float:left;width:50px;height:130px;margin-bottom:20px"></div>)",
           R"(<div id=p style="line-height:20px">XX<b id=f class=m style="float:left;width:50px;height:130px;margin-bottom:20px"></b></div>)"}) {
    Flow f(body);
    Rooms in;
    in.kind = GLAY_FRAGMENTATION_PAGE;
    const Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << b.message;
    std::string got;
    for (const GLAY_LayoutResult * r : b.pieces) {
      std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(r)};
      while (!todo.empty()) {
        const GLAY_Fragment * at = todo.back();
        todo.pop_back();
        for (size_t i = 0; i < glay_fragment_child_count(at); i++) {
          const GLAY_Fragment * c = glay_fragment_child(at, i);
          if (glay_fragment_box(c) && glay_box_node(glay_fragment_box(c)) == f.p.el("#f")) {
            got += std::to_string(glay_unit_to_raw(glay__fragment_child_used(at, i)->margin[2]) / 64) + " ";
          }
          else {
            todo.push_back(c);
          }
        }
      }
    }
    EXPECT_EQ(got, "0 20 ") << body;
  }
}

// The paragraph after the empty block is nothing but the float and the end of the padded box, whose line does not fit
// below the float in the first column: its break is at byte 0 of a text of no bytes.
TEST(FragmentFloats, ALineOfPaddingAloneGoesOnFromBelowItsFloat) {
  Flow f(R"(<div style="columns:2;column-gap:4px"><span style="padding:2px"><div></div><div id=f style="float:right">XX XX XX</div></span></div>)");
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field << " " << b.message;
  EXPECT_EQ(places(f, b, "f"), "f 0:20+60");
}

TEST(FragmentFloats, FailedAllocations) {
  const char * const rows[] = {
      R"(<div id=z class=m style="height:50px"></div><div id=f style="float:left;width:30px"><div id=a class=m style="height:30px"></div><div id=b class=m style="height:40px"></div></div><div id=g class=m style="float:left;width:30px;height:60px"></div><div id=c class=m style="height:10px"></div>)",
      R"(<div id=p style="line-height:20px;orphans:1;widows:1">XX<br>XX<br><b id=f style="float:left;width:30px;height:90px"></b>XX<br>XX<b id=g class=m style="float:right;width:30px;height:60px"></b></div><div id=c class=m style="height:10px;clear:both"></div>)",
      R"x(<div id=z class=m style="height:50px"></div><div id=f style="float:left;width:50px;height:100px;shape-outside:circle(50%)"></div><div id=p style="line-height:20px">XX XX XX XX</div>)x",
  };
  for (const char * body : rows) {
    Flow f(body);
    const Broken whole = lay(f);
    ASSERT_EQ(whole.result, GLAY_OK) << whole.message;
    ASSERT_GT(whole.pieces.size(), 1u) << body;
    fail_each(body, all_of, all_of(f, whole));
  }
}

// The work, in allocations, of floats that each break, one after another; and in the lines of one paragraph.
TEST(FragmentFloats, WorkGrowsWithTheFloatsAndTheFragmentainers) {
  auto cost = [](const std::string & body) {
    Counter c;
    Flow f(body, "", "", &c.a);
    Rooms in;
    in.allocator = &c.a;
    in.wide = 90 * 64;
    const size_t from = c.count;
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << b.message;
    EXPECT_TRUE(b.refused.empty());
    return c.count - from;
  };
  const std::string one = "<div style=\"float:left;width:80px;height:70px\"></div>";
  const std::string text = "XX<b style=\"float:left;width:20px;height:30px\"></b><br>XX<br>XX<br>";
  auto blocks = [&](size_t n) { return cost(times(one, n)); };
  auto lines = [&](size_t n) { return cost("<div style=\"line-height:20px;orphans:1;widows:1\">" + times(text, n) + "</div>"); };
  // Floats that are left when their paragraph has ended.
  auto left = [&](size_t n) { return cost("<div>XX" + times("<b style=\"float:left;width:80px;height:70px\"></b>", n) + "</div>"); };
  EXPECT_LT(left(80), left(40) * 22 / 10) << left(20) << " " << left(40) << " " << left(80);
  EXPECT_LT(blocks(80), blocks(40) * 22 / 10) << blocks(20) << " " << blocks(40) << " " << blocks(80);
  EXPECT_LT(lines(80), lines(40) * 22 / 10) << lines(20) << " " << lines(40) << " " << lines(80);
}

}  // namespace


int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
