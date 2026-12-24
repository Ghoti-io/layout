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

// Positioned boxes whose containing block is in fragmentainers (CSS Fragmentation 3, 5.1; design.md section 16).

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
const Probe kPositioned[] = {
    {"top 0 in a box of three",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:0"></div><div class=m id=a style="height:60px;"></div><div class=m i)"
         R"(d=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:0+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 70",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:70px"></div><div class=m id=a style="height:60px;"></div><div class=)"
         R"(m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:70+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 45, whole, crosses",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:45px"></div><div class=m id=a style="height:60px;"></div><div class=)"
         R"(m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:45+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 45, blocks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:45px"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><d)"
         R"(iv class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=a style="h)"
         R"(eight:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div><)"
         R"(/div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:45+55 2:0+90 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 40, plain",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;height:120px;top:40px"></div><div class=m id=a style="height:60px;"></div><div class=m id=b )"
         R"(style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:40+60 2:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"bottom 0",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;bottom:0"></div><div class=m id=a style="height:60px;"></div><div class=)"
         R"(m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 3:40+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"bottom 0, breaks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;bottom:0"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><d)"
         R"(iv class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=a style="h)"
         R"(eight:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div><)"
         R"(/div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 2:40+60 3:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 0 bottom 0",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;height:20px;top:0;bottom:0;height:auto"></div><div class=m id=a style="height:60px;"></div><)"
         R"(div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:0+100 2:0+100 3:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"height 100%",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;height:20px;top:0;height:100%"></div><div class=m id=a style="height:60px;"></div><div class)"
         R"(=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:0+100 2:0+100 3:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 50%",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:50%"></div><div class=m id=a style="height:60px;"></div><div class=m)"
         R"( id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 2:30+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"static after a",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:60px;"></div><div class=m id=f style="position:absolute;width:30px;height:20px;"></div><div class=m id=b s)"
         R"(tyle="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | a 1:0+60 | f 1:60+20 | b 2:0+60 | c 3:0+60"},
    {"static after b",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=f style="position:absolute;width)"
         R"(:30px;height:20px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | a 1:0+60 | b 2:0+60 | f 2:60+20 | c 3:0+60"},
    {"static after a, breaks",
     R"(<div class=m id=z style="height:20px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:60px;"></div><div id=f style="position:absolute;width:30px;"><div class=m style="height:30px;"></div><div )"
         R"(class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=b style="heig)"
         R"(ht:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+20 | p 0:20+80 1:0+100 2:0+60 | a 0:20+60 | f 0:80+20 1:0+90 | b 1:0+60 | c 2:0+60"},
    {"static no room, whole",
     R"(<div class=m id=z style="height:30px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:60px;"></div><div class=m id=f style="position:absolute;width:30px;height:20px;"></div><div class=m id=b s)"
         R"(tyle="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+30 | p 0:30+70 1:0+100 2:0+60 | a 0:30+60 | f 0:90+20 | b 1:0+60 | c 2:0+60"},
    {"static no room for the first of blocks",
     R"(<div class=m id=z style="height:30px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:60px;"></div><div id=f style="position:absolute;width:30px;"><div class=m style="height:30px;"></div><div )"
         R"(class=m style="height:30px;"></div></div><div class=m id=b style="height:60px;"></div><div class=m id=c style=)"
         R"("height:60px;"></div></div>)",
     "z 0:0+30 | p 0:30+70 1:0+100 2:0+60 | a 0:30+60 | f 0:90+10 1:0+60 | b 1:0+60 | c 2:0+60"},
    {"taller than its container, past its end",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:0"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div )"
         R"(class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"><)"
         R"(/div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="heigh)"
         R"(t:30px;"></div></div><div class=m id=a style="height:30px;"></div></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 2:0+0 3:0+0 | f 0:50+50 1:0+100 2:0+100 3:0+30 | a 0:50+30"},
    {"past the end, then flow",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:0"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div )"
         R"(class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"><)"
         R"(/div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="heigh)"
         R"(t:30px;"></div></div><div class=m id=a style="height:30px;"></div></div><div class=m id=b style="height:60px;")"
         R"(></div><div class=m id=c style="height:60px;"></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 2:0+0 3:0+0 | f 0:50+50 1:0+100 2:0+100 3:0+30 | a 0:50+30 | b 1:0+60 | c 2:0+60"},
    {"top past the end",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:170px"></div><div class=m id=a style="height:30px;"></div></div><div)"
         R"( class=m id=b style="height:60px;"></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 2:0+0 | f 2:20+20 | a 0:50+30 | b 1:0+60"},
    {"negative top, second column",
     R"(<div class=m id=z style="height:50px;"></div><div class=m id=y style="height:60px;"></div><div id=p style="pos)"
         R"(ition:relative;"><div class=m id=f style="position:absolute;width:30px;height:20px;top:-30px"></div><div class)"
         R"(=m id=a style="height:30px;"></div></div>)",
     "z 0:0+50 | y 1:0+60 | p 1:60+30 | f 1:30+20 | a 1:60+30"},
    // By the text: `bottom: 0` is the end of the padding box, where Chromium has the end of the border in a box that broke.
    {"container has borders",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;border:10px solid;padding:5px )"
         R"(0"><div class=m id=f style="position:absolute;width:30px;height:20px;top:0"></div><div class=m id=g style="pos)"
         R"(ition:absolute;width:30px;height:20px;bottom:0"></div><div class=m id=a style="height:60px;"></div><div class=)"
         R"(m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+75 | f 1:10,10+20 | g 3:10,45+20 | a 1:10,15+60 | b 2:10,0+60 | c 3:10,0+60"},
    {"cloned container",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;border:10px solid;box-decorati)"
         R"(on-break:clone"><div class=m id=f style="position:absolute;width:30px;height:20px;top:0"></div><div class=m id)"
         R"(=g style="position:absolute;width:30px;height:20px;bottom:0"></div><div class=m id=h style="position:absolute;)"
         R"(width:30px;height:20px;top:60px"></div><div class=m id=a style="height:60px;"></div><div class=m id=b style="h)"
         R"(eight:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+80 | f 1:10,10+20 | g 3:10,50+20 | h 1:10,70+20 | a 1:10,10+60 | b 2:10,10+60 | c 3:10,10+60"},
    {"of a height, breaks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;height:180px"><div class=m id=)"
         R"(f style="position:absolute;width:30px;height:20px;bottom:0"></div><div class=m id=g style="position:absolute;w)"
         R"(idth:30px;height:20px;top:60%"></div></div>)",
     "z 0:0+50 | p 0:50+50 1:0+100 2:0+30 | f 2:10+20 | g 1:58+20"},
    {"auto margins",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:0;bottom:0;margin:auto"></div><div class=m id=a style="height:60px;")"
         R"(></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 2:20+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"align-self center static",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:0;bottom:0;align-self:center"></div><div class=m id=a style="height:)"
         R"(60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 2:20+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"in a float",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;float:left;width:60px"><div cl)"
         R"(ass=m id=f style="position:absolute;width:30px;height:20px;bottom:0"></div><div class=m id=g style="position:a)"
         R"(bsolute;width:30px;height:20px;top:60px"></div><div class=m id=a style="height:30px;"></div><div class=m id=b )"
         R"(style="height:30px;"></div><div class=m id=c style="height:30px;"></div></div><div class=m id=e style="height:)"
         R"(10px;"></div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | f 1:40+20 | g 1:10+20 | a 0:50+30 | b 1:0+30 | c 1:30+30 | e 0:50+10"},
    {"nested positioned",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;height:120px;top:20px"><div class=m id=g style="position:absolute;width:30px;height:20px;bot)"
         R"(tom:0"></div><div class=m id=h style="position:absolute;width:30px;height:20px;top:90px"></div></div><div clas)"
         R"(s=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="heig)"
         R"(ht:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:20+80 2:0+40 | g 2:20+20 | h 2:10+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"inline container",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative">a<br>)"
         R"(aa<br>aa<br>aa<br>aa<div class=m id=f style="position:absolute;width:30px;height:20px;top:0;left:0"></div><div)"
         R"( class=m id=g style="position:absolute;width:30px;height:20px;bottom:0;left:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+60 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 | f 0:20,40+20 | g 1:20,20+20"},
    {"abs with a border",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:0;border:solid;border-width:5px 0"><div class=m style="height:30px;"></div><div class=m )"
         R"(style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=a style="height:60px;)"
         R"("></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:0+100 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"break-before on abs",
     R"(<div class=m id=z style="height:20px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:20px;"></div><div class=m id=f style="position:absolute;width:30px;height:20px;break-before:column"></div>)"
         R"(<div class=m id=b style="height:20px;"></div></div>)",
     "z 0:0+20 | p 0:20+40 | a 0:20+20 | f 0:40+20 | b 0:40+20"},
    {"break forced in abs",
     R"(<div class=m id=z style="height:20px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:20px;"></div><div id=f style="position:absolute;top:0;width:30px"><div class=m id=g style="height:20px;"><)"
         R"(/div><div class=m id=h style="height:20px;break-before:column"></div></div><div class=m id=b style="height:20p)"
         R"(x;"></div></div>)",
     "z 0:0+20 | p 0:20+40 1:0+0 | a 0:20+20 | f 0:20+80 1:0+20 | g 0:20+20 | h 1:0+20 | b 0:40+20"},
    {"text breaks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;line-height:20px;orphans:1;widows:1;top:0">aa<br>aa<br>aa<br>aa<br>aa<br>aa</div><div class=m id=a styl)"
         R"(e="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></d)"
         R"(iv></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:0+100 2:0+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"text breaks, off the line grid",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;line-height:20px;orphans:1;widows:1;top:10px">aa<br>aa<br>aa<br>aa<br>aa<br>aa</div><div class=m id=a s)"
         R"(tyle="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;">)"
         R"(</div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:10+90 2:0+40 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"orphans in it",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;line-height:20px;orphans:1;widows:1;top:70px;orphans:2;widows:2">aa<br>aa<br>aa<br>aa</div><div class=m)"
         R"( id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:)"
         R"(60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:70+30 2:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"static in a line of the first",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>aa<br>aa<div class=m id=f style="position:absolute;width:30px;height:20px;"></div><br>aa<br>aa</)"
         R"(div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | f 1:20+20"},
    {"static in the last line here",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;"></div><br>aa<br>aa<br>aa</d)"
         R"(iv>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | f 0:90+20"},
    // By the text, as with no positioned box in it: four lines that keep two before a break and three after it are not divided.
    {"static in a line that is taken over",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;orphans:2;widows:3">aa<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;"></div><br)"
         R"(>aa<br>aa</div>)",
     "z 0:0+50 | p 1:0+80 | f 1:40+20"},
    {"inline-level static in text",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>a<span id=f style="position:absolute;width:30px;height:80px"></span><br>aa<br>aa<br>aa</div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | f 0:20,70+30 1:20,0+50"},
    {"static last in a broken block",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:60px;"></div><div class=m id=b style="height:20px;"></div><div class=m id=f style="position:absolute;width)"
         R"(:30px;height:20px;"></div></div>)",
     "z 0:0+50 | p 1:0+80 | a 1:0+60 | b 1:60+20 | f 1:80+20"},
    {"static between, next is pushed",
     R"(<div class=m id=z style="height:30px;"></div><div class=m id=y style="height:60px;"></div><div id=p style="pos)"
         R"(ition:relative;"><div class=m id=f style="position:absolute;width:30px;height:20px;"></div><div class=m id=a s)"
         R"(tyle="height:60px;"></div></div>)",
     "z 0:0+30 | y 0:30+60 | p 1:0+60 | f 1:0+20 | a 1:0+60"},
    {"margin-top static",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=a style="hei)"
         R"(ght:40px;"></div><div class=m id=f style="position:absolute;width:30px;height:20px;margin-top:20px"></div><div)"
         R"( class=m id=b style="height:60px;"></div></div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | a 0:50+40 | f 1:10+20 | b 1:0+60"},
    {"margin-top at top 40",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:40px;margin-top:20px"></div><div class=m id=a style="height:60px;"><)"
         R"(/div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:60+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"margin-top, blocks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:20px;margin-top:20px"><div class=m style="height:30px;"></div><div class=m style="height)"
         R"(:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class)"
         R"(=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="heigh)"
         R"(t:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:40+60 2:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"first child of it with a margin",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;top:40px;width:30px"><div class=m id=g style="height:20px;margin-top:20px"></div><div class=m id=h styl)"
         R"(e="height:50px;"></div><div class=m id=q style="height:50px;"></div></div><div class=m id=a style="height:60px)"
         R"(;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:40+60 2:0+100 | g 1:60+20 | h 2:0+50 | q 2:50+50 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"avoid in it, taller",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:60px;break-inside:avoid"><div class=m style="height:30px;"></div><div class=m style="hei)"
         R"(ght:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div cl)"
         R"(ass=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="he)"
         R"(ight:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:60+40 2:0+90 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"avoid in it, fits a column",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:60px;break-inside:avoid"><div class=m style="height:30px;"></div><div class=m style="hei)"
         R"(ght:30px;"></div></div><div class=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></d)"
         R"(iv><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:60+40 2:0+30 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"avoid between its children",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;top:20px;width:30px"><div class=m id=g style="height:30px;"></div><div class=m id=h style="height:30px;)"
         R"(break-after:avoid"></div><div class=m id=q style="height:30px;"></div><div class=m id=w style="height:30px;"><)"
         R"(/div></div><div class=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div clas)"
         R"(s=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:20+80 2:0+90 | g 1:20+30 | h 2:0+30 | q 2:30+30 | w 2:60+30 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 100: at the start of the second",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:100px"></div><div class=m id=a style="height:60px;"></div><div class)"
         R"(=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 2:0+20 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"top 100 with blocks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:100px"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><)"
         R"(div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m id=a style=")"
         R"(height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div>)"
         R"(</div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 2:0+100 3:0+30 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"max-height",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:70px;max-height:70px"><div class=m style="height:30px;"></div><div class=m style="height)"
         R"(:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class)"
         R"(=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="heigh)"
         R"(t:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:70+30 2:0+40 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"height with overflowing blocks",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:70px;height:20px"><div class=m style="height:30px;"></div><div class=m style="height:30p)"
         R"(x;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div class=m i)"
         R"(d=a style="height:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60)"
         R"(px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:70+20 2:0+0 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"box with an end border, crosses",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:40px;border-bottom:10px solid"><div class=m style="height:30px;"></div><div class=m styl)"
         R"(e="height:30px;"></div></div><div class=m id=a style="height:60px;"></div><div class=m id=b style="height:60px)"
         R"(;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:40+60 2:0+40 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"start border has no room",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:90px;border-top:20px solid"><div class=m style="height:30px;"></div><div class=m style=")"
         R"(height:30px;"></div></div><div class=m id=a style="height:60px;"></div><div class=m id=b style="height:60px;">)"
         R"(</div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:90+20 2:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"padding at both, height",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;height:100px;top:60px;padding:10px 0"></div><div class=m id=a style="height:60px;"></div><di)"
         R"(v class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:60+40 2:0+80 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"container ends in the middle of the second",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;top:70px"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><d)"
         R"(iv class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;)"
         R"("></div></div><div class=m id=a style="height:60px;"></div></div><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | p 1:0+60 2:0+0 3:0+0 | f 1:70+30 2:0+100 3:0+30 | a 1:0+60 | b 1:60+10"},
    {"two of them past the end",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:20px;top:120px"></div><div class=m id=g style="position:absolute;width:30px;h)"
         R"(eight:20px;top:20px"></div><div class=m id=h style="position:absolute;width:30px;height:20px;top:230px"></div>)"
         R"(<div class=m id=a style="height:30px;"></div></div><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 2:0+0 | f 1:70+20 | g 0:70+20 | h 2:80+20 | a 0:50+30 | b 0:80+10"},
    {"of a height, past its end",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;height:40px"><div id=f style=")"
         R"(position:absolute;width:30px;top:20px"><div class=m style="height:30px;"></div><div class=m style="height:30px)"
         R"(;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="h)"
         R"(eight:30px;"></div></div></div><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+40 1:0+0 2:0+0 | f 0:70+30 1:0+100 2:0+30 | b 0:90+10"},
    {"of a height, static past",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;height:30px"><div class=m id=a)"
         R"( style="height:40px;"></div><div class=m id=b style="height:40px;"></div><div class=m id=f style="position:abs)"
         R"(olute;width:30px;height:20px;"></div></div><div class=m id=c style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 | a 0:50+40 | b 1:0+40 | f 1:40+20 | c 0:80+10"},
    {"empty container",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class)"
         R"(=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div><div class=m id=b style="hei)"
         R"(ght:10px;"></div>)",
     "z 0:0+50 | p 0:50+0 1:0+0 | f 0:50+50 1:0+90 | b 0:50+10"},
    {"empty container, static at the end",
     R"(<div class=m id=z style="height:90px;"></div><div id=p style="position:relative;"><div class=m id=f style="pos)"
         R"(ition:absolute;width:30px;height:30px;"></div></div><div class=m id=b style="height:20px;"></div>)",
     "z 0:0+90 | p 0:90+0 | f 0:90+30 | b 1:0+20"},
    {"empty container between margins",
     R"(<div class=m id=z style="height:50px;"></div><div class=m id=y style="height:10px;margin-bottom:20px"></div><d)"
         R"(iv id=p style="position:relative;"><div id=f style="position:absolute;width:30px;"><div class=m style="height:)"
         R"(30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div><div )"
         R"(class=m id=b style="height:10px;margin-top:10px"></div>)",
     "z 0:0+50 | y 0:50+10 | p 0:80+0 1:0+0 | f 0:80+20 1:0+90 | b 0:80+10"},
    {"fixed in a transformed one",
     R"x(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;transform:translate(0)"><div i)x"
         R"(d=f style="position:absolute;width:30px;height:120px;position:fixed;top:40px"></div><div class=m id=a style="h)"
         R"(eight:60px;"></div><div class=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div><)"
         R"(/div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:40+60 2:0+60 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"in a flex container",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;display:flex;flex-wrap:wrap;wi)"
         R"(dth:50px"><div id=f style="position:absolute;width:30px;top:20px"><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;">)"
         R"(</div></div><div class=m id=a style="height:60px;width:30px"></div><div class=m id=b style="height:60px;width:)"
         R"(30px"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+60 | f 1:20+80 2:0+60 | a 1:0+60 | b 2:0+60"},
    {"in a flex container, static",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;display:flex;flex-wrap:wrap;wi)"
         R"(dth:50px"><div id=f style="position:absolute;width:30px;"><div class=m style="height:30px;"></div><div class=m)"
         R"( style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></)"
         R"(div><div class=m id=a style="height:60px;width:30px"></div><div class=m id=b style="height:60px;width:30px"></)"
         R"(div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+60 | f 1:0+100 2:0+30 | a 1:0+60 | b 2:0+60"},
    {"in a float that ends, past it",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;float:left;width:60px"><div id)"
         R"(=f style="position:absolute;width:30px;top:20px"><div class=m style="height:30px;"></div><div class=m style="h)"
         R"(eight:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div><div )"
         R"(class=m id=a style="height:30px;"></div></div><div class=m id=b style="height:10px;"></div><div class=m id=c s)"
         R"(tyle="height:10px;clear:left"></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 | f 0:70+30 1:0+90 | a 0:50+30 | b 0:50+10 | c 0:80+10"},
    // The first child goes on, as Chromium has it wherever one positioned box is not in another that ends here.
    {"nested, the inner past its container",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=g style="position:ab)"
         R"(solute;width:30px;height:30px;top:20px"><div id=f style="position:absolute;width:30px;top:10px"><div class=m s)"
         R"(tyle="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div)"
         R"( class=m style="height:30px;"></div></div></div><div class=m id=a style="height:30px;"></div></div><div class=)"
         R"(m id=b style="height:10px;"></div>)",
     "z 0:0+50 | p 0:50+30 1:0+0 | g 0:70+30 1:0+0 | f 0:80+30 1:0+90 | a 0:50+30 | b 0:80+10"},
    {"nested, escapes to the outer",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=g><div id=f style="p)"
         R"(osition:absolute;width:30px;height:120px;top:20px"></div><div class=m id=a style="height:30px;"></div></div><d)"
         R"(iv class=m id=b style="height:60px;"></div></div>)",
     "z 0:0+50 | p 0:50+50 1:0+60 | g 0:50+30 | f 0:70+30 1:0+90 | a 0:50+30 | b 1:0+60"},
    {"rtl right 0",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><div id=f style="position:ab)"
         R"(solute;width:30px;height:120px;top:20px;right:0"></div><div class=m id=a style="height:60px;"></div><div class)"
         R"(=m id=b style="height:60px;"></div><div class=m id=c style="height:60px;"></div></div>)",
     "z 0:0+50 | p 1:0+100 2:0+100 3:0+60 | f 1:70,20+80 2:70,0+40 | a 1:0+60 | b 2:0+60 | c 3:0+60"},
    {"clip on the container, past its end",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;overflow:clip"><div id=f style)"
         R"(="position:absolute;width:30px;top:20px"><div class=m style="height:30px;"></div><div class=m style="height:30)"
         R"(px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style=)"
         R"("height:30px;"></div></div><div class=m id=a style="height:30px;"></div></div><div class=m id=b style="height:)"
         R"(10px;"></div>)",
     "z 0:0+50 | p 0:50+30 | f 0:70+150 | a 0:50+30 | b 0:80+10"},
    {"corners of one box",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;">a<br)"
         R"(>aa<br>aa<br>aa<br>aa<br>aa<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;left:0;top:0)"
         R"("></div><div class=m id=g style="position:absolute;width:30px;height:20px;right:0;bottom:0"></div><div class=m)"
         R"( id=h style="position:absolute;width:30px;height:20px;left:0;bottom:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+100 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 | f 0:20,40+20 | g 1:-10,60+20 | h 1:20,60+20"},
    {"found before the break",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;"><div)"
         R"( class=m id=f style="position:absolute;width:30px;height:20px;left:0;top:0"></div><div class=m id=g style="pos)"
         R"(ition:absolute;width:30px;height:20px;right:0;bottom:0"></div>a<br>aa<br>aa<br>aa<br>aa<br>aa<br>a</span>a<br>)"
         R"(aa</div>)",
     "p 0:0+100 1:0+100 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 | f 0:20,40+20 | g 1:-10,60+20"},
    {"percentages",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;"><div)"
         R"( class=m id=f style="position:absolute;width:30px;height:20px;left:0;top:50%"></div><div id=g class=m style="p)"
         R"(osition:absolute;top:0;width:10px;height:50%"></div>a<br>aa<br>aa<br>aa<br>aa<br>aa<br>a</span>a<br>aa</div>)",
     "p 0:0+100 1:0+100 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 | f 1:20,10+20 | g 0:40+70"},
    {"three columns",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;">a<br)"
         R"(>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<div class=m id=f style="position:absolute;width:30px;height)"
         R"(:20px;left:0;top:0"></div><div class=m id=g style="position:absolute;width:30px;height:20px;right:0;bottom:0">)"
         R"(</div><div class=m id=h style="position:absolute;width:30px;height:20px;left:0;top:100px"></div></span>a<br>aa)"
         R"(</div>)",
     "p 0:0+100 1:0+100 2:0+60 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 1:80+20 2:0+20 2:20+20 | f 0:20,40+20 | g 2:-10,20+20 | h 1:20,40+20"},
    {"edges of it",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;border)"
         R"(:5px solid;padding:2px">a<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<div class=m id=f style="position:absolute;width:3)"
         R"(0px;height:20px;left:0;top:0"></div><div class=m id=g style="position:absolute;width:30px;height:20px;right:0;)"
         R"(bottom:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+100 | s 0:20,33+34 0:53+34 0:73+34 1:-7+34 1:13+34 1:33+34 1:53+34 | f 0:25,38+20 | g 1:-5,62+20"},
    {"edges, clone",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;border)"
         R"(:5px solid;box-decoration-break:clone;-webkit-box-decoration-break:clone">a<br>aa<br>aa<br>aa<br>aa<br>aa<br>a)"
         R"(<div class=m id=f style="position:absolute;width:30px;height:20px;left:0;top:0"></div><div class=m id=g style=)"
         R"("position:absolute;width:30px;height:20px;right:0;bottom:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+100 | s 0:20,35+30 0:55+30 0:75+30 1:-5+30 1:15+30 1:35+30 1:55+30 | f 0:25,40+20 | g 1:-5,60+20"},
    {"an inline box that contains a box and the fixed one in it",
     R"x(<div id=p style="line-height:20px;"><div class=m style="height:40px"></div>a<span style="filter:blur(0)">a<div )x"
         R"x(style="position:absolute;top:10px;width:9px;height:10px"><div class=m id=f style="position:fixed;top:0;left:0;)x"
         R"x(width:9px;height:30px"></div></div></span></div>)x",
     "f 0:20,40+30"},
    {"in a box that goes on past the end of what the inline box is in",
     R"x(<div id=p style="line-height:20px;"><div class=m style="height:40px"></div>a<span style="filter:blur(0)">a<div )x"
         R"x(style="position:relative"><div class=m style="height:20px"></div><div style="position:absolute;width:9px"><div )x"
         R"x(class=m style="height:90px"></div><div class=m style="height:90px"></div><div class=m id=f style="position:fix)x"
         R"x(ed;top:0;left:0;width:9px;height:30px"></div></div></div></span></div>)x",
     "f 0:20,40+30"},
    {"an inline box that is moved: the breaks are where they are without that",
     R"(<div id=p style="line-height:20px;"><span id=s style="position:relative;top:50px;left:10px">a<div class=m style)"
         R"(="height:200px"></div><div id=f style="position:absolute;left:0;width:20px;height:120px;top:100px"></div></span></div>)",
     "f 1:10,50+100 2:10,50+20"},
    {"ends before the break",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>a<span id=s style="position:relative;">a<br>a<div)"
         R"( class=m id=f style="position:absolute;width:30px;height:20px;left:0;top:50px"></div><div class=m id=g style=")"
         R"(position:absolute;width:30px;height:20px;left:0;top:100px"></div></span>a<br>aa<br>aa<br>aa<br>aa</div>)",
     "p 0:0+100 1:0+40 | s 0:20,20+20 0:40+20 | f 0:20,70+20 | g 1:20,20+20"},
    {"begins after the break",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<span id=s style=")"
         R"(position:relative;">a<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;left:0;top:0"></di)"
         R"(v><div class=m id=g style="position:absolute;width:30px;height:20px;left:0;top:-60px"></div><div class=m id=h )"
         R"(style="position:absolute;width:30px;height:20px;bottom:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+80 | s 1:20,20+20 1:40+20 | f 1:20,20+20 | g 0:20,60+20 | h 1:40+20"},
    {"f divided",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;">a<br)"
         R"(>aa<br>aa<br>aa<br>aa<br>aa<br>a<div id=f style="position:absolute;width:30px;left:0;top:0"><div class=m style)"
         R"(="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div cla)"
         R"(ss=m style="height:30px;"></div></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+100 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 | f 0:20,40+60 1:20,0+60"},
    {"static in it",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;">a<br)"
         R"(>aa<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;"></div>a<br>aa<br>aa</span>a<br>aa<)"
         R"(/div>)",
     "p 0:0+100 1:0+60 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 | f 1:0+20"},
    {"nested boxes",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;">a<br)"
         R"(>aa<br><span id=q style="position:relative">aa<br>aa<br>aa<div class=m id=f style="position:absolute;width:30p)"
         R"(x;height:20px;left:0;top:0"></div></span><br>a<div class=m id=g style="position:absolute;width:30px;height:20p)"
         R"(x;left:0;top:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+80 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 | q 0:80+20 1:0+20 1:20+20 | f 0:80+20 | g 0:20,40+20"},
    {"a block in it",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;">aa<br>aa<br>a<span id=s style="position:relative;">a<br)"
         R"(>aa<div id=b class=m style="height:30px"></div>aa<br>aa<br>a<div class=m id=f style="position:absolute;width:3)"
         R"(0px;height:20px;left:0;top:0"></div><div class=m id=g style="position:absolute;width:30px;height:20px;left:0;b)"
         R"(ottom:0"></div></span>a<br>aa</div>)",
     "p 0:0+100 1:0+100 2:0+20 | s 0:20,40+20 0:60+20 1:30+20 1:50+20 1:70+20 | b 1:0+30 | f 0:20,40+20 | g 1:20,70+20"},
    {"p of a height, flow past it",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;height:70px">aa<br>aa<br>a<span id=s style="position:rela)"
         R"(tive;">a<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;l)"
         R"(eft:0;top:0"></div><div class=m id=g style="position:absolute;width:30px;height:20px;left:0;bottom:0"></div></)"
         R"(span>a<br>aa</div>)",
     "p 0:0+70 1:0+0 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 | f 0:20,40+20 | g 1:20,60+20"},
    {"p relative too",
     R"(<div id=p style="line-height:20px;orphans:1;widows:1;position:relative;">aa<br>aa<br>a<span id=s style="positi)"
         R"(on:relative;">a<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<div class=m id=f style="position:absolute;width:30px;height)"
         R"(:20px;left:0;top:0"></div><div class=m id=g style="position:absolute;width:30px;height:20px;left:0;bottom:0"><)"
         R"(/div></span>a<br>aa<div class=m id=h style="position:absolute;width:30px;height:20px;right:0;bottom:0"></div><)"
         R"(/div>)",
     "p 0:0+100 1:0+100 | s 0:20,40+20 0:60+20 0:80+20 1:0+20 1:20+20 1:40+20 1:60+20 | f 0:20,40+20 | g 1:20,60+20 | h 1:70,80+20"},
    // Of what a table has in it, what contains the box goes on with no height beside it (neither browser says so of a table).
    {"in a cell, one row, reaches past",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;height:20px;width:40px;"><div id=f style="posi)"
         R"(tion:absolute;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><di)"
         R"(v class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div></td></tr></table><di)"
         R"(v class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+20 1:0+0 | a 0:50+20 1:0+0 | p 0:50+20 1:0+0 | f 0:50+50 1:0+90 | b 0:70+10"},
    {"in a cell, a row after it",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;height:20px;width:40px;"><div id=f style="posi)"
         R"(tion:absolute;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><di)"
         R"(v class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div></td></tr><tr id=s><t)"
         R"(d id=c style="padding:0;vertical-align:top;"><div class=m id=d style="height:20px;"></div></td></tr></table><d)"
         R"(iv class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+20 1:0+0 | a 0:50+20 1:0+0 | p 0:50+20 1:0+0 | f 0:50+50 1:0+90 | s 0:70+20 | c 0:70+20 | d 0:70+20 | b 0:90+10"},
    {"in a cell, whole",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;height:20px;width:40px;"><div class=m id=f sty)"
         R"(le="position:absolute;width:30px;height:120px;"></div></div></td></tr><tr id=s><td id=c style="padding:0;verti)"
         R"(cal-align:top;"><div class=m id=d style="height:20px;"></div></td></tr></table><div class=m id=b style="height)"
         R"(:10px;"></div>)",
     "z 0:0+50 | r 0:50+20 | a 0:50+20 | p 0:50+20 | f 0:50+120 | s 0:70+20 | c 0:70+20 | d 0:70+20 | b 0:90+10"},
    {"row breaks too",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;height:20px;width:40px;"><div id=f style="posi)"
         R"(tion:absolute;width:30px;"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><di)"
         R"(v class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div></td><td id=c style=")"
         R"(padding:0;vertical-align:top;"><div class=m id=d style="height:40px;"></div><div class=m id=e style="height:40)"
         R"(px;"></div></td></tr></table><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+50 1:0+40 | a 0:50+50 1:0+40 | p 0:50+20 1:0+0 | f 0:50+50 1:0+90 | c 0:40,50+50 1:40,0+40 | d 0:40,50+40 | e 1:40,0+40 | b 1:40+10"},
    {"container breaks in the cell",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;height:120px;width:40px;"><div id=f style="pos)"
         R"(ition:absolute;width:30px;top:60px"><div class=m style="height:30px;"></div><div class=m style="height:30px;">)"
         R"(</div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div></div></div></td></tr></)"
         R"(table><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+50 1:0+70 2:0+0 | a 0:50+50 1:0+70 2:0+0 | p 0:50+50 1:0+70 2:0+0 | f 1:10+90 2:0+30 | b 1:70+10"},
    {"bottom 0 in one that breaks",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;width:40px"><div class=m id=f style="position:)"
         R"(absolute;width:30px;height:20px;bottom:0"></div><div class=m id=c style="height:40px;"></div><div class=m id=d)"
         R"( style="height:40px;"></div></div></td></tr></table><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+50 1:0+40 | a 0:50+50 1:0+40 | p 0:50+50 1:0+40 | f 1:20+20 | c 0:50+40 | d 1:0+40 | b 1:40+10"},
    {"top 0, late",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div id=p style="position:relative;width:40px"><div class=m id=c style="height:40)"
         R"(px;"></div><div class=m id=d style="height:40px;"></div><div class=m id=f style="position:absolute;width:30px;)"
         R"(height:20px;top:0"></div></div></td></tr></table><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+50 1:0+40 | a 0:50+50 1:0+40 | p 0:50+50 1:0+40 | c 0:50+40 | d 1:0+40 | f 0:50+20 | b 1:40+10"},
    {"cell contains it",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;position:relative"><div id=f style="position:absolute;width:30px;"><div class=m sty)"
         R"(le="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div c)"
         R"(lass=m style="height:30px;"></div></div><div class=m id=c style="height:20px;"></div></td></tr></table><div cl)"
         R"(ass=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+20 1:0+0 | a 0:50+20 1:0+0 | f 0:50+50 1:0+90 | c 0:50+20 | b 0:70+10"},
    {"cell contains it, bottom",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;position:relative"><div class=m id=f style="position:absolute;width:30px;height:20p)"
         R"(x;bottom:0"></div><div class=m id=c style="height:40px;"></div><div class=m id=d style="height:40px;"></div></)"
         R"(td></tr></table><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+50 1:0+40 | a 0:50+50 1:0+40 | f 1:20+20 | c 0:50+40 | d 1:0+40 | b 1:40+10"},
    {"table contains it, bottom",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;position:relative"><tr id=r><)"
         R"(td id=a style="padding:0;vertical-align:top;"><div class=m id=f style="position:absolute;width:30px;height:20p)"
         R"(x;bottom:0"></div><div class=m id=c style="height:40px;"></div></td></tr><tr id=s><td id=d style="padding:0;ve)"
         R"(rtical-align:top;"><div class=m id=e style="height:40px;"></div></td></tr></table><div class=m id=b style="hei)"
         R"(ght:10px;"></div>)",
     "z 0:0+50 | r 0:50+40 | a 0:50+40 | f 1:20+20 | c 0:50+40 | s 1:0+40 | d 1:0+40 | e 1:0+40 | b 1:40+10"},
    {"table contains it, top 0 blocks",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;position:relative"><tr id=r><)"
         R"(td id=a style="padding:0;vertical-align:top;"><div id=f style="position:absolute;width:30px;top:0"><div class=)"
         R"(m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><)"
         R"(div class=m style="height:30px;"></div></div><div class=m id=c style="height:40px;"></div></td></tr><tr id=s><)"
         R"(td id=d style="padding:0;vertical-align:top;"><div class=m id=e style="height:40px;"></div></td></tr></table><)"
         R"(div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+40 | a 0:50+40 | f 0:50+50 1:0+90 | c 0:50+40 | s 1:0+40 | d 1:0+40 | e 1:0+40 | b 1:40+10"},
    {"table contains it, top 60",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;position:relative"><tr id=r><)"
         R"(td id=a style="padding:0;vertical-align:top;"><div class=m id=f style="position:absolute;width:30px;height:20p)"
         R"(x;top:60px"></div><div class=m id=c style="height:40px;"></div></td></tr><tr id=s><td id=d style="padding:0;ve)"
         R"(rtical-align:top;"><div class=m id=e style="height:40px;"></div></td></tr></table><div class=m id=b style="hei)"
         R"(ght:10px;"></div>)",
     "z 0:0+50 | r 0:50+40 | a 0:50+40 | f 1:10+20 | c 0:50+40 | s 1:0+40 | d 1:0+40 | e 1:0+40 | b 1:40+10"},
    {"outside contains it, static in a cell",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><table id=t style="border-sp)"
         R"(acing:0;"><tr id=r><td id=a style="padding:0;vertical-align:top;"><div class=m id=c style="height:40px;"></div)"
         R"(></td></tr><tr id=s><td id=d style="padding:0;vertical-align:top;"><div class=m id=e style="height:20px;"></di)"
         R"(v><div class=m id=f style="position:absolute;width:30px;height:20px;"></div><div class=m id=g style="height:20)"
         R"(px;"></div></td></tr></table><div class=m id=b style="height:10px;"></div></div>)",
     "z 0:0+50 | p 0:50+50 1:0+50 | r 0:50+40 | a 0:50+40 | c 0:50+40 | s 1:0+40 | d 1:0+40 | e 1:0+20 | f 1:20+20 | g 1:20+20 | b 1:40+10"},
    {"outside contains it, bottom",
     R"(<div class=m id=z style="height:50px;"></div><div id=p style="position:relative;"><table id=t style="border-sp)"
         R"(acing:0;"><tr id=r><td id=a style="padding:0;vertical-align:top;"><div class=m id=c style="height:40px;"></div)"
         R"(></td></tr><tr id=s><td id=d style="padding:0;vertical-align:top;"><div class=m id=f style="position:absolute;)"
         R"(width:30px;height:20px;bottom:0"></div><div class=m id=e style="height:40px;"></div></td></tr></table><div cla)"
         R"(ss=m id=b style="height:10px;"></div></div>)",
     "z 0:0+50 | p 0:50+50 1:0+50 | r 0:50+40 | a 0:50+40 | c 0:50+40 | s 1:0+40 | d 1:0+40 | f 1:30+20 | e 1:0+40 | b 1:40+10"},
    {"a relative box in a cell",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;"><div class=m id=f style="position:relative;top:60px;height:20px"></div></td></tr>)"
         R"(<tr id=s><td id=c style="padding:0;vertical-align:top;"><div class=m id=d style="height:20px;"></div></td></tr)"
         R"(></table><div class=m id=b style="height:10px;"></div>)",
     "z 0:0+50 | r 0:50+20 | a 0:50+20 | f 0:110+20 | s 0:70+20 | c 0:70+20 | d 0:70+20 | b 0:90+10"},
    {"an inline-block in a cell that is overflowed",
     R"(<div class=m id=z style="height:50px;"></div><table id=t style="border-spacing:0;"><tr id=r><td id=a style="pa)"
         R"(dding:0;vertical-align:top;line-height:20px"><b id=f style="display:inline-block;vertical-align:top;width:20px)"
         R"(;height:20px"><div class=m id=g style="height:90px;"></div></b></td></tr><tr id=s><td id=c style="padding:0;ve)"
         R"(rtical-align:top;"><div class=m id=d style="height:20px;"></div></td></tr></table><div class=m id=b style="hei)"
         R"(ght:10px;"></div>)",
     "z 0:0+50 | r 0:50+20 | a 0:50+20 | f 0:50+20 | g 0:50+90 | s 0:70+20 | c 0:70+20 | d 0:70+20 | b 0:90+10"},
    {"from an overflow hidden",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;"><div id=s style="overflow:hidden"><div id=f style="position:absolute;width:30px;height:20px;height:70%)"
         R"("></div>aa</div>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 2:0+20 | s 0:60+20 | f 0:60+40 1:0+72"},
    {"from an overflow hidden that is late",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa<div id=s style="overflow:hidden"><div id=f style="position:abso)"
         R"(lute;width:30px;height:20px;height:70%;top:0"></div>aa</div></div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 2:0+20 | s 2:0+20 | f 0:60+40 1:0+72"},
    {"from an inline block",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;"><b id=q style="display:inline-block;vertical-align:top;"><div id=f style="position:absolute;width:30px)"
         R"(;height:20px;height:70%"></div>a</b><br>aa<br>aa<br>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 | q 0:60+20 | f 0:60+40 1:0+58"},
    {"from an inline block, top 0",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<b id=q style="display:inline-block;vertical-align:top;">a<)"
         R"(div id=f style="position:absolute;width:30px;height:150px;top:0"></div></b></div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 2:0+20 | q 2:20,0+20 | f 0:20,60+40 1:20,0+100 2:20,0+10"},
    {"from an inline block, static, tall",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>aa<br>a<b id=q style="display:inline-block;vertical-align:top;">a<)"
         R"(div id=f style="position:absolute;width:30px;height:150px;"></div></b></div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 2:0+20 3:0+0 | q 2:20,0+20 | f 2:20,20+80 3:20,0+70"},
    {"from an inline block, blocks",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<b id=q style="display:inline-block;vertical-align:top;">a<div id=f style="position:absolute;width:3)"
         R"(0px;top:0"><div class=m style="height:30px;"></div><div class=m style="height:30px;"></div><div class=m style=)"
         R"("height:30px;"></div><div class=m style="height:30px;"></div></div></b><br>aa<br>aa<br>aa<br>aa<br>aa<br>aa</d)"
         R"(iv>)",
     "z 0:0+60 | p 0:60+40 1:0+100 | q 0:40,60+20 | f 0:40,60+40 1:40,0+90"},
    {"from an inline block, forced break in it",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<b id=q style="display:inline-block;vertical-align:top;">a<div id=f style="position:absolute;top:0;w)"
         R"(idth:30px"><div class=m id=g style="height:20px;"></div><div class=m id=h style="height:20px;break-before:colu)"
         R"(mn"></div></div></b><br>aa<br>aa<br>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 | q 0:40,60+20 | f 0:40,60+40 1:40,0+20 | g 0:40,60+20 | h 1:40,0+20"},
    // What a legend adds to its fieldset is no part of the containing block, as where nothing is broken (and in Firefox).
    {"from a legend",
     R"(<div class=m id=z style="height:60px;"></div><fieldset id=p style="position:relative;margin:0;border:0;padding)"
         R"(:0;line-height:20px;orphans:1;widows:1"><legend id=e style="padding:0"><div id=f style="position:absolute;widt)"
         R"(h:30px;height:20px;height:70%"></div>aa</legend><div class=m id=a style="height:60px;"></div><div class=m id=b)"
         R"( style="height:60px;"></div></fieldset>)",
     "z 0:0+60 | p 1:0+100 2:0+60 | e 1:0+20 | f 1:0+98 | a 1:20+60 | b 2:0+60"},
    {"static, on the third line",
     R"(<div class=m id=z style="height:60px;"></div><div id=p style="line-height:20px;orphans:1;widows:1;position:rel)"
         R"(ative;">aa<br>aa<br>a<div class=m id=f style="position:absolute;width:30px;height:20px;"></div>a<br>aa<br>aa<b)"
         R"(r>aa<br>aa<br>aa<br>aa</div>)",
     "z 0:0+60 | p 0:60+40 1:0+100 2:0+40 | f 1:20+20"},
    {"min-height over height, bottom 0",
     R"(<div id=p style="position:relative;height:50px;min-height:250px"><div class=m id=f style="height:20px;position)"
         R"(:absolute;width:20px;bottom:0"></div></div>)",
     "p 0:0+100 1:0+100 2:0+50 | f 2:30+20"},
    {"min-height over height, bottom 0, blocks in it",
     R"(<div id=p style="position:relative;height:50px;min-height:250px"><div class=m id=f style="height:20px;position)"
         R"(:absolute;width:20px;bottom:0"></div><div class=m id=a style="height:90px;"></div><div class=m id=c style="hei)"
         R"(ght:30px;"></div></div>)",
     "p 0:0+100 1:0+100 2:0+50 | f 2:30+20 | a 0:0+90 | c 1:0+30"},
    {"min-height under height, bottom 0",
     R"(<div id=p style="position:relative;height:250px;min-height:50px"><div class=m id=f style="height:20px;position)"
         R"(:absolute;width:20px;bottom:0"></div></div>)",
     "p 0:0+100 1:0+100 2:0+50 | f 2:30+20"},
    {"max-height, bottom 0",
     R"(<div id=p style="position:relative;height:290px;max-height:250px"><div class=m id=f style="height:20px;positio)"
         R"(n:absolute;width:20px;bottom:0"></div></div>)",
     "p 0:0+100 1:0+100 2:0+50 | f 2:30+20"},
    {"top 0 of a box in a positioned box, met late",
     R"(<div id=p style="position:relative;height:30px"><div id=s style="position:absolute;top:10px;width:60px"><div i)"
         R"(d=q style="position:relative;"><div id=a style="height:130px"></div><div class=m id=f style="height:20px;posit)"
         R"(ion:absolute;width:20px;top:0"></div></div></div></div>)",
     "p 0:0+30 1:0+0 | s 0:10+90 1:0+40 | q 0:10+90 1:0+40 | a 0:10+90 1:0+40 | f 0:10+20"},
    {"the same, right 0",
     R"(<div id=p style="position:relative;height:30px"><div id=s style="position:absolute;top:10px;width:60px"><div i)"
         R"(d=q style="position:relative;width:50px"><div id=a style="height:130px"></div><div class=m id=f style="height:)"
         R"(20px;position:absolute;width:20px;top:0;right:0"></div></div></div></div>)",
     "p 0:0+30 1:0+0 | s 0:10+90 1:0+40 | q 0:10+90 1:0+40 | a 0:10+90 1:0+40 | f 0:30,10+20"},
    {"top 0 of a box in a flex item, met late",
     R"(<div id=p style="display:flex"><div id=s><div id=q style="position:relative;"><div id=a style="height:130px"><)"
         R"(/div><div class=m id=f style="height:20px;position:absolute;width:20px;top:0"></div></div></div></div>)",
     "p 0:0+100 1:0+30 | s 0:0+100 1:0+30 | q 0:0+100 1:0+30 | a 0:0+100 1:0+30 | f 0:0+20"},
    {"top 0 of a box in a column flex item, met late",
     R"(<div id=p style="display:flex;flex-direction:column"><div class=m id=b style="height:20px;"></div><div id=s><d)"
         R"(iv id=q style="position:relative;"><div id=a style="height:130px"></div><div class=m id=f style="height:20px;p)"
         R"(osition:absolute;width:20px;top:0"></div></div></div></div>)",
     "p 0:0+100 1:0+50 | b 0:0+20 | s 0:20+80 1:0+50 | q 0:20+80 1:0+50 | a 0:20+80 1:0+50 | f 0:20+20"},
    {"top 0 of a box in a float, met late",
     R"(<div id=p style="display:flow-root"><div id=s style="float:left;width:60px"><div id=q style="position:relative)"
         R"(;"><div id=a style="height:130px"></div><div class=m id=f style="height:20px;position:absolute;width:20px;top:)"
         R"(0"></div></div></div></div>)",
     "p 0:0+100 1:0+30 | s 0:0+100 1:0+30 | q 0:0+100 1:0+30 | a 0:0+100 1:0+30 | f 0:0+20"},
    {"top 0 of a flex item, met late",
     R"(<div id=p style="display:flex"><div id=s style="position:relative;"><div id=a style="height:130px"></div><div )"
         R"(class=m id=f style="height:20px;position:absolute;width:20px;top:0"></div></div></div>)",
     "p 0:0+100 1:0+30 | s 0:0+100 1:0+30 | a 0:0+100 1:0+30 | f 0:0+20"},
    {"at the end of a column of flex items of a given height",
     R"x(<div id=p style="position:relative;display:flex;flex-direction:column;justify-content:flex-end;height:200px"><div id=f style="posi)x"
         R"x(tion:absolute;width:20px;height:80px"></div></div>)x",
     "p 0:0+100 1:0+100 | f 1:20+80"},
    {"in the middle of one, of which the last part is found",
     R"x(<div id=p style="position:relative;display:flex;flex-direction:column;justify-content:center;height:300px"><div id=f style="posi)x"
         R"x(tion:absolute;width:20px;height:80px"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+100 | f 1:10+80"},
    {"in a grid that breaks, in no row of it",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:80px 80px"><div id=f style="position:absolute;inset:0;grid-col)x"
         R"x(umn:1/2"></div></div>)x",
     "p 0:0+100 1:0+60 | f 0:0+100 1:0+60"},
    {"what begins it stays, in a container of a given height that ends",
     R"x(<div class=m style="height:60px"></div><div id=p style="position:relative;height:20px"><div id=f style="position:absolute;width:)x"
         R"x(9px"><div class=m id=a style="height:60px"></div><div class=m id=b style="height:60px"></div></div></div>)x",
     "p 0:60+20 1:0+0 | f 0:60+60 1:0+60 | a 0:60+60 | b 1:0+60"},
    {"in one that ends, as high as what is in it, it goes on (Chromium)",
     R"x(<div class=m style="height:70px"></div><div id=p style="position:relative"><div id=f style="position:absolute;top:0;width:9px"><)x"
         R"x(div class=m id=a style="height:60px"></div></div><div class=m style="height:30px"></div></div>)x",
     "p 0:70+30 1:0+0 | f 0:70+30 1:0+60 | a 1:0+60"},
    {"in one of a given height that goes on, it goes on (Chromium)",
     R"x(<div class=m style="height:60px"></div><div id=p style="position:relative;height:200px"><div id=f style="position:absolute;top:0)x"
         R"x(;width:9px"><div class=m id=a style="height:60px"></div></div></div>)x",
     "p 0:60+40 1:0+100 2:0+60 | f 0:60+40 1:0+60 | a 1:0+60"},
    {"at the end of a grid that holds what makes it high",
     R"x(<div id=p style="position:relative;display:grid"><div class=m id=a style="height:60px"></div><div class=m id=b style="height:60p)x"
         R"x(x"></div><div id=f style="position:absolute;align-self:end;width:9px;height:20px"></div></div>)x",
     "a 0:0+60 | b 1:0+60 | f 1:40+20"},
    {"in a row that a break divides",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:80px 80px"><div id=f style="position:absolute;inset:0;grid-ro)x"
         R"x(w:2/3"></div></div>)x",
     "p 0:0+100 1:0+60 | f 0:80+20 1:0+60"},
    {"in a row that a forced break moves",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:50px 90px"><div id=f style="position:absolute;height:20px;wid)x"
         R"x(th:9px;top:0;grid-row:2/3"></div><div class=m id=a style="grid-row:2;height:90px;break-before:column"></div></div>)x",
     "a 1:0+90 | f 1:0+20"},
    {"after a row that a break makes longer",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:auto 30px"><div><div class=m id=a style="height:70px"></div><)x"
         R"x(div class=m id=b style="height:70px"></div></div><div id=f style="position:absolute;inset:0;width:9px;grid-row:2/3"></div></div>)x",
     "a 0:0+70 | b 1:0+70 | f 1:70+30"},
    {"after a gap that a break takes away",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:90px 60px;row-gap:20px"><div class=m id=a></div><div class=m )x"
         R"x(id=b></div><div id=f style="position:absolute;inset:0;width:9px;grid-row:2/3"></div></div>)x",
     "a 0:0+90 | b 1:0+60 | f 1:0+60"},
    {"in rows that are over before the grid is",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:50px 60px;height:250px"><div class=m id=a></div><div class=m )x"
         R"x(id=b></div><div id=f style="position:absolute;bottom:0;height:20px;width:9px;grid-row:2/3"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+50 | b 1:0+60 | f 1:40+20"},
    {"in a row that is still to come where another box is sent back",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:80px 80px 80px;height:300px"><div id=f style="position:absol)x"
         R"x(ute;top:0;width:9px;height:20px;grid-row:3/4"></div><div class=m id=a></div><div><div class=m id=b style="height:80px"></div><d)x"
         R"x(iv id=c style="position:absolute;top:0;width:9px;height:10px"></div></div><div class=m id=d></div></div>)x",
     "a 0:0+80 | b 1:0+80 | c 0:0+10 | d 2:0+80 | f 2:0+20"},
    {"from the end of the first row to the end of the grid",
     R"x(<div id=p style="position:relative;display:grid;grid-template-rows:50px 60px;padding-bottom:10px"><div class=m id=a></div><div c)x"
         R"x(lass=m id=b></div><div id=f style="position:absolute;inset:0;width:9px;grid-row:2/auto"></div></div>)x",
     "b 1:0+60 | f 1:0+70"},
    {"in a header that is repeated, contained by a box around it: once",
     R"x(<div id=p style="position:relative"><div style="display:table"><div style="display:table-header-group;break-inside:avoid"><div st)x"
         R"x(yle="height:20px"><div id=f style="position:absolute;width:9px;height:20px"></div></div></div><div class=m id=a style="height:60)x"
         R"x(px"></div><div class=m id=b style="height:60px"></div></div></div>)x",
     "a 0:20+60 | b 1:20+60 | f 0:0+20"},
    {"in one, contained by it: in each",
     R"x(<div id=p style="position:relative"><div style="display:table"><div style="display:table-header-group;break-inside:avoid;positio)x"
         R"x(n:relative"><div style="height:20px"><div id=f style="position:absolute;width:9px;height:20px"></div></div></div><div class=m id)x"
         R"x(=a style="height:60px"></div><div class=m id=b style="height:60px"></div></div></div>)x",
     "a 0:20+60 | b 1:20+60 | f 0:0+20 1:0+20"},
    {"past the end of what clips it",
     R"x(<div id=p style="position:relative;overflow:clip;height:150px"><div id=f style="position:absolute;top:0;width:20px;height:400px">)x"
         R"x(</div></div>)x",
     "p 0:0+100 1:0+50 | f 0:0+100 1:0+100"},
};

TEST(FragmentPositioned, BeginWhereTheWholeOfTheirContainerHasThem) {
  for (const Probe & k : kPositioned) {
    Flow f(k.body);
    ASSERT_NE(f.root, nullptr) << k.name;
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field << " " << b.message;
    EXPECT_EQ(places(f, b, k.want), k.want) << k.name << "\n  " << k.body;
    EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
  }
}

// "If the absolutely positioned box is inside the fragmentation context, it sees the anchor box as unfragmented" (CSS Anchor Positioning 1).
// What another slice builds is refused; `want` is that, or nothing.
TEST(FragmentPositioned, WhatIsRefused) {
  const char * const before = "a positioned box that starts in a fragmentainer before its containing block 7.B4i";
  const char * const aligned = "a positioned box that is aligned in a flex or grid container that breaks 7.B4i";
  const Probe probes[] = {
      {"above the first fragment, in the second column",
       R"x(<div class=m style="height:100px"></div><div style="position:relative"><div style="position:absolute;top:-30px;width:9px;height:20px"></div>)x"
           R"x(<div class=m style="height:60px"></div></div>)x",
       before},
      {"one that is known when its container ends",
       R"x(<div class=m style="height:100px"></div><div style="position:relative"><div class=m style="height:60px"></div><div class=m style="height:60px"></div>)x"
           R"x(<div style="position:absolute;bottom:200px;width:9px;height:20px"></div></div>)x",
       before},
      {"in the first column there is none before it",
       R"x(<div style="position:relative"><div style="position:absolute;top:-30px;width:9px;height:20px"></div><div class=m style="height:60px"></div></div>)x", ""},
      {"above its container, in the same column",
       R"x(<div class=m style="height:100px"></div><div class=m style="height:40px"></div><div style="position:relative"><div style="position:absolute;to)x"
           R"x(p:-30px;width:9px;height:20px"></div><div class=m style="height:60px"></div></div>)x",
       ""},
      {"at the end of a grid, contained by a box around it",
       R"x(<div style="position:relative"><div style="display:grid;grid-template-rows:80px 80px;align-items:end"><div style="position:absolute;width:9px;h)x"
           R"x(eight:20px"></div></div></div>)x",
       aligned},
      {"at the start of one",
       R"x(<div style="position:relative"><div style="display:grid;grid-template-rows:80px 80px"><div style="position:absolute;width:9px;height:20px"></di)x"
           R"x(v></div></div>)x",
       ""},
      {"at the end of one of a given height",
       R"x(<div style="position:relative"><div style="display:grid;height:160px;align-items:end"><div style="position:absolute;width:9px;height:20px"></di)x"
           R"x(v></div></div>)x",
       ""},
  };
  for (const Probe & k : probes) {
    Flow f(k.body);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field << " " << b.message;
    EXPECT_EQ(b.refused.empty() ? "" : b.refused[0], k.want) << k.name;
  }
}

const Probe kAnchored[] = {
    {"top",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(top);left:anchor(lef)x"
         R"x(t)"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 0:50+20"},
    {"box first, top",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:20)x"
         R"x(px;height:20px;top:anchor(top);left:anchor(left)"></div><div id=y style="contain:size;height:50px;">)x"
         R"x(</div><div id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90p)x"
         R"x(x;"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 0:50+20 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"bottom",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(bottom);left:anchor()x"
         R"x(left)"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:80+20"},
    {"box first, bottom",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:20)x"
         R"x(px;height:20px;top:anchor(bottom);left:anchor(left)"></div><div id=y style="contain:size;height:50px)x"
         R"x(;"></div><div id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:)x"
         R"x(90px;"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 1:80+20 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"50%",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(50%);left:0"></div><)x"
         R"x(/div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:15+20"},
    {"box first, 50%",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:20)x"
         R"x(px;height:20px;top:anchor(50%);left:0"></div><div id=y style="contain:size;height:50px;"></div><div )x"
         R"x(id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><)x"
         R"x(/div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 1:15+20 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"bottom:anchor(bottom)",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:20px;height:20px;bottom:anchor(bottom);left:0"><)x"
         R"x(/div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:60+20"},
    {"box first, bottom:anchor(bottom)",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:20)x"
         R"x(px;height:20px;bottom:anchor(bottom);left:0"></div><div id=y style="contain:size;height:50px;"></div)x"
         R"x(><div id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"><)x"
         R"x(/div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 1:60+20 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"stretched",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:20px;top:anchor(top);bottom:anchor(bottom)"></di)x"
         R"x(v></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 0:50+50 1:0+80"},
    {"box first, stretched",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:20)x"
         R"x(px;top:anchor(top);bottom:anchor(bottom)"></div><div id=y style="contain:size;height:50px;"></div><d)x"
         R"x(iv id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></di)x"
         R"x(v></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 0:50+50 1:0+80 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"size",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:20px;height:anchor-size(height);top:0;left:0"></)x"
         R"x(div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 0:0+100 1:0+30"},
    {"box first, size",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:20)x"
         R"x(px;height:anchor-size(height);top:0;left:0"></div><div id=y style="contain:size;height:50px;"></div>)x"
         R"x(<div id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></)x"
         R"x(div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 0:0+100 1:0+30 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"area below",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;position-area:bottom center;height:10px;width:10px"></)x"
         R"x(div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:45,80+10"},
    {"box first, area below",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;position)x"
         R"x(-area:bottom center;height:10px;width:10px"></div><div id=y style="contain:size;height:50px;"></div>)x"
         R"x(<div id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></)x"
         R"x(div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 1:45,80+10 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"area center",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;position-area:center;width:10px"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:45,15+0"},
    {"box first, area center",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;position)x"
         R"x(-area:center;width:10px"></div><div id=y style="contain:size;height:50px;"></div><div id=a style="an)x"
         R"x(chor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 1:45,15+0 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"anchor-center",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height:90px;"></div><div id=f)x"
         R"x( style="position:absolute;position-anchor:--a;width:10px;height:10px;top:0;left:0;align-self:anchor-)x"
         R"x(center"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:10+10"},
    {"box first, anchor-center",
     R"x(<div id=p style="position:relative;"><div id=f style="position:absolute;position-anchor:--a;width:10)x"
         R"x(px;height:10px;top:0;left:0;align-self:anchor-center"></div><div id=y style="contain:size;height:50p)x"
         R"x(x;"></div><div id=a style="anchor-name:--a;height:130px;"></div><div id=z style="contain:size;height)x"
         R"x(:90px;"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | f 1:10+10 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90"},
    {"whole anchor in the 2nd",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=b sty)x"
         R"x(le="contain:size;height:60px;"></div><div id=a style="anchor-name:--a;height:20px;"></div><div id=z )x"
         R"x(style="contain:size;height:90px;"></div><div id=f style="position:absolute;position-anchor:--a;width)x"
         R"x(:20px;height:20px;top:anchor(bottom);left:0"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | b 1:0+60 | a 1:60+20 | z 2:0+90 | f 1:80+20"},
    {"whole anchor in the 1st",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:20px;"></div><div id=b style="contain:size;height:60px;"></div><div id=z )x"
         R"x(style="contain:size;height:90px;"></div><div id=f style="position:absolute;position-anchor:--a;width)x"
         R"x(:20px;height:20px;top:anchor(bottom);left:0"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+20 | b 1:0+60 | z 2:0+90 | f 0:70+20"},
    {"anchor after an empty room",
     R"x(<div id=p style="position:relative;"><div id=b style="contain:size;height:70px;"></div><div id=c sty)x"
         R"x(le="contain:size;height:60px;"></div><div id=a style="anchor-name:--a;height:60px;"></div><div id=f )x"
         R"x(style="position:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(top);left:0"></div></)x"
         R"x(div>)x",
     "p 0:0+100 1:0+100 2:0+20 | b 0:0+70 | c 1:0+60 | a 1:60+40 2:0+20 | f 1:60+20"},
    {"an inline anchor on lines",
     R"x(<div id=p style="position:relative;">X<br>X<br>X<br><span id=a style="anchor-name:--a">X<br>X<br>X<b)x"
         R"x(r>X</span><div id=f style="position:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(b)x"
         R"x(ottom);left:0"></div></div>)x",
     "p 0:0+100 1:0+40 | a 0:60+20 0:80+20 1:0+20 1:20+20 | f 1:40+20"},
    {"anchor in a nested block",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=q sty)x"
         R"x(le=""><div id=b style="contain:size;height:20px;"></div><div id=a style="anchor-name:--a;height:130p)x"
         R"x(x;"></div></div><div id=f style="position:absolute;position-anchor:--a;width:20px;height:20px;top:an)x"
         R"x(chor(bottom);left:0"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+0 | y 0:0+50 | q 0:50+50 1:0+100 | b 0:50+20 | a 0:70+30 1:0+100 | f 2:0+20"},
    {"anchored to a positioned box",
     R"x(<div id=p style="position:relative;"><div id=a style="position:absolute;top:80px;height:90px;width:9)x"
         R"x(px;anchor-name:--a"></div><div id=b style="contain:size;height:90px;"></div><div id=c style="contain)x"
         R"x(:size;height:90px;"></div><div id=d style="contain:size;height:90px;"></div><div id=f style="positio)x"
         R"x(n:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(bottom);left:anchor(right)"></div><)x"
         R"x(/div>)x",
     "p 0:0+100 1:0+100 2:0+90 | a 0:80+20 1:0+70 | b 0:0+90 | c 1:0+90 | d 2:0+90 | f 1:9,70+20"},
    {"a transformed anchor",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;transform:translateX(30px);width:20px"></div><div id=z style="conta)x"
         R"x(in:size;height:90px;"></div><div id=f style="position:absolute;position-anchor:--a;width:20px;height)x"
         R"x(:20px;top:anchor(bottom);left:anchor(left)"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:50+50 1:0+80 | z 2:0+90 | f 1:30,80+20"},
    {"a relative anchor",
     R"x(<div id=p style="position:relative;"><div id=y style="contain:size;height:50px;"></div><div id=a sty)x"
         R"x(le="anchor-name:--a;height:130px;position:relative;top:10px;left:5px"></div><div id=z style="contain)x"
         R"x(:size;height:90px;"></div><div id=f style="position:absolute;position-anchor:--a;width:20px;height:2)x"
         R"x(0px;top:anchor(bottom);left:anchor(left)"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | y 0:0+50 | a 0:5,60+50 1:5,10+80 | z 2:0+90 | f 1:5,90+10 2:5,0+10"},
    {"the last column holds the container, the anchor outside it",
     R"x(<div id=b style="contain:size;height:90px;"></div><div id=a style="anchor-name:--a;height:60px;"></d)x"
         R"x(iv><div id=p style="position:relative;"><div id=z style="contain:size;height:30px;"></div><div id=f )x"
         R"x(style="position:absolute;position-anchor:--a;width:20px;height:20px;top:anchor(top,7px);left:0"></di)x"
         R"x(v></div>)x",
     "b 0:0+90 | a 0:90+10 1:0+50 | p 1:50+30 | z 1:50+30 | f 1:57+20"},
    {"a chain",
     R"x(<div id=p style="position:relative"><div class=m id=y style="height:90px"></div><div class=m id=z st)x"
         R"x(yle="height:90px"></div><div class=m id=b style="height:90px"></div><div id=q style="position:absolu)x"
         R"x(te;width:20px;height:20px;bottom:180px;left:0;anchor-name:--q"></div><div id=r style="position:absol)x"
         R"x(ute;width:20px;height:20px;position-anchor:--q;top:anchor(bottom);left:0;anchor-name:--r"></div><div)x"
         R"x( id=f style="position:absolute;width:20px;height:20px;position-anchor:--r;top:anchor(bottom);left:0")x"
         R"x(></div></div>)x",
     "y 0:0+90 | q 0:90+10 1:0+10 | r 1:10+20 | f 1:30+20"},
    {"an anchor past the end of the container",
     R"x(<div id=p style="position:relative"><div class=m id=y style="height:30px"></div><div id=q style="pos)x"
         R"x(ition:absolute;width:20px;height:20px;top:150px;anchor-name:--q"></div><div id=f style="position:abs)x"
         R"x(olute;width:20px;height:20px;position-anchor:--q;top:anchor(bottom)"></div></div>)x",
     "q 1:50+20 | f 1:70+20"},
    {"an anchor past the end of the container, two fragments down",
     R"x(<div id=p style="position:relative"><div class=m id=y style="height:30px"></div><div id=q style="pos)x"
         R"x(ition:absolute;width:20px;height:20px;top:150px;height:120px;anchor-name:--q"></div><div id=f style=)x"
         R"x("position:absolute;width:20px;height:20px;position-anchor:--q;top:anchor(top)"></div><div id=w style)x"
         R"x(="position:absolute;width:20px;height:20px;position-anchor:--q;top:anchor(bottom)"></div></div>)x",
     "q 1:50+50 2:0+70 | f 1:50+20 | w 2:70+20"},
    {"an anchor of a definite height below its container",
     R"x(<div id=p style="position:relative;height:50px"><div class=m id=y style="height:90px"></div><div cla)x"
         R"x(ss=m id=a style="anchor-name:--a;height:60px"></div><div id=f style="position:absolute;width:20px;he)x"
         R"x(ight:20px;position-anchor:--a;top:anchor(bottom);left:0"></div></div>)x",
     "p 0:0+50 1:0+0 | a 1:0+60 | f 1:60+20"},
    {"an inline container",
     R"x(<div id=s><span id=p style="position:relative">X<br>X<br>X<br>X<br>X<br><span id=a style="anchor-nam)x"
         R"x(e:--a">X</span><br>X<div id=f style="position:absolute;width:20px;height:20px;position-anchor:--a;to)x"
         R"x(p:anchor(top);left:anchor(right)"></div></span></div>)x",
     "a 1:0+20 | f 1:20,0+20"},
    {"an anchor that goes back, and a fallback",
     R"x(<div id=p style="position:relative;"><div id=b style="contain:size;height:90px;"></div><div id=c style="contain:size;height:90px;"></div>)x"
         R"x(<div id=d style="contain:size;height:90px;"></div><div id=g style="position:absolute;bottom:200px;height:20px;width:9px;anchor-name:--a"></div>)x"
         R"x(<div id=f style="position:absolute;position-anchor:--a;width:20px;height:10px;top:anchor(bottom, 0px);left:0"></div></div>)x",
     "p 0:0+100 1:0+100 2:0+90 | g 0:70+20 | f 0:90+10"},
    {"an anchor that goes on past the end",
     R"x(<div id=p style="position:relative;height:50px"><div id=g style="position:absolute;top:20px;height:100px;width:9px;anchor-name:--a"></div>)x"
         R"x(<div id=f style="position:absolute;position-anchor:--a;width:20px;height:10px;top:anchor(bottom, 0px);left:0"></div></div>)x",
     "p 0:0+50 1:0+0 | g 0:20+80 1:0+20 | f 1:20+10"},
    {"an anchor that begins well past the end",
     R"x(<div id=p style="position:relative;height:150px"><div id=g style="position:absolute;top:330px;height:20px;width:9px;anchor-name:--a"></div>)x"
         R"x(<div id=f style="position:absolute;position-anchor:--a;width:20px;height:10px;top:anchor(bottom, 0px);left:0"></div></div>)x",
     "p 0:0+100 1:0+50 2:0+0 3:0+0 | g 3:30+20 | f 3:50+10"},
    {"in an inline box",
     R"x(<div id=p>X<br><span style="position:relative"><b id=a style="anchor-name:--a">X</b><br>X<br>X<br>X<br>X<br>X)x"
         R"x(<b id=f style="position:absolute;position-anchor:--a;width:20px;height:10px;top:anchor(bottom, 0px);left:0"></b></span></div>)x",
     "p 0:0+100 1:0+40 | a 0:20+20 | f 0:40+10"},
    {"above the end of an anchor that goes on",
     R"x(<div id=p style="position:relative;height:50px"><div id=g style="position:absolute;top:20px;height:100px;width:9px;anchor-name:--a"></div>)x"
         R"x(<div id=f style="position:absolute;position-anchor:--a;width:20px;height:10px;top:calc(anchor(bottom, 0px) - 40px);left:0"></div></div>)x",
     "p 0:0+50 1:0+0 | g 0:20+80 1:0+20 | f 0:80+10"},
    {"in an inline box, in the fragment after the anchor's",
     R"x(<div id=p>X<br><span style="position:relative"><b id=a style="anchor-name:--a">X</b><br>X<br>X<br>X<br>X<br>X)x"
         R"x(<b id=f style="position:absolute;position-anchor:--a;width:20px;height:10px;top:calc(anchor(bottom, 0px) + 70px);left:0"></b></span></div>)x",
     "p 0:0+100 1:0+40 | a 0:20+20 | f 1:10+10"},
};

TEST(FragmentPositioned, SeeAnchorsWhole) {
  for (const Probe & k : kAnchored) {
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

struct Part {
  int piece;
  double start, high;
};

std::vector<Part> parts_of(const std::string & where) {
  std::vector<Part> out;
  std::istringstream in(where);
  for (std::string at; in >> at;) {
    Part p{};
    EXPECT_EQ(std::sscanf(at.c_str(), "%d:%lf+%lf", &p.piece, &p.start, &p.high), 3) << at;
    out.push_back(p);
  }
  return out;
}

// Nested containers of blocks and lines, and in them positioned boxes (`q`, `r`, `w` and up to three more), each with a given `top`.
// `tops` answers those, with the container of each; `without` is the page without them.
struct Tops {
  std::string body, without;
  std::map<char, std::pair<char, int>> tops;
};

Tops page_of(std::mt19937 & rng) {
  Tops t;
  const char * flows = "sabcdef", * outs = "pyzghq";
  auto high = [&] { return std::to_string(10 * (1 + rng() % 12)); };
  std::function<void(int, char)> box = [&](int depth, char container) {
    if (!*flows) {
      return;
    }
    const char id = *flows++;
    const bool holds = depth == 0 || rng() % 2;
    const std::string start = std::string("<div id=") + id + (holds ? " style=\"position:relative" : " style=\"");
    const char in = holds ? id : container;
    t.body += start, t.without += start;
    auto positioned = [&] {
      if (*outs && rng() % 100 < 45) {
        const int top = (int)(rng() % 20) * 15;
        t.tops[*outs] = {in, top};
        t.body += std::string("<div id=") + *outs++ + " style=\"position:absolute;width:20px;top:" + std::to_string(top) + "px;height:" +
            high() + "px\"></div>";
      }
    };
    if (rng() % 3 == 0) {
      const std::string h = ";height:" + high() + "px\">";
      t.body += h, t.without += h;
      positioned();
    }
    else {
      t.body += "\">", t.without += "\">";
      for (unsigned k = 1 + rng() % 3; k; k--) {
        positioned();
        const std::string plain = "<div style=\"height:" + high() + "px\"></div>";
        t.body += plain, t.without += plain;
        if (depth < 3) {
          box(depth + 1, in);
        }
      }
    }
    t.body += "</div>", t.without += "</div>";
  };
  for (int k = 0; k < 3; k++) {
    box(0, 0);
  }
  return t;
}

// No positioned box moves what is in the flow, each begins in the fragment of its container that has its place in the whole, and goes on from
// there in one fragmentainer after another till all of its height is laid out.
TEST(FragmentPositioned, RandomPages) {
  size_t divided = 0, later = 0;
  int passes = 0;
  for (unsigned seed = 0; seed < 120; seed++) {
    std::mt19937 rng(seed);
    const Tops t = page_of(rng);
    Flow f(t.body), g(t.without);
    for (int room : {100, 61, 173, 30}) {
      const std::string at = std::to_string(seed) + " " + std::to_string(room) + " " + t.body;
      const Broken b = lay(f, high_of(room * 64)), plain = lay(g, high_of(room * 64));
      ASSERT_EQ(b.result, GLAY_OK) << b.message << " " << at;
      ASSERT_TRUE(b.refused.empty()) << b.refused[0] << " " << at;
      passes += b.passes - 1;
      auto all = rects(f, b);
      for (const auto & [id, where] : rects(g, plain)) {
        const auto want = parts_of(where), got = parts_of(all[id]);
        ASSERT_GE(got.size(), want.size()) << id << " " << at;
        for (size_t i = 0; i < got.size(); i++) {
          if (i < want.size()) {
            ASSERT_TRUE(got[i].piece == want[i].piece && got[i].start == want[i].start && got[i].high == want[i].high) << id << " " << all[id] << " not " << where << " " << at;
          }
          else {
            ASSERT_TRUE(got[i].high == 0 && got[i].start == 0 && got[i].piece == got[i - 1].piece + 1) << id << " " << all[id] << " " << at;
          }
        }
      }
      for (const auto & [id, place] : t.tops) {
        const auto own = parts_of(all[std::string(1, id)]), around = parts_of(all[std::string(1, place.first)]);
        ASSERT_FALSE(own.empty()) << id << " " << at;
        double before = 0, high = 0;
        size_t in = 0;
        while (in + 1 < around.size() && around[in + 1].high > 0 && place.second >= before + around[in].high) {
          before += around[in++].high;
        }
        // (Past the end of its container it goes by the room that is left there, which the rows above have.)
        if (place.second < before + around[in].high) {
          ASSERT_EQ(own[0].piece, around[in].piece) << id << " " << at;
          ASSERT_EQ(own[0].start, around[in].start + place.second - before) << id << " " << at;
        }
        for (size_t i = 0; i < own.size(); i++) {
          high += own[i].high;
          ASSERT_TRUE(!i || (own[i].piece == own[i - 1].piece + 1 && own[i].start == 0)) << id << " " << at;
        }
        ASSERT_GT(high, 0) << id << " " << at;
        divided += own.size() > 1;
        later += own[0].piece > around[0].piece;
      }
    }
  }
  EXPECT_GT(divided, 150u);
  EXPECT_GT(later, 150u);
  EXPECT_GT(passes, 30);
}

// What an inline box contains is where it is in one fragmentainer as high as all of them, for each place its box can end in.
TEST(FragmentPositioned, InlineContainersAreAsInOneFragmentainer) {
  size_t divided = 0;
  for (int first = 0; first < 5; first++) {
    for (int lines = 1; lines < 14; lines++) {
      std::string body = "<div id=p style=\"line-height:20px;orphans:1;widows:1\">";
      for (int i = 0; i < first; i++) {
        body += "aa<br>";
      }
      body += "a<span id=s style=\"position:relative\">a";
      for (int i = 1; i < lines; i++) {
        body += "<br>aa";
      }
      body += "<b id=f style=\"position:absolute;width:20px;height:10px;left:0;top:0\"></b><b id=g style=\"position:absolute;width:20px;height:10px;left:0;bottom:0\"></b>"
              "<b id=h style=\"position:absolute;width:20px;height:10px;left:0;top:50%\"></b></span>a<br>aa</div>";
      Flow f(body);
      const Broken b = lay(f), whole = lay(f, high_of(100000 * 64));
      ASSERT_EQ(b.result, GLAY_OK) << b.message << " " << body;
      ASSERT_TRUE(b.refused.empty()) << b.refused[0];
      const auto got = rects(f, b), want = rects(f, whole);
      for (const char * id : {"f", "g", "h"}) {
        const auto x = parts_of(got.at(id)), y = parts_of(want.at(id));
        ASSERT_EQ(y.size(), 1u);
        ASSERT_FALSE(x.empty()) << id << " " << body;
        EXPECT_EQ(100 * x[0].piece + x[0].start, y[0].start) << id << " " << body;
      }
      divided += b.pieces.size() > 1;
    }
  }
  EXPECT_GT(divided, 30u);
}

// On pages the rest of a whole box that is taller than one is on the next.
TEST(FragmentPositioned, WholeOnesAreSlicedOnPages) {
  const char * const body = R"(<div id=p style="position:relative;height:20px"><div id=f class=m style="position:absolute;top:10px;height:130px;width:20px"></div></div>)";
  Flow f(body);
  Rooms in;
  in.kind = GLAY_FRAGMENTATION_PAGE;
  const Broken pages = lay(f, in), columns = lay(f);
  ASSERT_EQ(pages.result, GLAY_OK) << pages.message;
  ASSERT_EQ(columns.result, GLAY_OK) << columns.message;
  EXPECT_EQ(pages.pieces.size(), 2u);
  EXPECT_EQ(columns.pieces.size(), 1u);
}

// They are in a fragment in tree order, whichever of them began first.
TEST(FragmentPositioned, AreInTreeOrder) {
  Flow f(R"(<div id=p style="position:relative;height:250px"><div id=g style="position:absolute;top:120px;height:20px;width:20px"></div><div id=f style="position:absolute;top:0;height:230px;width:20px"></div><div id=h style="position:absolute;top:110px;height:20px;width:20px"></div></div>)");
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.message;
  ASSERT_EQ(b.pieces.size(), 3u);
  std::string order;
  std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(b.pieces[1])};
  while (!todo.empty()) {
    const GLAY_Fragment * at = todo.back();
    todo.pop_back();
    for (const char * n = "fgh"; *n && glay_fragment_box(at); n++) {
      if (glay_box_node(glay_fragment_box(at)) == f.p.el((std::string("#") + *n).c_str())) {
        order += *n;
      }
    }
    for (size_t i = glay_fragment_child_count(at); i; i--) {
      todo.push_back(glay_fragment_child(at, i - 1));
    }
  }
  EXPECT_EQ(order, "gfh");
}

// A column is as high as the tallest of them that no break divides.
TEST(FragmentPositioned, WhatBalancingIsTold) {
  /* One that crosses the end of the column is told with what is above it there: a column that holds it is as high as both. */
  for (const auto [high, told] : {std::pair{40, 40}, {90, 90}, {95, 105}, {130, 140}}) {
    Flow f(R"(<div id=p style="position:relative;height:20px"><div id=f class=m style="position:absolute;top:10px;width:20px;height:)" + std::to_string(high) +
        R"(px"></div></div>)");
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << b.message;
    EXPECT_EQ(glay_unit_to_raw(glay_layout_result_outputs(b.pieces[0])->tallest_unbreakable) / 64, told);
  }
}

// What a fragmentainer with no end answered is no answer for one that ends below the containing block and above the box's end.
TEST(FragmentPositioned, AreAskedAgainWhereAnEndlessOneHadRoom) {
  for (const bool whole : {false, true}) {
    Flow f(std::string(R"(<div id=p style="position:relative">aa<div id=f )") + (whole ? "class=m " : "") + R"(style="position:absolute;top:5px;height:50px;width:9px"></div></div>)");
    GLAY_Environment env = viewport();
    GLAY_ConstraintSpace s = space_of(100 * 64);
    GLAY_Limits limits{};
    GLAY_Error e{};
    GLAY_LayoutResult * r = nullptr;
    s.environment = &env;
    ASSERT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
    ASSERT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(20 * 64, nullptr), 0, 0, nullptr, &limits, &e), GLAY_OK);
    glay__fragmentainer_endless(&s);
    ASSERT_EQ(glay_layout(f.root, &s, &limits, recycled(), &r, &e), GLAY_OK) << e.message;
    EXPECT_EQ(glay_fragment_break_token(glay_layout_result_fragment(r)), nullptr);
    EXPECT_EQ(glay_unit_to_raw(glay_layout_result_outputs(r)->tallest_unbreakable) / 64, whole ? 50 : 20);
    glay_layout_result_unref(r);
    Rooms low;
    low.high = [](size_t) { return 20 * 64; };
    EXPECT_EQ(places(f, lay(f, low), "p | f"), whole ? "p 0:0+20 | f 0:5+50" : "p 0:0+20 1:0+0 2:0+0 | f 0:5+15 1:0+20 2:0+15");
  }
}

TEST(FragmentPositioned, FailedAllocations) {
  const char * const rows[] = {
      R"(<div id=p style="position:relative"><div id=f style="position:absolute;top:130px;width:20px;height:120px"></div><div id=g style="position:absolute;top:20px;width:20px"><div id=q style="height:70px"></div><div id=w style="height:70px"></div></div><div id=a style="height:170px"></div></div>)",
      R"(<div id=p style="position:relative;height:30px"><div id=s style="position:relative;height:20px"><div id=f style="position:absolute;top:10px;width:20px;height:250px"></div></div></div><div id=b style="height:90px"></div>)",
      R"(<div id=p style="line-height:20px;orphans:1;widows:1">aa<br>a<span id=s style="position:relative">a<br>aa<br>aa<br>aa<br>aa<br>aa<b id=f style="position:absolute;width:20px;height:90px;left:0;top:0"></b><b id=g style="position:absolute;width:20px;height:20px;left:0;bottom:0"></b></span></div>)",
  };
  for (const char * body : rows) {
    Flow f(body);
    const Broken whole = lay(f);
    ASSERT_EQ(whole.result, GLAY_OK) << whole.message;
    ASSERT_TRUE(whole.refused.empty()) << whole.refused[0];
    ASSERT_GT(whole.pieces.size(), 1u) << body;
    fail_each(body, all_of, all_of(f, whole));
  }
}

// The work, in allocations, of boxes that wait in one container: each is met where it begins, and not in every fragment before.
TEST(FragmentPositioned, WorkGrowsWithTheBoxesAndTheFragmentainers) {
  auto cost = [](size_t n, bool in_lines) {
    std::string body = in_lines ? "<div style=\"line-height:20px\"><span style=\"position:relative\">"
                                : "<div style=\"position:relative;height:" + std::to_string(100 * n) + "px\">";
    for (size_t i = 0; i < n; i++) {
      body += "<b style=\"position:absolute;width:20px;height:30px;left:0;top:" + std::to_string(100 * i + 10) + "px\"></b>";
      body += in_lines ? "a<br>a<br>a<br>a<br>a<br>" : "";
    }
    body += in_lines ? "</span>" : "";
    Counter c;
    Flow f(body + "</div>", "", "", &c.a);
    Rooms in;
    in.allocator = &c.a;
    const size_t from = c.count;
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << b.message;
    EXPECT_TRUE(b.refused.empty());
    EXPECT_EQ(b.pieces.size(), n);
    return c.count - from;
  };
  for (bool in_lines : {false, true}) {
    EXPECT_LT(cost(160, in_lines), cost(80, in_lines) * 22 / 10) << in_lines << " " << cost(40, in_lines) << " " << cost(80, in_lines) << " " << cost(160, in_lines);
  }
}

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
