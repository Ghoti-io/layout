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

// Block boxes broken across fragmentainers (CSS Fragmentation 3 and 4; design.md section 16).

#include "fragments.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace fragments;

namespace {

struct Probe {
  const char * name, * body, * want;
};

// What Chromium lays out in columns 100px wide and high, which is the text where the browsers differ. Boxes of class
// `m` are monolithic. The `#t` of its page is the multi-column container.
const Probe kProbes[] = {
    {"pulled up to the start, border-top 10, kid 100",
     R"(<div id=s class=m style="height:20px;"></div><div id=d style="margin-top:-20px;border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+20 | d 0:0+100 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"pulled up to 5 under it",
     R"(<div id=s class=m style="height:20px;"></div><div id=d style="margin-top:-15px;border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+20 | d 1:0+100 2:0+100 | a 2:0+100 | z 3:0+10"},
    {"kid as tall as the column under a border-top 10",
     R"(<div id=d style="border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"the same 60 down",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 1:0+100 2:0+100 | a 2:0+100 | z 3:0+10"},
    {"padding-top 60 after 20, kid 50",
     R"(<div id=s class=m style="height:20px;"></div><div id=d style="padding-top:60px"><div id=a class=m style="height:50px;"></div></div>)",
     "s 0:0+20 | d 1:0+100 2:0+50 | a 2:0+50"},
    {"padding-top 60 at start, kid 50",
     R"(<div id=d style="padding-top:60px"><div id=a class=m style="height:50px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+50 | a 1:0+50 | z 1:50+10"},
    {"padding-bottom 40 past the end after kid 10",
     R"(<div id=s class=m style="height:80px;"></div><div id=d style="padding-bottom:40px"><div id=a class=m style="height:10px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | d 1:0+50 | a 1:0+10 | z 1:50+10"},
    {"padding-bottom 20, kid fills column",
     R"(<div id=d style="padding-bottom:20px"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+20 | a 0:0+100 | z 1:20+10"},
    {"empty box 150 high at 60",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:150px"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+40 1:0+100 2:0+10 | z 2:10+10"},
    {"empty box with border 20s and height 100 at 60",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:100px;border:20px solid"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+40 1:0+100 | z 2:0+10"},
    {"empty box with padding-top 150",
     R"(<div id=d style="padding-top:150px"></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+150 | z 1:0+10"},
    {"height 50 with kids 40x4, sibling after",
     R"(<div id=d style="height:50px"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div><div id=z class=m style="height:10px;"></div><div id=y class=m style="height:90px;"></div>)",
     "d 0:0+50 1:0+0 | a 0:0+40 | b 0:40+40 | c 1:0+40 | e 1:40+40 | z 0:50+10 | y 1:0+90"},
    {"max-height 50 the same",
     R"(<div id=d style="max-height:50px"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div><div id=z class=m style="height:10px;"></div><div id=y class=m style="height:90px;"></div>)",
     "d 0:0+50 1:0+0 | a 0:0+40 | b 0:40+40 | c 1:0+40 | e 1:40+40 | z 0:50+10 | y 1:0+90"},
    {"height 50 in a parent with a border",
     R"(<div id=p style="border-bottom:5px solid"><div id=d style="height:50px"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "p 0:0+55 1:0+0 | d 0:0+50 1:0+0 | a 0:0+40 | b 0:40+40 | c 1:0+40 | z 0:55+10"},
    {"min-height 150, kids 60 60",
     R"(<div id=d style="min-height:150px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60 | z 1:60+10"},
    {"height 150, kids 60 60 (gap is progress)",
     R"(<div id=d style="height:150px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+50 | a 0:0+60 | b 1:0+60 | z 1:50+10"},
    {"height 110, kids 60 60",
     R"(<div id=d style="height:110px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+10 | a 0:0+60 | b 1:0+60 | z 1:10+10"},
    {"height 100, kids 60 60",
     R"(<div id=d style="height:100px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+0 | a 0:0+60 | b 1:0+60 | z 1:0+10"},
    {"zero-high at the exact end",
     R"(<div id=a class=m style="height:100px;"></div><div id=d></div><div id=e></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+100 | d 0:100+0 | e 0:100+0 | z 1:0+10"},
    {"zero-high after an overflow",
     R"(<div id=a class=m style="height:130px;"></div><div id=d></div><div id=e></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+130 | d 1:0+0 | e 1:0+0 | z 1:0+10"},
    {"sibling after an overflow",
     R"(<div id=a class=m style="height:130px;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+130 | z 1:0+10"},
    {"nested first kids, none fits",
     R"(<div id=s class=m style="height:60px;"></div><div id=c><div id=d><div id=a class=m style="height:50px;"></div></div></div>)",
     "s 0:0+60 | c 1:0+50 | d 1:0+50 | a 1:0+50"},
    {"kid after an empty one",
     R"(<div id=s class=m style="height:60px;"></div><div id=d><div id=e></div><div id=a class=m style="height:50px;"></div></div>)",
     "s 0:0+60 | d 0:60+40 1:0+50 | e 0:60+0 | a 1:0+50"},
    {"kid after an empty one with margin 10",
     R"(<div id=s class=m style="height:60px;"></div><div id=d><div id=e style="margin-top:10px"></div><div id=a class=m style="height:50px;"></div></div>)",
     "s 0:0+60 | d 0:70+30 1:0+50 | e 0:70+0 | a 1:0+50"},
    {"zero kid then height",
     R"(<div id=s class=m style="height:100px;"></div><div id=d style="height:30px"></div>)",
     "s 0:0+100 | d 1:0+30"},
    {"forced before b",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div>)",
     "a 0:0+20 | b 1:0+20"},
    {"forced after a",
     R"(<div id=a class=m style="height:20px;break-after:column;"></div><div id=b class=m style="height:20px;"></div>)",
     "a 0:0+20 | b 1:0+20"},
    {"forced after a and before b: one break",
     R"(<div id=a class=m style="height:20px;break-after:column;"></div><div id=b class=m style="height:20px;break-before:column;"></div>)",
     "a 0:0+20 | b 1:0+20"},
    {"forced on the first kid of the column",
     R"(<div id=a class=m style="height:20px;break-before:column;"></div><div id=b class=m style="height:20px;"></div>)",
     "a 0:0+20 | b 0:20+20"},
    {"forced on the last kid",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-after:column;"></div>)",
     "a 0:0+20 | b 0:20+20"},
    {"first kid of d",
     R"(<div id=a class=m style="height:20px;"></div><div id=d><div id=b class=m style="height:20px;break-before:column;"></div></div>)",
     "a 0:0+20 | d 1:0+20 | b 1:0+20"},
    {"first kid of d, d has border and padding",
     R"(<div id=a class=m style="height:20px;"></div><div id=d style="border:5px solid;padding:5px"><div id=b class=m style="height:20px;break-before:column;"></div></div>)",
     "a 0:0+20 | d 1:0+40 | b 1:10+20"},
    {"first kid of first kid",
     R"(<div id=a class=m style="height:20px;"></div><div id=c><div id=d><div id=b class=m style="height:20px;break-before:column;"></div></div></div>)",
     "a 0:0+20 | c 1:0+20 | d 1:0+20 | b 1:0+20"},
    {"last kid of d, z after",
     R"(<div id=d><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-after:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+40 | a 0:0+20 | b 0:20+20 | z 1:0+10"},
    {"last of d with height 80",
     R"(<div id=d style="height:80px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-after:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+80 | a 0:0+20 | b 0:20+20 | z 1:0+10"},
    {"forced inside height 30, z after",
     R"(<div id=d style="height:30px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+30 1:0+0 | a 0:0+20 | b 1:0+20 | z 0:30+10"},
    {"forced inside height 80, z after",
     R"(<div id=d style="height:80px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+80 1:0+0 | a 0:0+20 | b 1:0+20 | z 0:80+10"},
    {"empty box forced before",
     R"(<div id=a class=m style="height:20px;"></div><div id=e style="break-before:column;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+20 | e 1:0+0 | z 1:0+10"},
    {"empty box forced after",
     R"(<div id=a class=m style="height:20px;"></div><div id=e style="break-after:column;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+20 | e 0:20+0 | z 1:0+10"},
    {"empty box forced both",
     R"(<div id=a class=m style="height:20px;"></div><div id=e style="break-before:column;break-after:column;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+20 | e 1:0+0 | z 2:0+10"},
    {"page in a column on screen; `always`, which Chromium does not know",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:page"></div><div id=z class=m style="height:10px;break-before:always"></div>)",
     "a 0:0+20 | b 0:20+20 | z 1:0+10"},
    {"margin after forced",
     R"(<div id=a class=m style="height:20px;margin-bottom:15px"></div><div id=b class=m style="height:20px;break-before:column;margin-top:25px"></div>)",
     "a 0:0+20 | b 1:25+20"},
    {"margins through d after forced",
     R"(<div id=a class=m style="height:20px;"></div><div id=d style="margin-top:10px"><div id=b class=m style="height:20px;break-before:column;margin-top:25px"></div></div>)",
     "a 0:0+20 | d 1:25+20 | b 1:25+20"},
    {"margins after forced after",
     R"(<div id=a class=m style="height:20px;break-after:column;"></div><div id=d style="margin-top:10px"><div id=b class=m style="height:20px;margin-top:25px"></div></div>)",
     "a 0:0+20 | d 1:25+20 | b 1:25+20"},
    {"margin before unforced",
     R"(<div id=a class=m style="height:80px;"></div><div id=b class=m style="height:40px;margin-top:25px"></div>)",
     "a 0:0+80 | b 1:0+40"},
    {"margins through d at unforced",
     R"(<div id=a class=m style="height:80px;"></div><div id=d style="margin-top:10px"><div id=b class=m style="height:40px;margin-top:25px"></div></div>)",
     "a 0:0+80 | d 1:0+40 | b 1:0+40"},
    {"margin larger than the rest",
     R"(<div id=a class=m style="height:80px;margin-bottom:50px"></div><div id=b class=m style="height:40px;"></div>)",
     "a 0:0+80 | b 1:0+40"},
    {"margin larger than the rest, zero box",
     R"(<div id=a class=m style="height:80px;margin-bottom:50px"></div><div id=e></div><div id=b class=m style="height:40px;"></div>)",
     "a 0:0+80 | e 1:0+0 | b 1:0+40"},
    {"margin fills exactly",
     R"(<div id=a class=m style="height:80px;margin-bottom:20px"></div><div id=b class=m style="height:40px;"></div>)",
     "a 0:0+80 | b 1:0+40"},
    {"empty box with margins then kid, unforced",
     R"(<div id=a class=m style="height:90px;"></div><div id=e style="margin:15px 0"></div><div id=b class=m style="height:40px;margin-top:20px"></div>)",
     "a 0:0+90 | e 1:0+0 | b 1:0+40"},
    {"empty margined box after break",
     R"(<div id=a class=m style="height:100px;"></div><div id=e style="margin:15px 0"></div><div id=b class=m style="height:40px;margin-top:20px"></div>)",
     "a 0:0+100 | e 1:0+0 | b 1:0+40"},
    {"last margin of d over the end, z after",
     R"(<div id=d><div id=a class=m style="height:80px;margin-bottom:50px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+80 | a 0:0+80 | z 1:0+10"},
    {"last margin of d inside its border, z after",
     R"(<div id=d style="border-bottom:5px solid"><div id=a class=m style="height:80px;margin-bottom:50px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+5 | a 0:0+80 | z 1:5+10"},
    {"first kid with margin 50 moves d, kid not fitting",
     R"(<div id=a class=m style="height:20px;"></div><div id=d><div id=b class=m style="height:40px;margin-top:50px"></div></div>)",
     "a 0:0+20 | d 1:0+40 | b 1:0+40"},
    {"negative margin after break",
     R"(<div id=a class=m style="height:100px;"></div><div id=b class=m style="height:40px;margin-top:-10px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+100 | b 1:0+40 | z 1:40+10"},
    {"negative margin pulls back in",
     R"(<div id=a class=m style="height:110px;"></div><div id=b class=m style="height:5px;margin-top:-20px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+110 | b 0:90+5 | z 1:0+10"},
    {"orphan padding: d pads 30 at end, kid 60, z",
     R"(<div id=d style="padding-bottom:30px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:20px;"></div>)",
     "d 0:0+90 | a 0:0+60 | z 1:0+20"},
    {"relative kid over a break",
     R"(<div id=a class=m style="height:60px;"></div><div id=d style="height:80px;position:relative;top:10px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+60 | d 0:70+40 1:10+40 | z 1:40+10"},
    {"flow-root broken",
     R"(<div id=a class=m style="height:60px;"></div><div id=d style="display:flow-root;margin-top:10px"><div id=b class=m style="height:20px;"></div><div id=c class=m style="height:20px;margin-bottom:15px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+60 | d 0:70+30 1:0+35 | b 0:70+20 | c 1:0+20 | z 1:35+10"},
    {"percentage kid of a broken box",
     R"(<div id=a class=m style="height:60px;"></div><div id=d style="height:80px"><div id=b class=m style="height:0px;height:50%"></div><div id=c class=m style="height:0px;height:50%"></div></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+60 | d 0:60+40 1:0+40 | b 0:60+40 | c 1:0+40 | z 1:40+10"},
    {"margin 25 on a full-column first kid",
     R"(<div id=a class=m style="height:100px;margin-top:25px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 1:0+100 | z 2:0+10"},
    {"forced, margin 25, full column",
     R"(<div id=s class=m style="height:10px;"></div><div id=a class=m style="height:100px;break-before:column;margin-top:25px"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+10 | a 2:0+100 | z 3:0+10"},
    {"border 10 > plain > full column",
     R"(<div id=d style="border-top:10px solid"><div id=e><div id=a class=m style="height:100px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+100 | e 0:10+90 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"at 60: height 30, border-bottom 20, empty",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:30px;border-bottom:20px solid"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+30 1:0+20 | z 1:20+10"},
    {"at 60: height 30, border-bottom 20, kid 30",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:30px;border-bottom:20px solid"><div id=a class=m style="height:30px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 1:0+50 | a 1:0+30 | z 1:50+10"},
    {"at 60: height 30, border-bottom 20, kid 10",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:30px;border-bottom:20px solid"><div id=a class=m style="height:10px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+30 1:0+20 | a 0:60+10 | z 1:20+10"},
    {"at 60: height 38, border-bottom 20, empty",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:38px;border-bottom:20px solid"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+38 1:0+20 | z 1:20+10"},
    {"empty then 110",
     R"(<div id=e></div><div id=a class=m style="height:110px;"></div><div id=z class=m style="height:10px;"></div>)",
     "e 0:0+0 | a 0:0+110 | z 1:0+10"},
    {"d > empty then 110, at 50",
     R"(<div id=s class=m style="height:50px;"></div><div id=d><div id=e></div><div id=a class=m style="height:110px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+50 | d 0:50+50 1:0+110 | e 0:50+0 | a 1:0+110 | z 2:0+10"},
    {"border-top 20 at 90, height 50",
     R"(<div id=s class=m style="height:90px;"></div><div id=d style="border-top:20px solid;height:50px"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+90 | d 1:0+70 | z 1:70+10"},
    {"border-top 120 height 30",
     R"(<div id=d style="border-top:120px solid;height:30px"></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+120 1:0+30 | z 1:30+10"},
    {"border-top 120 kid 30",
     R"(<div id=d style="border-top:120px solid"><div id=a class=m style="height:30px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+120 1:0+30 | a 1:0+30 | z 1:30+10"},
    {"border-top 10 at exact 90, kid 30",
     R"(<div id=s class=m style="height:90px;"></div><div id=d style="border-top:10px solid"><div id=a class=m style="height:30px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+90 | d 1:0+40 | a 1:10+30 | z 1:40+10"},
    {"nested ended boxes",
     R"(<div id=c style="height:40px"><div id=d style="height:20px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div><div id=e class=m style="height:60px;"></div></div><div id=f class=m style="height:70px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "c 0:0+40 1:0+0 2:0+0 | d 0:0+20 1:0+0 2:0+0 | a 0:0+60 | b 1:0+60 | e 2:0+60 | f 0:20+70 | z 0:40+10"},
    {"two overflowing boxes side by side in flow",
     R"(<div id=c style="height:20px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=d style="height:20px"><div id=e class=m style="height:70px;"></div><div id=f class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "c 0:0+20 1:0+0 | a 0:0+60 | b 1:0+60 | d 0:20+20 1:0+0 | e 0:20+70 | f 1:0+60 | z 0:40+10"},
    {"overflow past the end, all fits before",
     R"(<div id=s class=m style="height:90px;"></div><div id=c style="height:10px"><div id=a class=m style="height:10px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+90 | c 0:90+10 1:0+0 | a 0:90+10 | b 1:0+60 | z 1:0+10"},
    {"overflow kid not fitting beside the end",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | a 0:80+60 | z 0:90+10"},
    {"height 0 with kid not fitting",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:0"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+0 | a 0:80+60 | z 0:80+10"},
    {"height 10, kid not first",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=y class=m style="height:5px;"></div><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | y 0:80+5 | a 1:0+60 | z 0:90+10"},
    {"margin-bottom in flow-root over the end",
     R"(<div id=d style="display:flow-root"><div id=a class=m style="height:80px;margin-bottom:50px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 | a 0:0+80 | z 1:0+10"},
    {"min-height 60 at 60, kid 10",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="min-height:60px"><div id=a class=m style="height:10px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+40 1:0+20 | a 0:60+10 | z 1:20+10"},
    {"forced after border in d first kid alone",
     R"(<div id=d style="border-top:10px solid"><div id=a class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+30 | a 0:10+20 | z 0:30+10"},
    {"height 10 > plain > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e><div id=a class=m style="height:60px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | e 0:80+60 | a 0:80+60 | z 0:90+10"},
    {"height 10 > plain > plain > 60, then more",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e><div id=f><div id=a class=m style="height:60px;"></div></div><div id=b class=m style="height:10px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | e 0:80+60 1:0+10 | f 0:80+60 | a 0:80+60 | b 1:0+10 | z 0:90+10"},
    {"height 10 > plain with border > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e style="border-top:5px solid"><div id=a class=m style="height:60px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | e 0:80+65 | a 0:85+60 | z 0:90+10"},
    {"height 10 at 80 with border 5, kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px;border-top:5px solid"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+15 | a 0:85+60 | z 1:0+10"},
    {"height 10 at 80, kid with margin 10",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px;border-top:5px solid"><div id=a class=m style="height:60px;margin-top:10px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+15 | a 0:95+60 | z 1:0+10"},
    {"max-height 10 at 80, kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="max-height:10px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | a 0:80+60 | z 0:90+10"},
    {"height 10 at 80 > height 5 > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e style="height:5px"><div id=a class=m style="height:60px;"></div></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | e 0:80+5 | a 0:80+60 | b 1:0+60 | z 0:90+10"},
    {"height 30 at 80 (breaks), kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:30px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 1:0+30 | a 1:0+60 | z 1:30+10"},
    {"height 20 at 80 (fits exactly), kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:20px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+20 | a 0:80+60 | z 1:0+10"},
    {"plain > height 10 > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=e><div id=c style="height:10px"><div id=a class=m style="height:60px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | e 0:80+10 | c 0:80+10 | a 0:80+60 | z 0:90+10"},
    {"height 10 at 80, kid 120",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=a class=m style="height:120px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | a 0:80+120 | z 0:90+10"},
    {"d holds 130 then more",
     R"(<div id=d><div id=a class=m style="height:130px;"></div><div id=b class=m style="height:20px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+20 | a 0:0+130 | b 1:0+20 | z 1:20+10"},
    {"d height 200 holds 130 then more",
     R"(<div id=d style="height:200px"><div id=a class=m style="height:130px;"></div><div id=b class=m style="height:20px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+70 | a 0:0+130 | b 1:0+20 | z 1:70+10"},
    {"d height 200 holds 130 alone",
     R"(<div id=d style="height:200px"><div id=a class=m style="height:130px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+70 | a 0:0+130 | z 1:70+10"},
    {"d with border-bottom 20 holds 130",
     R"(<div id=d style="border-bottom:20px solid"><div id=a class=m style="height:130px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+20 | a 0:0+130 | z 1:20+10"},
    {"d height 130 border-bottom 20 holds 130",
     R"(<div id=d style="border-bottom:20px solid;height:130px"><div id=a class=m style="height:130px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+20 | a 0:0+130 | z 1:20+10"},
    {"d plain, margin 25, full column",
     R"(<div id=d><div id=a class=m style="height:100px;margin-top:25px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:25+75 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"min-height 200, forced",
     R"(<div id=d style="min-height:200px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+100 | a 0:0+20 | b 1:0+20 | z 2:0+10"},
    {"max-height 150, forced twice",
     R"(<div id=d style="max-height:150px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div><div id=c class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+50 2:0+0 | a 0:0+20 | b 1:0+20 | c 2:0+20 | z 1:50+10"},
    {"border both, auto, 60 60",
     R"(<div id=d style="border:10px solid"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+70 | a 0:10+60 | b 1:0+60 | z 1:70+10"},
    {"height 120 border 10 border-box, 60 60",
     R"(<div id=d style="border:10px solid;height:120px;box-sizing:border-box"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+20 | a 0:10+60 | b 1:0+60 | z 1:20+10"},
    {"empty height 60 in height 10 at 80",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e style="height:60px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | e 0:80+20 1:0+40 | z 0:90+10"},
    {"forced, d ends exactly",
     R"(<div id=d><div id=a class=m style="height:100px;"></div></div><div id=b class=m style="height:20px;break-before:column;"></div>)",
     "d 0:0+100 | a 0:0+100 | b 1:0+20"},
};

// Avoided breaks, as Chromium lays them out. It alone goes back between two boxes where the break after them is avoided, which
// is the text (CSS Fragmentation 3, 4.4: rule 1 is dropped only where there are not enough break points without it).
const Probe kAvoided[] = {
    {"before",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div>)",
     "a 0:0+40 | b 1:0+40 | c 1:40+40"},
    {"after",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;break-after:avoid;"></div><div id=c class=m style="height:40px;"></div>)",
     "a 0:0+40 | b 1:0+40 | c 1:40+40"},
    {"before all",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;break-before:avoid;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div>)",
     "a 0:0+40 | b 0:40+40 | c 1:0+40"},
    {"before two of three",
     R"(<div id=a class=m style="height:30px;"></div><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;break-before:avoid;"></div><div id=d class=m style="height:30px;break-before:avoid;"></div>)",
     "a 0:0+30 | b 1:0+30 | c 1:30+30 | d 1:60+30"},
    {"first child before",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=p><div id=c class=m style="height:40px;break-before:avoid;"></div><div id=d class=m style="height:20px;"></div></div>)",
     "a 0:0+40 | b 1:0+40 | p 1:40+60 | c 1:40+40 | d 1:80+20"},
    {"last child after",
     R"(<div id=a class=m style="height:40px;"></div><div id=p><div id=b class=m style="height:40px;break-after:avoid;"></div></div><div id=c class=m style="height:40px;"></div>)",
     "a 0:0+40 | p 1:0+40 | b 1:0+40 | c 1:40+40"},
    {"best inside earlier box",
     R"(<div id=p><div id=a class=m style="height:30px;"></div><div id=b class=m style="height:30px;"></div></div><div id=c class=m style="height:30px;break-before:avoid;"></div><div id=d class=m style="height:30px;break-before:avoid;"></div>)",
     "p 0:0+100 1:0+30 | a 0:0+30 | b 1:0+30 | c 1:30+30 | d 1:60+30"},
    {"best inside, border end",
     R"(<div id=p style="border-bottom:5px solid"><div id=a class=m style="height:30px;"></div><div id=b class=m style="height:30px;"></div></div><div id=c class=m style="height:30px;break-before:avoid;"></div><div id=d class=m style="height:30px;break-before:avoid;"></div>)",
     "p 0:0+100 1:0+35 | a 0:0+30 | b 1:0+30 | c 1:35+30 | d 1:65+30"},
    {"inside",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div>)",
     "a 0:0+40 | p 1:0+80 | b 1:0+40 | c 1:40+40"},
    {"inside at start",
     R"(<div id=p style="break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div>)",
     "p 0:0+100 1:0+40 | b 0:0+40 | c 0:40+40 | e 1:0+40"},
    {"inside tall after",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div>)",
     "a 0:0+40 | p 1:0+100 2:0+40 | b 1:0+40 | c 1:40+40 | e 2:0+40"},
    {"inside tall after, before avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="break-inside:avoid;break-before:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div>)",
     "a 0:0+40 | p 0:40+60 1:0+80 | b 0:40+40 | c 1:0+40 | e 1:40+40"},
    {"inside then before avoid",
     R"(<div id=p style="break-inside:avoid;"><div id=a class=m style="height:50px;"></div><div id=b class=m style="height:50px;"></div></div><div id=c class=m style="height:100px;break-before:avoid;"></div>)",
     "p 0:0+100 | a 0:0+50 | b 0:50+50 | c 1:0+100"},
    {"inside short then before avoid",
     R"(<div id=z class=m style="height:20px;"></div><div id=p style="break-inside:avoid;"><div id=a class=m style="height:30px;"></div><div id=b class=m style="height:30px;"></div></div><div id=c class=m style="height:40px;break-before:avoid;"></div>)",
     "z 0:0+20 | p 1:0+60 | a 1:0+30 | b 1:30+30 | c 1:60+40"},
    {"inside nested",
     R"(<div id=a class=m style="height:40px;"></div><div id=p><div id=q style="break-inside:avoid;"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div></div><div id=e class=m style="height:30px;"></div></div>)",
     "a 0:0+40 | p 0:40+60 1:0+30 | q 0:40+60 | b 0:40+30 | c 0:70+30 | e 1:0+30"},
    {"inside, auto inside it",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="break-inside:avoid;"><div id=q><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div></div></div>)",
     "a 0:0+40 | p 0:40+60 | q 0:40+60 | b 0:40+30 | c 0:70+30"},
    {"leaf inside",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:80px;break-inside:avoid;"></div>)",
     "a 0:0+40 | p 1:0+80"},
    {"leaf inside tall",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:180px;break-inside:avoid;"></div>)",
     "a 0:0+40 | p 1:0+100 2:0+80"},
    {"leaf inside tall before avoid",
     R"(<div id=z class=m style="height:20px;"></div><div id=a class=m style="height:20px;"></div><div id=p style="height:180px;break-inside:avoid;break-before:avoid;"></div>)",
     "z 0:0+20 | a 1:0+20 | p 1:20+80 2:0+100"},
    {"leaf tall before avoid",
     R"(<div id=z class=m style="height:20px;"></div><div id=a class=m style="height:20px;"></div><div id=p style="height:180px;break-before:avoid;"></div>)",
     "z 0:0+20 | a 0:20+20 | p 0:40+60 1:0+100 2:0+20"},
    {"monolith before avoid",
     R"(<div id=z class=m style="height:20px;"></div><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:80px;break-before:avoid;"></div>)",
     "z 0:0+20 | a 1:0+20 | b 1:20+80"},
    {"monolith tall before avoid",
     R"(<div id=z class=m style="height:20px;"></div><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:150px;break-before:avoid;"></div>)",
     "z 0:0+20 | a 1:0+20 | b 2:0+150"},
    {"monolith before avoid only",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:90px;break-before:avoid;"></div><div id=c class=m style="height:10px;"></div>)",
     "a 0:0+20 | b 1:0+90 | c 1:90+10"},
    {"avoid-column",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;break-before:avoid-column"></div>)",
     "a 0:0+40 | b 1:0+40 | c 1:40+40"},
    {"avoid-page",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;break-before:avoid-page"></div>)",
     "a 0:0+40 | b 0:40+40 | c 1:0+40"},
    {"inside avoid-column",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="break-inside:avoid-column"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div>)",
     "a 0:0+40 | p 1:0+80 | b 1:0+40 | c 1:40+40"},
    {"inside avoid-page",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="break-inside:avoid-page"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div>)",
     "a 0:0+40 | p 0:40+60 1:0+40 | b 0:40+40 | c 1:0+40"},
    {"inside + forced",
     R"(<div id=a class=m style="height:10px;"></div><div id=p style="break-inside:avoid;"><div id=b class=m style="height:10px;"></div><div id=c class=m style="height:10px;break-before:column"></div><div id=e class=m style="height:10px;"></div></div>)",
     "a 0:0+10 | p 0:10+90 1:0+20 | b 0:10+10 | c 1:0+10 | e 1:10+10"},
    {"forced earlier then avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:10px;break-after:column"></div><div id=c class=m style="height:60px;"></div><div id=e class=m style="height:60px;break-before:avoid;"></div>)",
     "a 0:0+40 | b 0:40+10 | c 1:0+60 | e 2:0+60"},
    {"end border back",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+35 | b 0:40+30 | c 1:0+30 | e 1:35+10"},
    {"end border back, inside avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid;break-inside:avoid;"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 1:0+65 | b 1:0+30 | c 1:30+30 | e 1:65+10"},
    {"end border, one child",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=b class=m style="height:60px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 1:0+65 | b 1:0+60 | e 1:65+10"},
    {"end border, one child before avoid",
     R"(<div id=z class=m style="height:10px;"></div><div id=a class=m style="height:30px;"></div><div id=p style="border-bottom:5px solid;break-before:avoid;"><div id=b class=m style="height:60px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "z 0:0+10 | a 1:0+30 | p 1:30+65 | b 1:30+60 | e 2:0+10"},
    {"end border, at start one child",
     R"(<div id=p style="border-bottom:5px solid"><div id=b class=m style="height:100px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "p 0:0+100 1:0+5 | b 0:0+100 | e 1:5+10"},
    {"end border, at start two avoid",
     R"(<div id=p style="border-bottom:5px solid"><div id=b class=m style="height:50px;"></div><div id=c class=m style="height:50px;break-before:avoid;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "p 0:0+100 1:0+55 | b 0:0+50 | c 1:0+50 | e 1:55+10"},
    {"end border, gap by height",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:60px;border-bottom:5px solid"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:20px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+5 | b 0:40+30 | c 0:70+20 | e 1:5+10"},
    {"end border, gap, inside avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:60px;border-bottom:5px solid;break-inside:avoid;"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:20px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 1:0+65 | b 1:0+30 | c 1:30+20 | e 1:65+10"},
    {"end border, leaf in block",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=c class=m style="height:10px;"></div><div id=b style="height:50px"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+55 | c 0:40+10 | b 1:0+50 | e 1:55+10"},
    {"end border, nested",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=q><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+35 | q 0:40+60 1:0+30 | b 0:40+30 | c 1:0+30 | e 1:35+10"},
    {"end border, zero high last",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div><div id=g class=m style="height:0px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+5 | b 0:40+30 | c 0:70+30 | g 1:0+0 | e 1:5+10"},
    {"ended inside avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:50px;break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:60px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 1:0+50 | b 1:0+40 | c 1:40+60 | e 1:50+10"},
    {"ended leafs avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:50px"><div id=b style="height:120px;break-inside:avoid;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 1:0+50 2:0+0 | b 1:0+100 2:0+20 | e 1:50+10"},
    {"ended then before avoid",
     R"(<div id=a class=m style="height:20px;"></div><div id=p style="height:50px"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:60px;"></div></div><div id=e class=m style="height:20px;"></div><div id=f class=m style="height:30px;break-before:avoid;"></div>)",
     "a 0:0+20 | p 0:20+50 1:0+0 | b 0:20+40 | c 1:0+60 | e 1:0+20 | f 1:20+30"},
    {"neg margin",
     R"(<div id=a class=m style="height:60px;"></div><div id=b class=m style="height:30px;margin-top:-20px"></div><div id=c class=m style="height:40px;break-before:avoid;"></div>)",
     "a 0:0+60 | b 1:0+30 | c 1:30+40"},
    {"start border avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=p style="border-top:5px solid"><div id=c class=m style="height:40px;break-before:avoid;"></div></div>)",
     "a 0:0+40 | b 1:0+40 | p 1:40+45 | c 1:45+40"},
    {"start border child no room before avoid",
     R"(<div id=z class=m style="height:20px;"></div><div id=a class=m style="height:20px;"></div><div id=p style="border-top:5px solid;break-before:avoid;"><div id=c class=m style="height:60px;"></div></div>)",
     "z 0:0+20 | a 1:0+20 | p 1:20+65 | c 1:25+60"},
    {"three levels",
     R"(<div id=p><div id=q><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;"></div></div><div id=r style="break-before:avoid;"><div id=c class=m style="height:20px;break-before:avoid;"></div><div id=e class=m style="height:20px;break-before:avoid;"></div></div></div><div id=s style="break-before:avoid;"><div id=f class=m style="height:30px;break-before:avoid;"></div></div>)",
     "p 0:0+100 1:0+60 | q 0:0+100 1:0+20 | a 0:0+20 | b 1:0+20 | r 1:20+40 | c 1:20+20 | e 1:40+20 | s 1:60+30 | f 1:60+30"},
    {"second column inside",
     R"(<div id=z class=m style="height:90px;"></div><div id=p><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:50px;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div><div id=e class=m style="height:20px;"></div></div>)",
     "z 0:0+90 | p 1:0+100 2:0+100 3:0+20 | a 1:0+40 | b 2:0+50 | c 2:50+40 | e 3:0+20"},
    {"leaf passed",
     R"(<div id=p style="height:60px"></div><div id=c class=m style="height:60px;break-before:avoid;"></div>)",
     "p 0:0+60 | c 1:0+60"},
    {"gap passed",
     R"(<div id=z class=m style="height:10px;"></div><div id=p style="height:60px"><div id=a class=m style="height:30px;"></div></div><div id=c class=m style="height:60px;break-before:avoid;"></div>)",
     "z 0:0+10 | p 1:0+60 | a 1:0+30 | c 2:0+60"},
    {"two leaves passed",
     R"(<div id=z class=m style="height:10px;"></div><div id=p><div id=q style="height:20px"></div><div id=r style="height:20px"></div></div><div id=c class=m style="height:60px;break-before:avoid;"></div>)",
     "z 0:0+10 | p 0:10+90 1:0+20 | q 0:10+20 | r 1:0+20 | c 1:20+60"},
    {"empty first, inside avoid tall",
     R"(<div id=g></div><div id=p style="height:180px;break-inside:avoid;"></div>)",
     "g 0:0+0 | p 0:0+100 1:0+80"},
    {"empty first, margin, inside avoid tall",
     R"(<div id=g></div><div id=p style="height:180px;margin-top:10px;break-inside:avoid;"></div>)",
     "g 0:0+0 | p 1:0+100 2:0+80"},
    {"after a in w, empty first, mt, avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=w><div id=g></div><div id=p style="margin-top:5px;break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div></div>)",
     "a 0:0+40 | w 0:45+55 1:0+80 | g 0:45+0 | p 1:0+80 | b 1:0+40 | c 1:40+40"},
    {"w unsettled margins",
     R"(<div id=a class=m style="height:30px;"></div><div id=w style="margin-top:5px"><div id=g></div><div id=b class=m style="height:40px;margin-top:10px"></div><div id=c class=m style="height:40px;break-before:avoid;"></div></div>)",
     "a 0:0+30 | w 0:40+60 1:0+80 | g 0:40+0 | b 1:0+40 | c 1:40+40"},
    {"neg at start, avoid tall",
     R"(<div id=a class=m style="height:20px;"></div><div id=p style="height:180px;margin-top:-20px;break-inside:avoid;"></div>)",
     "a 0:0+20 | p 0:0+100 1:0+80"},
    {"ended avoid, later room",
     R"(<div id=a class=m style="height:20px;"></div><div id=p style="height:30px;break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:60px;"></div></div><div id=e class=m style="height:10px;"></div><div id=f class=m style="height:60px;"></div>)",
     "a 0:0+20 | p 1:0+30 | b 1:0+40 | c 1:40+60 | e 1:30+10 | f 1:40+60"},
    {"ended avoid at start then avoid",
     R"(<div id=p style="height:50px;break-inside:avoid;"><div id=b class=m style="height:60px;"></div><div id=c class=m style="height:60px;"></div></div><div id=e class=m style="height:10px;"></div><div id=f class=m style="height:60px;break-before:avoid;"></div>)",
     "p 0:0+50 1:0+0 | b 0:0+60 | c 1:0+60 | e 1:0+10 | f 1:10+60"},
    {"ended perfect, last resort end",
     R"(<div id=w style="border-bottom:5px solid"><div id=p style="height:50px"><div id=b class=m style="height:60px;"></div><div id=c class=m style="height:60px;"></div></div><div id=e class=m style="height:50px;"></div></div>)",
     "w 0:0+100 1:0+5 | p 0:0+50 1:0+0 | b 0:0+60 | c 1:0+60 | e 0:50+50"},
    {"avoid w, ended child",
     R"(<div id=a class=m style="height:20px;"></div><div id=w style="break-inside:avoid;"><div id=p style="height:30px"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:60px;"></div></div><div id=e class=m style="height:10px;"></div></div><div id=f class=m style="height:10px;"></div>)",
     "a 0:0+20 | w 1:0+40 | p 1:0+30 | b 1:0+40 | c 1:40+60 | e 1:30+10 | f 1:40+10"},
    {"resumed ended, before avoid",
     R"(<div id=p style="height:50px"><div id=b class=m style="height:60px;"></div><div id=c class=m style="height:60px;"></div><div id=g class=m style="height:30px;"></div><div id=h class=m style="height:30px;break-before:avoid;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "p 0:0+50 1:0+0 2:0+0 | b 0:0+60 | c 1:0+60 | g 2:0+30 | h 2:30+30 | e 0:50+10"},
    {"avoid nested two tall",
     R"(<div id=a class=m style="height:20px;"></div><div id=p style="break-inside:avoid;"><div id=b class=m style="height:50px;"></div><div id=q style="break-inside:avoid;"><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div></div>)",
     "a 0:0+20 | p 1:0+100 2:0+80 | b 1:0+50 | q 2:0+80 | c 2:0+40 | e 2:40+40"},
    {"avoid between in avoid",
     R"(<div id=p style="break-inside:avoid;"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div></div>)",
     "p 0:0+100 1:0+80 | a 0:0+40 | b 1:0+40 | c 1:40+40"},
    {"avoid p tall, last avoid c",
     R"(<div id=z class=m style="height:10px;"></div><div id=p style="break-inside:avoid;"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div></div>)",
     "z 0:0+10 | p 1:0+100 2:0+80 | a 1:0+40 | b 2:0+40 | c 2:40+40"},
    {"forced in avoid, before avoid",
     R"(<div id=z class=m style="height:30px;"></div><div id=y class=m style="height:30px;"></div><div id=p style="break-inside:avoid;break-before:avoid;"><div id=a class=m style="height:30px;"></div><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:10px;break-before:column"></div></div>)",
     "z 0:0+30 | y 1:0+30 | p 1:30+70 2:0+10 | a 1:30+30 | b 1:60+30 | c 2:0+10"},
    {"min-height gap avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="min-height:70px;break-inside:avoid;"><div id=b class=m style="height:30px;"></div></div>)",
     "a 0:0+40 | p 1:0+70 | b 1:0+30"},
    {"max-height avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="max-height:60px;break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 1:0+60 | b 1:0+40 | c 1:40+40 | e 1:60+10"},
    {"padding end gap mb",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="padding-bottom:5px"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:20px;margin-bottom:10px"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+35 | b 0:40+30 | c 1:0+20 | e 1:35+10"},
    {"2 border levels inner no room",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=q style="border-bottom:3px solid"><div id=b class=m style="height:20px;"></div><div id=c class=m style="height:39px;"></div></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+47 | q 0:40+60 1:0+42 | b 0:40+20 | c 1:0+39 | e 1:47+10"},
    {"end border, before last avoid",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=b class=m style="height:20px;"></div><div id=c class=m style="height:20px;"></div><div id=g class=m style="height:20px;break-before:avoid;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+45 | b 0:40+20 | c 1:0+20 | g 1:20+20 | e 1:45+10"},
    {"end border, ended child",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="border-bottom:5px solid"><div id=b class=m style="height:20px;"></div><div id=q style="height:40px"><div id=c class=m style="height:80px;"></div></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+45 | b 0:40+20 | q 1:0+40 | c 1:0+80 | e 1:45+10"},
    {"end border, resumed",
     R"(<div id=z class=m style="height:100px;"></div><div id=w style="border-bottom:5px solid"><div id=a class=m style="height:100px;"></div><div id=b class=m style="height:60px;"></div><div id=c class=m style="height:40px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "z 0:0+100 | w 1:0+100 2:0+100 3:0+45 | a 1:0+100 | b 2:0+60 | c 3:0+40 | e 3:45+10"},
    {"height, end border",
     R"(<div id=a class=m style="height:40px;"></div><div id=p style="height:60px;border-bottom:5px solid"><div id=b class=m style="height:30px;"></div><div id=c class=m style="height:30px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "a 0:0+40 | p 0:40+60 1:0+5 | b 0:40+30 | c 1:0+30 | e 1:5+10"},
    {"before p / inside+before c",
     R"(<div id=a class=m style="height:20px;"></div><div id=p style="break-inside:avoid;break-before:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:50px;break-before:avoid;"></div></div>)",
     "a 0:0+20 | p 0:20+80 1:0+50 | b 0:20+40 | c 1:0+50"},
    {"inside+inside+before / inside+inside",
     R"(<div id=w style="break-inside:avoid;"><div id=p style="break-inside:avoid;"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:50px;break-before:avoid;"></div></div></div>)",
     "w 0:0+100 1:0+90 | p 0:0+100 1:0+90 | a 0:0+20 | b 1:0+40 | c 1:40+50"},
    {"inside+inside+inside first / inside+before q",
     R"(<div id=w style="break-inside:avoid;"><div id=a class=m style="height:20px;"></div><div id=p style="break-inside:avoid;break-before:avoid;"><div id=q style="break-inside:avoid;"><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:50px;"></div></div></div></div>)",
     "w 0:0+100 1:0+50 | a 0:0+20 | p 0:20+80 1:0+50 | q 0:20+80 1:0+50 | b 0:20+40 | c 1:0+50"},
    {"inside+before inside / before later",
     R"(<div id=p style="break-inside:avoid;"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:30px;break-before:avoid;"></div></div><div id=c class=m style="height:60px;break-before:avoid;"></div>)",
     "p 0:0+50 | a 0:0+20 | b 0:20+30 | c 1:0+60"},
    {"inside / before+first inside+before",
     R"(<div id=p style="break-inside:avoid;"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:30px;"></div></div><div id=q style="break-inside:avoid;break-before:avoid;"><div id=c class=m style="height:60px;"></div><div id=e class=m style="height:40px;break-before:avoid;"></div></div>)",
     "p 0:0+50 | a 0:0+20 | b 0:20+30 | q 1:0+100 | c 1:0+60 | e 1:60+40"},
    {"last resort inside / before",
     R"(<div id=a class=m style="height:20px;"></div><div id=p style="border-bottom:5px solid;break-inside:avoid;break-before:avoid;"><div id=b class=m style="height:80px;"></div></div>)",
     "a 0:0+20 | p 1:0+85 | b 1:0+80"},
    {"last resort at start inside, inside+inside+before",
     R"(<div id=w style="break-inside:avoid;"><div id=p style="border-bottom:5px solid;break-inside:avoid;"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:80px;break-before:avoid;"></div></div></div>)",
     "w 0:0+100 1:0+85 | p 0:0+100 1:0+85 | a 0:0+20 | b 1:0+80"},
    {"zero avoid at end",
     R"(<div id=a class=m style="height:100px;"></div><div id=b class=m style="height:0px;break-before:avoid;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div>)",
     "a 0:0+100 | b 0:100+0 | c 1:0+40"},
    {"zero at end then avoid",
     R"(<div id=y class=m style="height:50px;"></div><div id=a class=m style="height:50px;"></div><div id=b class=m style="height:0px;"></div><div id=c class=m style="height:40px;break-before:avoid;"></div>)",
     "y 0:0+50 | a 0:50+50 | b 1:0+0 | c 1:0+40"},
    {"held overflow avoid",
     R"(<div id=y class=m style="height:20px;"></div><div id=a class=m style="height:20px;"></div><div id=p style="height:30px;break-before:avoid;"><div id=b class=m style="height:80px;"></div></div><div id=e class=m style="height:10px;"></div>)",
     "y 0:0+20 | a 0:20+20 | p 0:40+30 | b 0:40+80 | e 0:70+10"},
    {"monolith tall, end border",
     R"(<div id=p style="border-bottom:5px solid"><div id=a class=m style="height:150px;"></div></div><div id=b class=m style="height:10px;"></div>)",
     "p 0:0+150 1:0+5 | a 0:0+150 | b 1:5+10"},
    {"monolith tall second, avoid",
     R"(<div id=p style="break-inside:avoid;"><div id=a class=m style="height:50px;"></div><div id=b class=m style="height:150px;break-before:avoid;"></div></div><div id=c class=m style="height:10px;"></div>)",
     "p 0:0+100 1:0+150 | a 0:0+50 | b 1:0+150 | c 2:0+10"},
};

void compare(const Probe & k, int32_t high = 100) {
  Flow f(k.body);
  ASSERT_NE(f.root, nullptr) << k.name;
  Rooms in;
  in.high = [high](size_t) { return high * 64; };
  Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
  EXPECT_EQ(shown(f, b, k.want), k.want) << k.name << "\n  " << k.body;
  EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
}

TEST(FragmentBreak, TheBestBreakIsTaken) {
  for (const Probe & k : kAvoided) {
    compare(k);
  }
}

// Where the box's end edges have no room, and the one break in it is avoided, the break before the box is better by the text,
// and Firefox takes that; Chromium takes the avoided one.
TEST(FragmentBreak, AnAvoidedBreakIsNoBetterForTheEndEdgesAfterIt) {
  compare({"end border, one avoided break inside",
      R"(<div id=a class=m style="height:40px"></div><div id=p style="border-bottom:5px solid"><div id=b class=m
      style="height:30px"></div><div id=c class=m style="height:30px;break-before:avoid"></div></div><div id=e class=m
      style="height:10px"></div>)", "a 0:0+40 | p 1:0+65 | b 1:0+30 | c 1:30+30 | e 1:65+10"});
}

// "When a box breaks, its content box extends to fill any remaining fragmentainer extent" (CSS Fragmentation 3, 5.1), also where
// only its end edges go on: Chromium ends it with its content, and Firefox does not break it.
TEST(FragmentBreak, ABoxThatBreaksBeforeItsEndEdgesFillsTheFragmentainer) {
  compare({"end border on its own", R"(<div id=d style="padding-bottom:170px"><div id=a class=m style="height:50px;"></div></div><div id=z class=m style="height:10px;"></div>)",
      "d 0:0+100 1:0+170 | a 0:0+50 | z 2:0+10"});
  compare({"as far as its max-height lets it", R"(<div id=d style="padding-bottom:70px;max-height:60px"><div id=a class=m style="height:50px;"></div></div><div id=z class=m style="height:10px;"></div>)",
      "d 0:0+60 1:0+70 | a 0:0+50 | z 1:70+10"});
}

// Whether a break has something to give depends on what is in the flow it is in.
// A paragraph's breaks are weighed with those around it; rows of Chromium's, and Firefox's where it goes back at all.
TEST(FragmentBreak, GoesBackAmongLines) {
  const Probe rows[] = {
      {"end edges after lines",
      R"(<div id=s class=m style="height:20px"></div><div id=a style="orphans:1;widows:1;border-bottom:15px
      solid">x<br>x<br>x<br>x</div>)",
          "s 0:0+20 | a 0:20+80 1:0+35"},
      {"two lines at least on each side",
      R"(<div id=s class=m style="height:20px"></div><div id=a style="orphans:2;widows:2;border-bottom:15px
      solid">x<br>x<br>x<br>x</div>)",
          "s 0:0+20 | a 0:20+80 1:0+55"},
      {"an avoided break after the lines",
      R"(<div id=s class=m style="height:20px"></div><div id=a style="orphans:1;widows:1">x<br>x</div><div id=z class=m
      style="height:50px;break-before:avoid"></div>)",
          "s 0:0+20 | a 0:20+80 1:0+20 | z 1:20+50"},
      {"before them, where they stay together",
      R"(<div id=s class=m style="height:20px"></div><div id=a style="orphans:2;widows:2">x<br>x</div><div id=z class=m
      style="height:50px;break-before:avoid"></div>)",
          "s 0:0+20 | a 1:0+40 | z 1:40+50"},
      {"end edges after lines that go on",
      R"(<div id=a style="orphans:1;widows:1;border-bottom:15px solid">x<br>x<br>x<br>x<br>x<br>x<br>x<br>x<br>x<br>x</div>)",
          "a 0:0+100 1:0+100 2:0+35"},
      {"an avoided break after lines that go on",
      R"(<div id=a style="orphans:1;widows:1">x<br>x<br>x<br>x<br>x<br>x<br>x<br>x<br>x</div><div id=z class=m
      style="height:50px;break-before:avoid"></div>)",
          "a 0:0+100 1:0+80 | z 2:0+50"},
      {"lines that are not to be divided",
      R"(<div id=s class=m style="height:20px"></div><div id=a style="orphans:1;widows:1;border-bottom:15px
      solid;break-inside:avoid">x<br>x<br>x<br>x</div>)",
          "s 0:0+20 | a 1:0+95"},
      {"the end edges of the box around them",
      R"(<div id=p style="border-bottom:15px solid"><div id=a style="orphans:2;widows:2">x<br>x<br>x<br>x<br>x</div></div>)",
          "p 0:0+100 1:0+55 | a 0:0+100 1:0+40"},
      {"a gap after them",
      R"(<div id=a style="orphans:1;widows:1;border-bottom:15px solid;height:90px">x<br>x<br>x<br>x</div>)",
          "a 0:0+90 1:0+15"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// An initial letter is not divided (css-inline-3, 7.9.2), also where it is longer than its lines are: it goes on whole, and overflows only
// where a fragmentainer begins with it. (Chromium lets it overflow anywhere; Firefox has none.)
TEST(FragmentBreak, AnInitialLetterIsWhole) {
  const Probe rows[] = {
      {"it moves with its one line", "<div id=z class=m style=\"height:50px\"></div><div id=a>x</div><div id=b class=m style=\"height:10px\"></div>",
          "z 0:0+50 | a 1:0+20 1:0+70 | b 1:20+10"},
      {"it has room", "<div id=z class=m style=\"height:30px\"></div><div id=a>x</div><div id=b class=m style=\"height:10px\"></div>",
          "z 0:0+30 | a 0:30+20 0:30+70 | b 0:50+10"},
      {"the first box around it moves", "<div id=z class=m style=\"height:50px\"></div><div id=p><div id=a>x</div></div>",
          "z 0:0+50 | p 1:0+20 | a 1:0+20 1:0+70"},
  };
  for (const Probe & k : rows) {
    Flow f(k.body, "#a::first-letter{initial-letter:3}");
    const Broken b = lay(f, high_of(100 * 64));
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    EXPECT_EQ(shown(f, b, k.want), k.want) << k.name;
    EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
  }
  // At the start of one too short for it, it stays, and what follows breaks by its own rules.
  Flow f("<div id=a>x</div><div id=b class=m style=\"height:30px\"></div>", "#a::first-letter{initial-letter:3}");
  const Broken b = lay(f, high_of(40 * 64));
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_TRUE(b.refused.empty()) << b.refused[0];
  EXPECT_EQ(shown(f, b, "a | b"), "a 0:0+20 0:0+70 | b 1:0+30");
}

// What no break may divide is sliced where it is taller than its page, as both browsers do on pages and neither in columns: it is
// whole in each of them, as much higher as was shown before. Chromium's boxes of 400x600 pages, cut there at the pages' ends.
TEST(FragmentBreak, WhatIsTallerThanItsPageIsSliced) {
  const Probe rows[] = {
      {"one that starts a page of its own",
      R"(<div id=a style="height:100px"></div><div id=b style="contain:size;height:1500px"></div><div id=e style="height:50px"></div>)",
          "a 0:0+100 | b 1:0+1500 2:-600+1500 3:-1200+1500 | e 3:300+50"},
      {"one that is the first",
      R"(<div id=b style="contain:size;height:1500px"></div><div id=e style="height:50px"></div>)",
          "b 0:0+1500 1:-600+1500 2:-1200+1500 | e 2:300+50"},
      {"the next one does not start beside the slice where it has no room",
      R"(<div id=b style="contain:size;height:1500px"></div><div id=c style="contain:size;height:500px"></div><div id=e
      style="height:50px"></div>)",
          "b 0:0+1500 1:-600+1500 2:-1200+1500 | c 3:0+500 | e 3:500+50"},
      {"in a box of a given height",
      R"(<div id=a style="height:100px"></div><div id=p style="height:30px"><div id=b style="contain:size;height:700px"></div></div><div
      id=e style="height:50px"></div>)",
          "a 0:0+100 | p 0:100+30 1:0+0 | b 0:100+700 1:-500+700 | e 0:130+50"},
      {"in a box with borders",
      R"(<div id=a style="height:100px"></div><div id=p style="border:20px solid"><div id=b
      style="contain:size;height:1500px"></div></div><div id=e style="height:50px"></div>)",
          "a 0:0+100 | p 1:0+600 2:0+600 3:0+600 4:0+320 | b 2:0+1500 3:-600+1500 4:-1200+1500 | e 4:320+50"},
      // Cloned edges are not repeated at a break that the slice goes through: css-page/monolithic-overflow-031.
      {"in a box with cloned borders",
      R"(<div id=a style="height:100px"></div><div id=p style="border:20px solid;box-decoration-break:clone"><div id=b
      style="contain:size;height:1500px"></div></div><div id=e style="height:50px"></div>)",
          "a 0:0+100 | p 1:0+600 2:0+600 3:0+340 | b 1:20+1500 2:-580+1500 3:-1180+1500 | e 3:340+50"},
      // Where the slice ends in a box whose edges are cloned, the box ends and begins again below it, in two fragments on one
      // page: css-page/monolithic-overflow-032.
      {"and what follows it in a box with cloned borders",
      R"(<div id=p style="border:solid;border-width:20px 0;box-decoration-break:clone"><div id=b
      style="contain:size;height:1500px"></div><div id=c style="height:400px"></div></div>)",
          "p 0:0+600 1:0+600 2:340+260 2:0+340 3:0+220 | b 0:20+1500 1:-580+1500 2:-1180+1500 | c 2:360+220 3:20+180"},
      {"and what is left of its height",
      R"(<div id=p style="border:solid;border-width:20px 0;box-decoration-break:clone;height:1700px"><div id=b
      style="contain:size;height:1500px"></div></div><div id=e style="height:50px"></div>)",
          "p 0:0+600 1:0+600 2:340+240 2:0+340 | b 0:20+1500 1:-580+1500 2:-1180+1500 | e 2:580+20 3:0+30"},
      {"past a box with cloned borders, which ends beside it",
      R"(<div id=p style="border:20px solid;box-decoration-break:clone;height:1350px"><div id=b
      style="contain:size;height:2900px"></div></div>)",
          "p 0:0+600 1:0+600 2:0+190 3:0+0 4:0+0 | b 0:20+2900 1:-580+2900 2:-1180+2900 3:-1780+2900 4:-2380+2900"},
      {"past the box around it, which goes on",
      R"(<div id=p style="height:1000px"><div id=b style="contain:size;height:1500px"></div></div><div id=e style="height:50px"></div>)",
          "p 0:0+600 1:0+400 2:0+0 | b 0:0+1500 1:-600+1500 2:-1200+1500 | e 1:400+50"},
      {"and what follows it in that box",
      R"(<div id=p style="height:1700px"><div id=b style="contain:size;height:1500px"></div><div id=c
      style="height:20px"></div></div><div id=e style="height:50px"></div>)",
          "p 0:0+600 1:0+600 2:0+500 | b 0:0+1500 1:-600+1500 2:-1200+1500 | c 2:300+20 | e 2:500+50"},
      {"one that ends with the page",
      R"(<div id=b style="contain:size;height:1200px"></div><div id=e style="height:50px"></div>)",
          "b 0:0+1200 1:-600+1200 | e 2:0+50"},
      {"a scroll container breaks",
      R"(<div id=a style="height:100px"></div><div id=p><div id=q style="overflow:hidden"><div id=b
      style="height:700px"></div></div></div><div id=e style="height:50px"></div>)",
          "a 0:0+100 | p 0:100+500 1:0+200 | q 0:100+500 1:0+200 | b 0:100+500 1:0+200 | e 1:200+50"},
      {"and one of a given height",
      R"(<div id=a style="height:100px"></div><div id=p style="overflow:auto;height:700px"><div id=b
      style="height:1000px"></div></div><div id=e style="height:50px"></div>)",
          "a 0:0+100 | p 0:100+500 1:0+200 | b 0:100+500 1:0+500 | e 1:200+50"},
      {"another writing mode",
      R"(<div id=a style="height:100px"></div><div id=b style="writing-mode:vertical-rl;height:900px"></div><div id=e
      style="height:50px"></div>)",
          "a 0:0+100 | b 1:0+0 2:-600+0 | e 2:300+50"},
      {"no break is taken under it",
      R"(<div id=b style="contain:size;height:700px"></div><div id=e style="height:50px;break-before:avoid"></div><div id=f
      style="height:480px"></div>)",
          "b 0:0+700 1:-600+700 | e 1:100+50 | f 1:150+450 2:0+30"},
      {"a margin draws what follows to it",
      R"(<div id=b style="contain:size;height:700px;margin-bottom:-150px"></div><div id=e style="height:50px"></div>)",
          "b 0:0+700 1:-600+700 | e 0:550+50"},
      {"an avoided break after what follows it",
      R"(<div id=b style="contain:size;height:700px"></div><div id=e style="contain:size;height:300px"></div><div id=f
      style="contain:size;height:300px;break-before:avoid"></div>)",
          "b 0:0+700 1:-600+700 | e 2:0+300 | f 2:300+300"},
      {"what is only not to be broken",
      R"(<div id=a style="height:100px"></div><div id=p style="break-inside:avoid;height:900px"></div><div id=e
      style="height:50px"></div>)",
          "a 0:0+100 | p 1:0+600 2:0+300 | e 2:300+50"},
      {"margins after the last slice",
      R"(<div id=b style="contain:size;height:700px;margin-bottom:20px"></div><div id=e style="height:50px;margin-top:30px"></div>)",
          "b 0:0+700 1:-600+700 | e 1:100+50"},
      {"content beside the first slice, and under the last",
      R"(<div id=b style="contain:size;height:900px;margin-bottom:-350px"></div><div id=e style="height:50px"></div><div id=f
      style="height:50px"></div><div id=g style="height:300px"></div>)",
          "b 0:0+900 1:-600+900 | e 0:550+50 | f 1:300+50 | g 1:350+250 2:0+50"},
      {"content that goes on from beside it",
      R"(<div id=b style="contain:size;height:700px;margin-bottom:-150px"></div><div id=e style="height:200px"></div>)",
          "b 0:0+700 1:-600+700 | e 0:550+50 1:100+150"},
      {"the margin after a box that ends with it",
      R"(<div id=p style="margin-bottom:30px"><div id=b style="contain:size;height:700px"></div></div><div id=e
      style="height:50px"></div>)",
          "p 0:0+600 1:0+100 | b 0:0+700 1:-600+700 | e 1:100+50"},
      {"a break forced after it, and a float before the next one",
      R"(<div id=b style="contain:size;height:700px;break-after:page"></div><div id=f style="float:left;width:30px;height:80px"></div><div id=e
      style="height:50px"></div>)",
          "b 0:0+700 1:-600+700 | f 2:0+80 | e 2:0+50"},
      {"a float after it, and a break forced before the next one",
      R"(<div id=b style="contain:size;height:700px"></div><div id=f style="float:left;width:30px;height:80px"></div><div id=e
      style="height:50px;break-before:page"></div>)",
          "b 0:0+700 1:-600+700 | f 1:100+80 | e 2:0+50"},
      {"a forced break after it",
      R"(<div id=b style="contain:size;height:700px"></div><div id=e style="height:50px;break-before:page"></div>)",
          "b 0:0+700 1:-600+700 | e 2:0+50"},
      {"and after the last of three slices",
      R"(<div id=b style="contain:size;height:1300px"></div><div id=e style="height:50px;break-before:page"></div>)",
          "b 0:0+1300 1:-600+1300 2:-1200+1300 | e 3:0+50"},
      {"two at once",
      R"(<div id=p style="height:30px"><div id=b style="contain:size;height:700px"></div></div><div id=q style="height:30px"><div id=c
      style="contain:size;height:800px"></div></div><div id=e style="height:50px"></div><div id=f style="height:600px"></div>)",
          "p 0:0+30 1:0+0 | b 0:0+700 1:-600+700 | q 0:30+30 1:0+0 | c 0:30+800 1:-570+800 | e 0:60+50 | f 0:110+490 1:0+110"},
      {"under a max-height",
      R"(<div id=p style="max-height:650px"><div id=b style="contain:size;height:700px"></div></div><div id=e style="height:50px"></div>)",
          "p 0:0+600 1:0+50 | b 0:0+700 1:-600+700 | e 1:50+50"},
      {"between others in a box",
      R"(<div id=p><div id=a style="height:100px"></div><div id=b style="contain:size;height:700px"></div><div id=c
      style="height:40px"></div></div><div id=e style="height:50px"></div>)",
          "p 0:0+600 1:0+600 2:0+140 | a 0:0+100 | b 1:0+700 2:-600+700 | c 2:100+40 | e 2:140+50"},
  };
  Rooms in;
  in.kind = GLAY_FRAGMENTATION_PAGE;
  in.high = [](size_t) { return 600 * 64; };
  in.wide = 400 * 64;
  for (const Probe & k : rows) {
    Flow f(k.body);
    Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    EXPECT_EQ(shown(f, b, k.want), k.want) << k.name << "\n  " << k.body;
    EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
  }
}

// The forced break after a slice is made after its last one: until then a page ends for want of room, and names no wish.
TEST(FragmentBreak, ABreakForcedAfterASliceIsMadeOnce) {
  Rooms in;
  in.kind = GLAY_FRAGMENTATION_PAGE;
  in.high = [](size_t) { return 600 * 64; };
  Flow f("<div id=b style=\"contain:size;height:700px\"></div><div id=e style=\"height:50px;break-before:right\"></div>");
  Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  ASSERT_EQ(b.pieces.size(), 3u);
  const GLAY_BreakCause want[] = {GLAY_BREAK_CAUSE_ROOM, GLAY_BREAK_CAUSE_FORCED};
  for (size_t i = 0; i < 2; i++) {
    const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(b.pieces[i]));
    ASSERT_NE(t, nullptr) << i;
    EXPECT_EQ(glay_break_token_cause(t), want[i]) << i;
  }
}

// The scrollbars of a scroll container that breaks, as it does on a page: the one at its block end is an end edge, and stands in the last
// fragment. Chromium's values, on pages of 400x600, but for the last, whose box it makes 15px lower than what follows it is put; Firefox
// prints no scrollbar.
TEST(FragmentBreak, ScrollbarsOfABoxThatBreaks) {
  const Probe rows[] = {
      {"a height of its own",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll;height:700px\"><div id=b style=\"height:20px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+200 | b 0:100+20 | e 1:200+50"},
      {"its content's",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll\"><div id=b style=\"height:700px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+215 | b 0:100+500 1:0+200 | e 1:215+50"},
      {"the bar has room",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll\"><div id=b style=\"height:485px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 | b 0:100+485 | e 1:0+50"},
      {"and has none",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll\"><div id=b style=\"height:495px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 1:0+510 | b 1:0+495 | e 1:510+50"},
      {"of its border box",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll;height:700px;box-sizing:border-box\"><div id=b style=\"height:20px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+200 | b 0:100+20 | e 1:200+50"},
      {"at the side alone",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:hidden scroll\"><div id=b style=\"height:700px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+200 | b 0:100+500 1:0+200 | e 1:200+50"},
      {"none",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll;scrollbar-width:none\"><div id=b style=\"height:700px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+200 | b 0:100+500 1:0+200 | e 1:200+50"},
      {"in a border",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:scroll;border:10px solid\"><div id=b style=\"height:700px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+235 | b 0:110+490 1:0+210 | e 1:235+50"},
      {"auto, wider than it",
          "<div id=a style=\"height:100px\"></div><div id=p style=\"overflow:auto\"><div id=b style=\"height:700px;width:900px\"></div></div><div id=e style=\"height:50px\"></div>",
          "a 0:0+100 | p 0:100+500 1:0+215 | b 0:100+500 1:0+200 | e 1:215+50"},
      {"auto, for what is in the first fragment alone",
          "<div id=p style=\"overflow:auto\"><div id=a style=\"height:100px;width:900px\"></div><div id=b style=\"height:700px\"></div></div><div id=e style=\"height:50px\"></div>",
          "p 0:0+600 1:0+215 | a 0:0+100 | b 0:100+500 1:0+200 | e 1:215+50"},
  };
  Rooms in = high_of(600 * 64);
  in.kind = GLAY_FRAGMENTATION_PAGE;
  in.bar = 15 * 64;
  for (const Probe & k : rows) {
    Flow f(k.body);
    const Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    EXPECT_EQ(shown(f, b, k.want), k.want) << k.name;
    EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
  }
  {
    // The bar at the block end is in the last fragment alone, and in a vertical writing mode the one at the block start in the first.
    Flow v("<div id=a style=\"block-size:100px\"></div><div id=p style=\"overflow:scroll\"><div id=b style=\"block-size:700px\"></div></div><div id=e style=\"block-size:50px\"></div>", "html{writing-mode:vertical-rl}");
    const char * const want = "a 0:0+100 | p 0:100+500 1:0+215 | b 0:115+485 1:0+215 | e 1:215+50";
    const Broken turned = lay(v, in);
    ASSERT_EQ(turned.result, GLAY_OK) << turned.field << turned.message;
    EXPECT_EQ(shown(v, turned, want), want);
    Flow h("<div id=p style=\"overflow:scroll\"><div style=\"height:700px\"></div></div>");
    const Broken b = lay(h, in);
    ASSERT_EQ(b.pieces.size(), 2u);
    for (size_t i = 0; i < 2; i++) {
      const auto * const sc = glay_fragment_scroll(glay_fragment_child(glay_layout_result_fragment(b.pieces[i]), 0));
      ASSERT_NE(sc, nullptr);
      EXPECT_EQ(glay_unit_to_px(sc->gutter_block_end), i ? 15 : 0) << i;
    }
  }
  // An `auto` one that what is in the second fragment calls for takes its room in the first too.
  Flow f("<div id=p style=\"overflow:auto;height:700px\"><div id=a style=\"height:20px\"></div><div id=b style=\"height:900px\"></div></div>");
  const Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  const GLAY_Fragment * p = glay_fragment_child(glay_layout_result_fragment(b.pieces[0]), 0);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(glay_fragment_child(p, 0)).inline_size), 85);
}

// A box that clips has its border in the way only at its own ends (CSS Fragmentation 3, 5.4): in between it clips where the fragment ends.
TEST(FragmentBreak, ABoxThatBreaksClipsAtTheEndOfTheFragment) {
  const struct {
    const char * style;
    double clip[3][2]; // the start and the size of the clip edge in each fragment
  } rows[] = {
      {"", {{10, 90}, {0, 100}, {0, 10}}},
      {";overflow-clip-margin:content-box", {{15, 85}, {0, 100}, {0, 5}}},
      {";-webkit-box-decoration-break:clone;box-decoration-break:clone", {{10, 80}, {10, 80}, {10, 60}}},
  };
  for (const auto & k : rows) {
    Flow f(std::string("<div id=p style=\"overflow:clip;border:solid;border-width:10px 0;padding:5px 0;height:190px") + k.style + "\"></div>");
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << b.field;
    ASSERT_EQ(b.pieces.size(), 3u) << k.style;
    for (size_t i = 0; i < 3; i++) {
      const auto * const sc = glay_fragment_scroll(glay_fragment_child(glay_layout_result_fragment(b.pieces[i]), 0));
      ASSERT_NE(sc, nullptr);
      EXPECT_EQ(glay_unit_to_px(sc->clip.offset.block_offset), k.clip[i][0]) << k.style << i;
      EXPECT_EQ(glay_unit_to_px(sc->clip.size.block_size), k.clip[i][1]) << k.style << i;
    }
  }
}

// `box-decoration-break: clone`. Chromium's values, but Firefox's, which are the text's, where the two differ: the edges of a `border-box`
// height are of it once; and where what is not divided takes their room, the
// end edges are cut (CSS Fragmentation 4, 4.4). What overflows a box that ends in the fragmentainer may lie on its end edges, in both.
TEST(FragmentBreak, ClonedEdgesAreInEveryFragment) {
  const Probe rows[] = {
      {"auto, blocks", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div><div id=c class=m style=\"height:60px;\"></div></div>",
          "p 0:0+100 1:0+100 2:0+80 | a 0:10+60 | b 1:10+60 | c 2:10+60"},
      {"auto, child breaks", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a style=\"height:200px\"></div></div>",
          "p 0:0+100 1:0+100 2:0+60 | a 0:10+80 1:10+80 2:10+40"},
      {"height 200", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;height:200px\"></div>",
          "p 0:0+100 1:0+100 2:0+60"},
      {"height 200 border-box", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;height:200px;box-sizing:border-box\"></div>",
          "p 0:0+100 1:0+100 2:0+40"},
      {"height 90 fits not", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;height:90px\"></div>",
          "p 0:0+100 1:0+30"},
      {"min-height 200", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;min-height:200px\"><div id=a class=m style=\"height:30px;\"></div></div>",
          "p 0:0+100 1:0+100 2:0+60 | a 0:10+30"},
      {"max-height 150", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;max-height:150px\"><div id=a style=\"height:300px\"></div></div>",
          "p 0:0+100 1:0+90 2:0+0 3:0+0 | a 0:10+80 1:10+90 2:0+100 3:0+30"},
      // (One rule for a height and a max-height, between which the text makes no difference. With a height both browsers have it.
      // With a max-height Chromium has, and Firefox keeps to 80: its bug 1564726, which brought the rule, is of a definite block size.)
      {"height 150, overflowing", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;height:150px\"><div id=a style=\"height:300px\"></div></div>",
          "p 0:0+100 1:0+90 2:0+0 3:0+0 | a 0:10+80 1:10+90 2:0+100 3:0+30"},
      {"padding too", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;padding:5px 0\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
          "p 0:0+100 1:0+90 | a 0:15+60 | b 1:15+60"},
      {"starts at 50", "<div id=z class=m style=\"height:50px;\"></div><div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:30px;\"></div><div id=b class=m style=\"height:30px;\"></div><div id=c class=m style=\"height:30px;\"></div></div>",
          "z 0:0+50 | p 0:50+50 1:0+80 | a 0:60+30 | b 1:10+30 | c 1:40+30"},
      {"starts at 85", "<div id=z class=m style=\"height:85px;\"></div><div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:30px;\"></div><div id=b class=m style=\"height:30px;\"></div></div>",
          "z 0:0+85 | p 1:0+80 | a 1:10+30 | b 1:40+30"},
      {"nested", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=q style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:50px;\"></div><div id=b class=m style=\"height:50px;\"></div><div id=c class=m style=\"height:50px;\"></div></div></div>",
          "p 0:0+100 1:0+100 2:0+90 | q 0:10+80 1:10+80 2:10+70 | a 0:20+50 | b 1:20+50 | c 2:20+50"},
      {"child 100 whole", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:100px;\"></div><div id=b class=m style=\"height:10px;\"></div></div>",
          "p 0:0+110 1:0+30 | a 0:10+100 | b 1:10+10"},
      {"edges 60+60", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:60px 0\"><div id=a class=m style=\"height:30px;\"></div><div id=b class=m style=\"height:30px;\"></div></div>",
          "p 0:0+100 1:0+150 | a 0:60+30 | b 1:60+30"},
      {"forced break", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:20px;\"></div><div id=b class=m style=\"height:20px;break-before:column\"></div></div>",
          "p 0:0+100 1:0+40 | a 0:10+20 | b 1:10+20"},
      {"child margin at top", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:70px;\"></div><div id=b class=m style=\"height:30px;margin-top:20px\"></div></div>",
          "p 0:0+100 1:0+50 | a 0:10+70 | b 1:10+30"},
      {"margin after break, no border", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><div id=a class=m style=\"height:90px;\"></div><div id=b class=m style=\"height:30px;margin-top:20px\"></div></div>",
          "p 0:0+100 1:0+30 | a 0:0+90 | b 1:0+30"},
      {"own margin", "<div id=z class=m style=\"height:50px;\"></div><div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;margin:15px 0\"><div id=a class=m style=\"height:40px;\"></div><div id=b class=m style=\"height:40px;\"></div></div>",
          "z 0:0+50 | p 1:0+100 | a 1:10+40 | b 1:50+40"},
      {"zero left", "<div id=p style=\"-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:10px 0;\"><div id=a class=m style=\"height:80px;\"></div><div id=q style=\"height:0\"></div></div>",
          "p 0:0+100 | a 0:10+80 | q 0:90+0"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// A fieldset: its rendered legend is whole, in the first fragment alone, and its content goes on without it.
TEST(FragmentBreak, AFieldsetBreaksUnderItsLegend) {
  const Probe rows[] = {
      {"no legend", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></fieldset>",
          "f 0:0+100 1:0+70 | a 0:10+60 | b 1:0+60"},
      {"legend 30", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;\"><legend id=g style=\"padding:0;height:30px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></fieldset>",
          "f 0:0+100 1:0+70 | g 0:0+30 | a 0:30+60 | b 1:0+60"},
      {"legend 30 at 60", "<div id=z class=m style=\"height:60px;\"></div><fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;\"><legend id=g style=\"padding:0;height:30px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></fieldset>",
          "z 0:0+60 | f 1:0+100 2:0+70 | g 1:0+30 | a 1:30+60 | b 2:0+60"},
      {"legend 30 at 80", "<div id=z class=m style=\"height:80px;\"></div><fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;\"><legend id=g style=\"padding:0;height:30px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></fieldset>",
          "z 0:0+80 | f 1:0+100 2:0+70 | g 1:0+30 | a 1:30+60 | b 2:0+60"},
      {"legend 120", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;\"><legend id=g style=\"padding:0;height:120px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div></fieldset>",
          "f 0:0+120 1:0+70 | g 0:0+120 | a 1:0+60"},
      {"legend padding", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;padding:10px 0\"><legend id=g style=\"padding:0;height:30px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></fieldset>",
          "f 0:0+100 1:0+80 | g 0:0+30 | a 0:40+60 | b 1:0+60"},
      {"height 250", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;height:250px\"><legend id=g style=\"padding:0;height:30px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div></fieldset>",
          "f 0:0+100 1:0+100 2:0+70 | g 0:0+30 | a 0:30+60"},
      {"clone", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><legend id=g style=\"padding:0;height:30px;width:20px\"></legend><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></fieldset>",
          "f 0:0+100 1:0+80 | g 0:0+30 | a 0:30+60 | b 1:10+60"},
      {"min-height 150", "<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;min-height:150px\"><div id=a class=m style=\"height:10px;\"></div></fieldset>",
          "f 0:0+100 1:0+70 | a 0:10+10"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
  // The legend's fragment says where the border is, in the first alone; and on a page its slices go on, the content under them.
  Flow f("<fieldset id=f style=\"margin:0;min-width:0;border:10px solid;padding:0;\"><legend id=g style=\"padding:0;height:250px;width:20px\"></legend><div id=a class=m style=\"height:40px;\"></div></fieldset>");
  Rooms in = high_of(100 * 64);
  in.kind = GLAY_FRAGMENTATION_PAGE;
  const Broken b = lay(f, in);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_TRUE(b.refused.empty()) << b.refused[0];
  EXPECT_EQ(shown(f, b, "f | g | a"), "f 0:0+250 1:0+100 2:0+100 | g 0:0+250 1:-100+250 2:-200+250 | a 2:50+40");
}

// A line clamp counts over the breaks, and nothing breaks after its clamp point (css-overflow-4). No browser breaks such a box.
TEST(FragmentBreak, AClampPointIsOneForAllFragments) {
  const Probe rows[] = {
      {"the second fragment has it",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:7\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+40 | z 1:40+30"},
      {"no break after it",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:5\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 | z 1:0+30"},
      {"nor before it for widows that are not seen",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:4\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+80 | z 1:0+30"},
      {"widows count to it",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:6\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+40 | z 1:40+30"},
      {"orphans",
          "<div id=p style=\"\"><div id=y class=m style=\"height:50px\"></div></div><div id=q style=\"orphans:2;widows:2;continue:collapse;max-lines:7\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div>",
          "p 0:0+50 | q 0:50+50 1:0+100"},
      {"counted over boxes",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:6\"><div id=a>a<br>a<br>a<br>a</div><div id=b>a<br>a<br>a<br>a</div></div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+40 | a 0:0+80 | b 1:0+40 | z 1:40+30"},
      {"between boxes, where the next has no room",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:5\"><div id=a>a<br>a<br>a<br>a<br>a</div><div id=b>a<br>a<br>a<br>a</div></div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 | a 0:0+100 | b 0:100+80 | z 1:0+30"},
      {"a break forced after it",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:2\"><div id=a>a<br>a</div><div id=b class=m style=\"break-before:column;height:300px\"></div></div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+40 | a 0:0+40 | b 0:40+300 | z 0:40+30"},
      {"a box that holds it goes on",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:2\"><div id=a style=\"height:150px\">a<br>a<br>a<br>a</div><div id=b class=m style=\"height:30px\"></div></div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+50 | a 0:0+100 1:0+50 | b 1:50+30 | z 1:50+30"},
      {"its own height goes on",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:2;height:150px\">a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+50 | z 1:50+30"},
      {"automatic, by the rest of the max-height",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-height:150px\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+40 | z 1:40+30"},
      {"automatic, over three",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-height:270px\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+100 2:0+60 | z 2:60+30"},
      {"automatic, at the break",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-height:110px\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 | z 1:0+30"},
      {"automatic, boxes at the break",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-height:110px\"><div id=a class=m style=\"height:50px\"></div><div id=b class=m style=\"height:50px\"></div><div id=c class=m style=\"height:50px\"></div></div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 | a 0:0+50 | b 0:50+50 | c 0:100+50 | z 1:0+30"},
      {"automatic, where widows hold lines back",
          "<div id=p style=\"orphans:2;widows:4;continue:collapse;max-height:110px\">a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 | z 1:0+30"},
      {"automatic, after the first line of a fragment",
          "<div id=p style=\"orphans:1;widows:1;continue:collapse;max-height:130px\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+20 | z 1:20+30"},
      {"automatic, all of it fits",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-height:200px\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+80 | z 2:0+30"},
      {"trimmed there and not at a break",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:7;line-height:30px;text-box:trim-both text\">a<br>a<br>a<br>a<br>a<br>a<br>a<br>a<br>a</div>",
          "p 0:0+100 1:0+100 2:0+55"},
      {"with an ellipsis",
          "<div id=p style=\"orphans:2;widows:2;continue:collapse;max-lines:7;block-ellipsis:auto\">aaaaa<br>aaaaa<br>aaaaa<br>aaaaa<br>aaaaa<br>aaaaa<br>aaaaa<br>aaaaa<br>aaaaa</div><div id=z class=m style=\"height:30px\"></div>",
          "p 0:0+100 1:0+40 | z 1:40+30"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// `text-box-trim` at breaks: "whether trimming is applied per fragment or only to the start/end edges of its first/last fragments is
// determined by box-decoration-break" (css-inline-3, 6.1). Both browsers' values, but where the break is between two blocks: the first
// line after it is the first of the box's fragment by `clone`, as Chromium has it, and not by `slice`, as Firefox has it; and the last
// before it is the last by `clone`, where neither trims it. Lines of 30px, 5px off at a trimmed side.
TEST(FragmentBreak, TrimmedLinesAtABreak) {
  const Probe rows[] = {
      {"sliced",
          "<div id=p style=\"line-height:38px;orphans:1;widows:1;text-box:trim-both text;\"><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span><br><span id=e>aa</span><br><span id=f>aa</span><br><span id=y>aa</span><br><span id=z>aa</span></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+67 | a 0:0+20 | b 0:38+20 | c 1:9+20 | d 1:47+20 | e 2:9+20 | f 2:47+20 | y 3:9+20 | z 3:47+20"},
      {"cloned: a line has room that is trimmed",
          "<div id=p style=\"line-height:38px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span><br><span id=e>aa</span><br><span id=f>aa</span><br><span id=y>aa</span><br><span id=z>aa</span></div>",
          "p 0:0+100 1:0+100 2:0+58 | a 0:0+20 | b 0:38+20 | c 0:76+20 | d 1:0+20 | e 1:38+20 | f 1:76+20 | y 2:0+20 | z 2:38+20"},
      {"to other edges, which leave less",
          "<div id=p style=\"line-height:42px;orphans:1;widows:1;text-box:trim-both cap alphabetic;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span><br><span id=e>aa</span><br><span id=f>aa</span><br><span id=y>aa</span><br><span id=z>aa</span></div>",
          "p 0:0+100 1:0+100 2:0+58 | c 0:84+20 | d 1:0+20 | f 1:84+20 | z 2:42+20"},
      {"at the end alone",
          "<div id=p style=\"line-height:38px;orphans:1;widows:1;text-box:trim-end text;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span><br><span id=e>aa</span><br><span id=f>aa</span><br><span id=y>aa</span><br><span id=z>aa</span></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+67 | a 0:9+20 | b 0:47+20 | c 1:9+20 | d 1:47+20 | e 2:9+20 | f 2:47+20 | y 3:9+20 | z 3:47+20"},
      {"of the box round it",
          "<div id=p style=\"line-height:38px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><div id=s><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span><br><span id=e>aa</span><br><span id=f>aa</span><br><span id=y>aa</span><br><span id=z>aa</span></div></div>",
          "p 0:0+100 1:0+100 2:0+58 | s 0:0+100 1:0+100 2:0+58 | c 0:76+20 | d 1:0+20 | z 2:38+20"},
      {"under cloned edges",
          "<div id=p style=\"line-height:38px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone;border:solid;border-width:5px 0\"><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span><br><span id=e>aa</span><br><span id=f>aa</span><br><span id=y>aa</span><br><span id=z>aa</span></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+68 | a 0:5+20 | b 0:43+20 | c 1:5+20 | z 3:43+20"},
      {"after what is before it",
          "<div id=s class=m style=\"height:30px\"></div><div id=p style=\"line-height:38px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><span id=a>aa</span><br><span id=b>aa</span><br><span id=c>aa</span><br><span id=d>aa</span></div>",
          "s 0:0+30 | p 0:30+70 1:0+58 | a 0:30+20 | b 0:68+20 | c 1:0+20 | d 1:38+20"},
      {"between blocks, cloned",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone;\"><div id=s><span id=a>aa</span><br>aa<br>aa</div><div id=e><span id=b>aa</span><br>aa<br>aa</div></div>",
          "p 0:0+100 1:0+80 | s 0:0+80 | a 0:0+20 | e 1:0+80 | b 1:0+20"},
      {"what the trimmed line leaves room for is still after the break",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone\"><div id=s>aa<br>aa<br><span id=a>aa</span></div><div id=e class=m style=\"height:18px\"></div></div>",
          "p 0:0+100 1:0+18 | s 0:0+80 | a 0:60+20 | e 1:0+18"},
      {"before a forced break",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone\"><div id=s>aa</div><div id=e style=\"break-before:column\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+20 | e 1:0+50"},
      {"in the last of the blocks before it",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone\"><div id=s><div id=a>aa</div><div id=b>aa</div></div><div id=e style=\"orphans:2\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+50 | a 0:0+25 | b 0:25+25 | e 1:0+50"},
      {"nor behind that of a box round it",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone\"><div id=s style=\"border-bottom:5px solid\"><div id=a>aa</div><div id=b>aa</div></div><div id=e style=\"orphans:2\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+60 | a 0:0+25 | b 0:25+30 | e 1:0+50"},
      {"not behind an edge",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;-webkit-box-decoration-break:clone;box-decoration-break:clone\"><div id=s style=\"border-bottom:5px solid\">aa<br>aa<br>aa</div><div id=e>aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+90 | e 1:0+50"},
      {"between blocks, sliced",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;\"><div id=s><span id=a>aa</span><br>aa<br>aa</div><div id=e><span id=b>aa</span><br>aa<br>aa</div></div>",
          "p 0:0+100 1:0+85 | s 0:0+85 | a 0:0+20 | e 1:0+85 | b 1:5+20"},
      {"a box without lines is the last before it: the box has no last line there",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa</div><div id=f class=m style=\"height:10px\"></div><div id=e style=\"orphans:2\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+55 | f 0:55+10 | e 1:0+50"},
      {"and is the first after it",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=f class=m style=\"height:20px\"></div><div id=e>aa</div></div>",
          "p 0:0+100 1:0+45 | s 0:0+80 | f 1:0+20 | e 1:20+25"},
      {"phantom lines are before it",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><span><div id=s>aa<br>aa<br>aa</div></span><div id=e>aa<br>aa<br>aa</div></div>",
          "p 0:0+100 1:0+80 | s 0:0+80 | e 1:0+80"},
      {"and after it",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><span><div id=s style=\"break-after:column\">aa</div></span><div id=e>aa</div></div>",
          "p 0:0+100 1:0+20 | s 0:0+20 | e 1:0+20"},
      {"after it is a formatting context root",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=e style=\"display:flow-root\"><div id=f>aa<br>aa<br>aa</div></div></div>",
          "p 0:0+100 1:0+80 | s 0:0+80 | e 1:0+80 | f 1:0+80"},
      {"after it is a box that is not divided",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=e style=\"overflow:auto\"><div id=f>aa<br>aa</div></div></div>",
          "p 0:0+100 1:0+50 | s 0:0+80 | e 1:0+50 | f 1:0+50"},
      {"sliced",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text\"><div id=s>aa<br>aa<br>aa</div><div id=e style=\"overflow:auto\"><div id=f>aa<br>aa</div></div></div>",
          "p 0:0+100 1:0+55 | s 0:0+85 | e 1:0+55 | f 1:0+55"},
      {"with an edge",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=e style=\"overflow:auto;padding-top:5px\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+60 | s 0:0+80 | e 1:0+60"},
      {"with a first box that has no line",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=e style=\"overflow:auto\"><div id=f class=m style=\"height:10px\"></div><div id=g>aa</div></div></div>",
          "p 0:0+100 1:0+35 | s 0:0+80 | e 1:0+35 | f 1:0+10 | g 1:10+25"},
      {"before it is a box that is not divided",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s style=\"overflow:auto\"><div id=a>aa</div><div id=b>aa</div></div><div id=e style=\"orphans:2\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+50 | a 0:0+25 | b 0:25+25 | e 1:0+50"},
      {"that, sliced",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text\"><div id=s style=\"overflow:auto\"><div id=a>aa</div><div id=b>aa</div></div><div id=e style=\"orphans:2\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+55 | s 0:0+55 | a 0:0+25 | b 0:25+30 | e 1:0+55"},
      {"that, with an edge",
          "<div id=p style=\"line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone\"><div id=s style=\"overflow:auto;padding-bottom:5px\">aa<br>aa</div><div id=e style=\"orphans:2\">aa<br>aa</div></div>",
          "p 0:0+100 1:0+50 | s 0:0+60 | e 1:0+50"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
  // What is left of a box that a page slices comes first on the next, so no line under it does.
  Rooms in;
  in.kind = GLAY_FRAGMENTATION_PAGE;
  Flow f("<div id=p style=\"line-height:30px;text-box:trim-both text;box-decoration-break:clone\"><div id=s class=m style=\"height:130px\"></div><div id=e>aa</div></div>");
  const char * const want = "e 1:30+25";
  EXPECT_EQ(shown(f, lay(f, in), want), want);
}

// `text-fit: consistent` has "all lines in the container" at one factor, also those a break moves; the lines are broken as high as they
// then are. No browser has it.
TEST(FragmentBreak, TextFitHasOneFactorForAllFragments) {
  const Probe rows[] = {
      {"grown by the same",
          "<div id=a style=\"orphans:2;widows:2;text-fit:grow\">aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa</div>",
          "a 0:0+100 1:0+50"},
      {"the longest line is in the second",
          "<div id=a style=\"orphans:2;widows:2;text-fit:grow\">aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaaa</div>",
          "a 0:0+100 1:0+40"},
      {"and in the first",
          "<div id=a style=\"orphans:2;widows:2;text-fit:grow\">aaaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa</div>",
          "a 0:0+100 1:0+60"},
      {"each by its own",
          "<div id=a style=\"orphans:2;widows:2;text-fit:grow per-line-all\">aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaa<br>aaaaa</div>",
          "a 0:0+100 1:0+45"},
      {"shrunk",
          "<div id=a style=\"orphans:2;widows:2;text-fit:shrink;white-space:nowrap\">aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa</div>",
          "a 0:0+70"},
      {"shrunk over a break",
          "<div id=a style=\"orphans:2;widows:2;text-fit:shrink;white-space:nowrap\">aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa<br>aaaaaaaaaa</div>",
          "a 0:0+100 1:0+20"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// A `shape-inside` is of the box whole: the second fragment has the part of it that is under the first. No browser has it.
TEST(FragmentBreak, AShapeInsideGoesOnWhereItIs) {
  const Probe rows[] = {
      {"a height of its own",
          "<div id=p style=\"height:200px;shape-inside:polygon(0 0,100px 0,100px 100px,40px 100px,40px 200px,0 200px)\"><div id=a>aa aa aa aa aa aa aa aa aa aa aa aa aa aa</div></div>",
          "p 0:0+100 1:0+100 | a 0:0+100 1:0+80"},
      {"the shape makes the height",
          "<div id=p style=\"shape-inside:polygon(0 0,100px 0,100px 100px,40px 100px,40px 200px,0 200px)\">aa aa aa aa aa aa aa aa aa aa aa aa aa aa</div>",
          "p 0:0+100 1:0+80"},
      {"the content's height makes the shape",
          "<div id=p style=\"shape-inside:polygon(0 0,100% 0,100% 50%,40px 50%,40px 100%,0 100%)\"><div id=a>aa aa aa aa aa aa aa aa aa aa aa aa aa aa</div></div>",
          "p 0:0+100 1:0+40 | a 0:0+100 1:0+80"},
      {"under a border",
          "<div id=p style=\"border-top:20px solid;height:180px;shape-inside:polygon(0 0,100px 0,100px 80px,40px 80px,40px 180px,0 180px)\"><div id=a>aa aa aa aa aa aa aa aa aa aa aa aa</div></div>",
          "p 0:0+100 1:0+100 | a 0:20+80 1:0+80"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// `align-content` and sizes of the content's. Chromium aligns content that is in one fragment in the box's part there, and Firefox none;
// content that breaks is moved in neither. A size of the content's is `auto` in both.
TEST(FragmentBreak, ContentIsAlignedWhereItIsWhole) {
  const Probe rows[] = {
    {"al center height 150",
        "<div id=p style=\"height:150px;align-content:center\"><div id=a class=m style=\"height:40px;\"></div></div>",
        "p 0:0+100 1:0+50 | a 0:30+40"},
    {"al end height 150",
        "<div id=p style=\"height:150px;align-content:end\"><div id=a class=m style=\"height:40px;\"></div></div>",
        "p 0:0+100 1:0+50 | a 0:60+40"},
    {"al center content breaks",
        "<div id=p style=\"height:260px;align-content:center\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+100 2:0+60 | a 0:0+60 | b 1:0+60"},
    {"al end content breaks",
        "<div id=p style=\"height:260px;align-content:end\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+100 2:0+60 | a 0:0+60 | b 1:0+60"},
    {"al center auto",
        "<div id=p style=\"align-content:center\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60"},
    {"al end min-height 250",
        "<div id=p style=\"min-height:250px;align-content:end\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+100 2:0+50 | a 0:0+60 | b 1:0+60"},
    {"al center overflow",
        "<div id=p style=\"height:110px;align-content:center\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div><div id=c class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+10 2:0+0 | a 0:0+60 | b 1:0+60 | c 2:0+60"},
    {"al center fits",
        "<div id=p style=\"height:90px;align-content:center\"><div id=a class=m style=\"height:40px;\"></div></div>",
        "p 0:0+90 | a 0:25+40"},
    {"sz min-content height",
        "<div id=p style=\"height:min-content\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60"},
    {"sz min-height max-content",
        "<div id=p style=\"min-height:max-content\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60"},
    {"sz max-height min-content",
        "<div id=p style=\"max-height:min-content\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div>",
        "p 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60"},
    {"sz fit-content nested",
        "<div id=p style=\"height:fit-content\"><div id=a class=m style=\"height:60px;\"></div><div id=b class=m style=\"height:60px;\"></div></div><div id=z class=m style=\"height:30px;\"></div>",
        "p 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60 | z 1:60+30"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// A calc-size() of the content's size is made of what the content took in all fragments, once it has ended. Chromium alone has it, and
// counts again in each fragment, without an end for a multiple of the size; so these are worked by hand.
TEST(FragmentBreak, ACalculationOfTheContentsSizeIsOfAllFragments) {
  const Probe rows[] = {
      {"more than it", "<div id=p style=\"height:calc-size(auto,size + 50px)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div><div id=c class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+10 | c 2:0+60 | z 3:10+20"},
      {"of an ending", "<div id=p style=\"height:calc-size(auto,size + 50px)\"><div id=a class=m style=\"height:30px\"></div><div id=b class=m style=\"height:40px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+20 | b 0:30+40 | z 1:20+20"},
      {"over two fragments past it", "<div id=p style=\"height:calc-size(auto,size * 2)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+20 | b 1:0+60 | z 3:20+20"},
      {"less than it", "<div id=p style=\"height:calc-size(auto,size - 50px)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div><div id=c class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+100 2:0+10 | c 2:0+60 | z 2:10+20"},
      {"not of it", "<div id=p style=\"height:calc-size(auto,150px)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div><div id=c class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+50 2:0+0 | c 2:0+60 | z 1:50+20"},
      {"a min-height", "<div id=p style=\"min-height:calc-size(min-content,size + 50px)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div><div id=c class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+10 | z 3:10+20"},
      {"a max-height", "<div id=p style=\"height:400px;max-height:calc-size(min-content,size + 10px)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div><div id=c class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+100 2:0+70 | z 2:70+20"},
      {"with edges", "<div id=p style=\"box-sizing:border-box;border:solid;border-width:10px 0;height:calc-size(auto,size * 2)\"><div id=a class=m style=\"height:60px\"></div><div id=b class=m style=\"height:60px\"></div></div><div id=z class=m style=\"height:20px\"></div>",
          "p 0:0+100 1:0+100 2:0+100 3:0+40 | a 0:10+60 | b 1:0+60 | z 3:40+20"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// The box that is itself laid out in fragmentainers is asked what its children are asked: whether its own breaks are built.
TEST(FragmentBreak, TheBoxThatIsLaidOutInFragmentainersIsBrokenAsOneInIt) {
  Flow f("a<br>a<br>a<br>a<br>a<br>a<br>a<br>a", "#t{line-height:20px;continue:collapse;max-lines:7}");
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_TRUE(b.refused.empty()) << b.refused[0];
  ASSERT_EQ(b.pieces.size(), 2u);
  for (size_t i = 0; i < 2; i++) {
    EXPECT_EQ(glay_unit_to_px(glay_fragment_size(glay_layout_result_fragment(b.pieces[i])).block_size), i ? 40 : 100);
  }
}

// `margin-break` (CSS Fragmentation 4, 5.2) is in neither browser: worked by hand from its text.
TEST(FragmentBreak, WhichMarginsABreakTruncates) {
  const Probe rows[] = {
      {"keep, after an unforced break",
      R"(<div id=a class=m style="height:90px"></div><div id=b class=m style="height:20px;margin-top:10px;margin-break:keep"></div>)",
          "a 0:0+90 | b 1:10+20"},
      {"auto, there",
      R"(<div id=a class=m style="height:90px"></div><div id=b class=m style="height:20px;margin-top:10px"></div>)",
          "a 0:0+90 | b 1:0+20"},
      {"discard, after a forced break",
      R"(<div id=a class=m style="height:50px"></div><div id=b class=m
      style="height:20px;margin-top:10px;break-before:column;margin-break:discard"></div>)",
          "a 0:0+50 | b 1:0+20"},
      {"auto, there",
      R"(<div id=a class=m style="height:50px"></div><div id=b class=m style="height:20px;margin-top:10px;break-before:column"></div>)",
          "a 0:0+50 | b 1:10+20"},
      {"discard, at the start of the context",
      R"(<div id=b class=m style="height:20px;margin-top:10px;margin-break:discard"></div>)",
          "b 0:0+20"},
      {"auto, there",
      R"(<div id=b class=m style="height:20px;margin-top:10px"></div>)",
          "b 0:10+20"},
      {"of two that collapse, the one that is kept",
      R"(<div id=a class=m style="height:90px"></div><div id=p style="margin-top:15px"><div id=b class=m
      style="height:20px;margin-top:10px;margin-break:keep"></div></div>)",
          "a 0:0+90 | p 1:10+20 | b 1:10+20"},
      {"and the one that is not discarded",
      R"(<div id=p style="margin-top:5px"><div id=b class=m style="height:20px;margin-top:10px;margin-break:discard"></div></div>)",
          "p 0:5+20 | b 0:5+20"},
      {"keep, in a box that goes on",
      R"(<div id=p><div id=a class=m style="height:100px"></div><div id=b class=m
      style="height:20px;margin-top:10px;margin-break:keep"></div></div>)",
          "p 0:0+100 1:0+30 | a 0:0+100 | b 1:10+20"},
      {"not inherited",
      R"(<div id=a class=m style="height:90px"></div><div id=p style="margin-break:keep"><div id=b class=m
      style="height:20px;margin-top:10px"></div></div>)",
          "a 0:0+90 | p 1:0+20 | b 1:0+20"},
      {"a margin in a formatting context root adjoins no break",
      R"(<div id=a class=m style="height:100px"></div><div id=p style="margin-top:10px;display:flow-root"><div id=b class=m
      style="height:70px;margin-top:5px"></div></div>)",
          "a 0:0+100 | p 1:0+75 | b 1:5+70"},
      {"discard, there",
      R"(<div id=p style="display:flow-root"><div id=b class=m style="height:20px;margin-top:10px;margin-break:discard"></div></div>)",
          "p 0:0+30 | b 0:10+20"},
      {"the same through a box without a margin",
      R"(<div id=s class=m style="height:80px"></div><div id=a style="border-top:5px solid;min-height:50px"><div id=b><div id=c
      style="margin-top:10px"><div id=e class=m style="height:20px"></div></div></div></div>)",
          "s 0:0+80 | a 1:0+55 | b 1:15+20 | c 1:15+20 | e 1:15+20"},
      {"two of them",
      R"(<div id=s class=m style="height:80px"></div><div id=a style="border-top:5px solid"><div id=b style="margin-top:10px"><div id=e
      class=m style="height:20px"></div></div><div id=f class=m style="height:20px;margin-top:10px"></div></div>)",
          "s 0:0+80 | a 1:0+65 | b 1:15+20 | e 1:15+20 | f 1:45+20"},
      {"nor does one under a border",
      R"(<div id=a class=m style="height:70px"></div><div id=p style="border-top:5px solid"><div id=b class=m
      style="height:40px;margin-top:10px"></div></div>)",
          "a 0:0+70 | p 1:0+55 | b 1:15+40"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// A break in a parallel flow counts where the flow is, a forced one against no rule, and a point after empty boxes less than one
// in what follows them. Chromium's boxes.
TEST(FragmentBreak, WhichBreaksCountForWhom) {
  const Probe rows[] = {
      {"cap",
      R"(<div id=s class=m style="height:20px"></div><div id=q><div id=p style="height:30px"><div id=b class=m
      style="height:50px"></div><div id=c class=m style="height:50px;break-before:avoid"></div></div><div id=e class=m
      style="height:30px"></div><div id=f class=m style="height:40px;break-before:avoid"></div></div>)",
          "s 0:0+20 | q 1:0+100 | p 1:0+30 | b 1:0+50 | c 1:50+50 | e 1:30+30 | f 1:60+40"},
      {"cap, no box around",
      R"(<div id=s class=m style="height:20px"></div><div id=p style="height:30px"><div id=b class=m style="height:50px"></div><div id=c
      class=m style="height:50px;break-before:avoid"></div></div><div id=e class=m style="height:30px"></div><div id=f class=m
      style="height:40px;break-before:avoid"></div>)",
          "s 0:0+20 | p 1:0+30 | b 1:0+50 | c 1:50+50 | e 1:30+30 | f 1:60+40"},
      {"cap, first in the column",
      R"(<div id=q><div id=p style="height:30px"><div id=b class=m style="height:50px"></div><div id=c class=m
      style="height:60px;break-before:avoid"></div></div><div id=e class=m style="height:30px"></div><div id=f class=m
      style="height:50px;break-before:avoid"></div></div>)",
          "q 0:0+100 1:0+80 | p 0:0+30 1:0+0 | b 0:0+50 | c 1:0+60 | e 1:0+30 | f 1:30+50"},
      {"what goes on beside end edges with no room",
      R"(<div id=p style="height:80px"><div id=b class=m style="height:90px"></div><div id=c class=m style="height:50px"></div><div id=g
      class=m style="height:40px"></div></div><div id=e style="border-bottom:50px solid"><div id=z class=m
      style="height:60px"></div></div>)",
          "p 0:0+80 1:0+0 | b 0:0+90 | c 1:0+50 | g 1:50+40 | e 1:0+100 2:0+50 | z 1:0+60"}, // `e` fills its column (5.1)
      {"forced, avoided inside",
      R"(<div id=s class=m style="height:20px"></div><div id=p style="break-inside:avoid"><div id=a class=m
      style="height:20px"></div><div id=b class=m style="height:20px;break-before:column"></div></div><div id=e class=m
      style="height:20px"></div>)",
          "s 0:0+20 | p 0:20+80 1:0+20 | a 0:20+20 | b 1:0+20 | e 1:20+20"},
      {"forced, avoided inside, then",
      R"(<div id=s class=m style="height:20px"></div><div id=p style="break-inside:avoid"><div id=a class=m
      style="height:20px"></div><div id=b class=m style="height:20px;break-before:column"></div></div><div id=e class=m
      style="height:60px"></div><div id=f class=m style="height:50px;break-before:avoid"></div>)",
          "s 0:0+20 | p 0:20+80 1:0+20 | a 0:20+20 | b 1:0+20 | e 2:0+60 | f 3:0+50"},
      {"forced, avoided around the box it is in",
      R"(<div id=s class=m style="height:20px"></div><div id=p style="break-inside:avoid"><div id=w><div id=a class=m
      style="height:20px"></div><div id=b class=m style="height:20px;break-before:column"></div></div></div><div id=e class=m
      style="height:20px"></div>)",
          "s 0:0+20 | p 0:20+80 1:0+20 | w 0:20+80 1:0+20 | a 0:20+20 | b 1:0+20 | e 1:20+20"},
      {"empty, then a point inside",
      R"(<div id=g></div><div id=p><div id=a class=m style="height:40px"></div><div id=b class=m style="height:40px"></div></div><div
      id=e class=m style="height:50px;break-before:avoid"></div>)",
          "g 0:0+0 | p 0:0+100 1:0+40 | a 0:0+40 | b 1:0+40 | e 1:40+50"},
      {"empty, then a point inside, edges",
      R"(<div id=g></div><div id=p style="border-bottom:20px solid"><div id=a class=m style="height:40px"></div><div id=b class=m
      style="height:50px"></div></div>)",
          "g 0:0+0 | p 0:0+100 1:0+70 | a 0:0+40 | b 1:0+50"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// CSS Fragmentation 3, 5.2 truncates the margins that adjoin the break. The break is inside a box that ends past the column's end
// while its content goes on, and a formatting context root of no height is between the break and the margin after it. Both browsers.
TEST(FragmentBreak, MarginsThatDoNotAdjoinTheBreakAreKept) {
  compare({"its own end margin",
      R"(<div id=p style="border-top:20px solid;max-height:10px"><div id=q style="margin-bottom:40px;max-height:50px"><div id=c class=m
      style="margin-top:40px;height:70px"></div><div id=e class=m style="height:100px"></div></div><div id=f class=m
      style="height:30px"></div></div>)", "p 0:0+30 1:0+0 | q 0:60+50 1:0+0 | c 0:60+70 | e 1:0+100 | f 1:40+30"});
  compare({"the start margin of what follows",
      R"(<div id=a class=m style="height:50px"></div><div id=p style="border-top:5px solid;height:0"><div id=q style="max-height:50px"><div
      id=c class=m style="height:70px"></div><div id=e class=m style="height:30px"></div></div><div id=f class=m
      style="margin-top:10px;height:5px"></div></div>)",
      "a 0:0+50 | p 0:50+5 1:0+0 | q 0:55+50 1:0+0 | c 0:55+70 | e 1:0+30 | f 1:10+5"});
  compare({"after a box that ends at the end, truncated",
      R"(<div id=a class=m style="height:50px"></div><div id=q style="max-height:50px;margin-bottom:10px"><div id=c class=m
      style="height:70px"></div><div id=e class=m style="height:30px"></div></div><div id=f class=m style="height:5px"></div>)",
      "a 0:0+50 | q 0:50+50 1:0+0 | c 0:50+70 | e 1:0+30 | f 1:0+5"});
  compare({"after a formatting context root of no height",
      R"(<div id=a class=m style="height:120px"></div><div id=b style="display:flow-root;margin-bottom:5px"></div><div id=z class=m
      style="height:10px"></div>)", "a 0:0+120 | b 1:0+0 | z 1:5+10"});
}

TEST(FragmentBreak, WhatABreakPointIsWorth) {
  compare({"margins to come settle where the first child starts",
      R"(<div id=a class=m style="height:100px"></div><div id=b style="margin-top:5px"><div id=c class=m
      style="height:0;margin-bottom:-10px"></div></div>)", "a 0:0+100 | b 0:95+0 | c 0:95+0"});
  compare({"a gap is up to the last margin's edge",
      R"(<div id=a class=m style="height:50px;margin-bottom:-10px"></div><div id=b style="margin-top:5px;border-bottom:10px
      solid;height:50px;display:flow-root"><div id=c class=m style="margin-top:25px;margin-bottom:-10px;height:30px"></div></div>)",
      "a 0:0+50 | b 0:45+50 1:0+10 | c 0:70+30"});
  /* After an empty box at the start: CSS Fragmentation 3 leaves open whether that is worth a break, and Chromium takes it. */
  compare({"a break after an empty box, for end edges with no room",
      R"(<div id=p style="border-bottom:20px solid"><div id=b></div><div id=c class=m style="height:90px"></div></div>)",
      "p 0:0+100 1:0+100 2:0+20 | b 0:0+0 | c 1:0+90"});
  compare({"for an avoided break",
      R"(<div id=p><div id=b></div><div id=c class=m style="height:90px"></div><div id=z class=m
      style="height:30px;break-before:avoid"></div></div>)", "p 0:0+100 1:0+100 2:0+30 | b 0:0+0 | c 1:0+90 | z 2:0+30"});
  compare({"and where only what overflows the next box goes on",
      R"(<div id=p><div id=b></div><div id=c style="height:90px"><div id=e style="height:120px"></div></div><div id=z class=m
      style="height:30px;break-before:avoid"></div></div>)",
      "p 0:0+100 1:0+100 2:0+30 | b 0:0+0 | c 1:0+90 2:0+0 | e 1:0+100 2:0+20 | z 2:0+30"});
  compare({"but not where the next box itself breaks",
      R"(<div id=p><div id=b></div><div id=c style="break-inside:avoid"><div id=e class=m style="height:90px"></div><div id=f class=m
      style="height:30px"></div></div></div>)", "p 0:0+100 1:0+30 | b 0:0+0 | c 0:0+100 1:0+30 | e 0:0+90 | f 1:0+30"});
  compare({"one in a flow that ended gives what follows no room",
      R"(<div id=a style="max-height:50px"><div id=b class=m style="height:60px"></div><div id=c class=m style="height:50px"></div><div id=d
      class=m style="height:5px"></div></div><div id=e style="border-top:20px solid"><div id=f class=m
      style="margin-top:25px;height:70px"></div></div>)",
      "a 0:0+50 1:0+0 | b 0:0+60 | c 1:0+50 | d 1:50+5 | e 1:0+100 2:0+70 | f 2:0+70"});
  compare({"one in a child of a given height leaves it as long as it was",
      R"(<div id=p><div id=q style="height:90px"><div id=a class=m style="height:20px"></div><div id=b class=m style="height:20px"></div></div><div
      id=z class=m style="height:30px;break-before:avoid"></div></div>)", "p 0:0+100 1:0+30 | q 0:0+90 | a 0:0+20 | b 0:20+20 | z 1:0+30"});
  compare({"and so in one whose max-height is met",
      R"(<div id=p><div id=q style="max-height:90px"><div id=a class=m style="height:50px"></div><div id=b class=m style="height:40px"></div></div><div
      id=z class=m style="height:30px;break-before:avoid"></div></div>)", "p 0:0+100 1:0+30 | q 0:0+90 | a 0:0+50 | b 0:50+40 | z 1:0+30"});
  compare({"but not where it is not",
      R"(<div id=p><div id=q style="max-height:150px"><div id=a class=m style="height:50px"></div><div id=b class=m style="height:40px"></div></div><div
      id=z class=m style="height:30px;break-before:avoid"></div></div>)", "p 0:0+100 1:0+70 | q 0:0+100 1:0+40 | a 0:0+50 | b 1:0+40 | z 1:40+30"});
}

// Neither browser goes back into a child that itself goes on from an earlier fragmentainer, and so takes an avoided break after it,
// against 4.4. For end edges with no room, before which no break is allowed at all, the text decides: Chromium breaks there, and
// Firefox lets them overflow.
TEST(FragmentBreak, ABreakPointInAChildThatGoesOn) {
  compare({"an avoided break after it",
      R"(<div id=p><div id=q><div id=s class=m style="height:100px"></div><div id=a class=m style="height:50px"></div><div id=b class=m
      style="height:50px"></div></div><div id=z class=m style="height:30px;break-before:avoid"></div></div>)",
      "p 0:0+100 1:0+100 2:0+30 | q 0:0+100 1:0+100 | s 0:0+100 | a 1:0+50 | b 1:50+50 | z 2:0+30"});
  compare({"end edges after it",
      R"(<div id=p style="border-bottom:20px solid"><div id=q><div id=s class=m style="height:100px"></div><div id=a class=m style="height:50px"></div><div
      id=b class=m style="height:50px"></div></div></div>)",
      "p 0:0+100 1:0+100 2:0+70 | q 0:0+100 1:0+100 2:0+50 | s 0:0+100 | a 1:0+50 | b 2:0+50"});
}

// Pages that web-platform-tests has under css/css-break and that Chromium and Firefox both pass, and the geometry both give.
TEST(FragmentBreak, WhatBothBrowsersPassOfWebPlatformTests) {
  const struct {
    int32_t high;
    Probe probe;
  } pages[] = {
      {110, {"break-between-avoid-005", R"(<style>.q{height:50px;break-inside:avoid}</style><div id=a class=q></div><div id=b class=q
          style="break-after:column"></div><div id=c class=q style="break-before:avoid"></div><div id=d class=q></div>)",
          "a 0:0+50 | b 0:50+50 | c 1:0+50 | d 1:50+50"}},
      {110, {"break-between-avoid-006", R"(<style>.q{height:50px;break-inside:avoid}</style><div id=a class=q></div><div id=e><div><div id=b
          class=q style="break-after:column"></div></div></div><div id=f><div><div id=c class=q
          style="break-before:avoid"></div></div></div><div id=d class=q></div>)",
          "a 0:0+50 | e 0:50+50 | b 0:50+50 | f 1:0+50 | c 1:0+50 | d 1:50+50"}},
      {100, {"break-between-avoid-008", R"(<div id=p style="break-inside:avoid"><div id=a class=m style="height:50px"></div><div id=b class=m
          style="height:50px"></div></div><div id=c class=m style="break-before:avoid;height:100px"></div>)",
          "p 0:0+100 | a 0:0+50 | b 0:50+50 | c 1:0+100"}},
      {100, {"tall-break-inside-avoid-at-start", R"(<div id=e></div><div id=p style="break-inside:avoid;height:200px"></div>)",
          "e 0:0+0 | p 0:0+100 1:0+100"}},
      {100, {"forced-break-at-fragmentainer-start-001", R"(<div id=e><div id=p style="break-before:column;height:200px"></div></div>)",
          "e 0:0+100 1:0+100 | p 0:0+100 1:0+100"}},
      {100, {"trailing-child-margin-000", R"(<div id=e style="display:flow-root"><div id=a style="height:70px;margin-bottom:50px"></div></div><div
          id=b style="break-before:column;height:100px"></div>)",
          "e 0:0+100 | a 0:0+70 | b 1:0+100"}},
      {100, {"trailing-child-margin-001", R"(<div id=e style="display:flow-root"><div id=a style="height:70px;margin-bottom:50px"></div><div
          id=b style="height:100px"></div></div>)",
          "e 0:0+100 1:0+100 | a 0:0+70 | b 1:0+100"}},
      {100, {"margin-at-break-001", R"(<div id=a style="height:70px"><div id=b style="height:150px"></div></div><div id=c><div id=d
          style="margin-top:60px"><div id=e style="height:50px"></div><div id=f style="height:50px"></div></div></div>)",
          "a 0:0+70 1:0+0 | b 0:0+100 1:0+50 | c 1:0+100 | d 1:0+100 | e 1:0+50 | f 1:50+50"}},
      {60, {"monolithic-overflow-001", R"(<div id=p style="height:100px"><div id=a class=m style="height:100px"></div></div>)",
          "p 0:0+100 | a 0:0+100"}},
      {60, {"monolithic-overflow-002", R"(<div id=p><div id=a class=m style="height:100px"></div></div>)", "p 0:0+100 | a 0:0+100"}},
      {60, {"monolithic-overflow-003", R"(<div id=p style="height:200px"><div id=a class=m style="height:100px"></div><div id=b class=m
          style="height:100px"></div></div>)", "p 0:0+100 1:0+100 | a 0:0+100 | b 1:0+100"}},
      {60, {"monolithic-overflow-004", R"(<div id=p><div id=a class=m style="height:100px"></div><div id=b class=m
          style="height:100px"></div></div>)", "p 0:0+100 1:0+100 | a 0:0+100 | b 1:0+100"}},
      {60, {"monolithic-overflow-005", R"(<div id=p style="height:100px"><div id=a class=m style="height:300px"></div><div id=b class=m
          style="height:100px"></div></div>)", "p 0:0+100 1:0+0 | a 0:0+300 | b 1:0+100"}},
      {60, {"monolithic-overflow-006", R"(<div id=p style="height:150px"><div id=a class=m style="height:100px"></div><div id=b
          style="height:60px"><div id=c style="height:50px"></div><div id=d style="height:10px"></div></div></div>)",
          "p 0:0+100 1:0+50 | a 0:0+100 | b 1:0+60 | c 1:0+50 | d 1:50+10"}},
      {50, {"monolithic-with-overflow", R"(<div id=a style="height:50px"></div><div id=b class=m style="height:0"><div id=c
          style="height:25px"></div><div id=d style="height:25px"></div></div><div id=e class=m style="height:100px"></div>)",
          "a 0:0+50 | b 0:50+0 | c 0:50+25 | d 0:75+25 | e 1:0+100"}},
  };
  for (const auto & [high, probe] : pages) {
    compare(probe, high);
  }
}

// What a fragmentation root that balances is told: the tallest piece no break may divide, how much room something further in
// lacked, and how good the break taken is.
TEST(FragmentBreak, WhatBalancingIsTold) {
  const struct {
    const char * body;
    double tallest, shortage;
    GLAY_BreakAppeal appeal;
  } kinds[] = {
      {R"(<div class=m style="height:70px"></div><div class=m style="height:50px"></div>)", 70, 20, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div class=m style="height:70px"></div><div class=m style="height:50px"></div><div class=m style="height:31px"></div>)", 70, 20,
          GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div style="height:130px"></div>)", 0, 30, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div style="height:130px;break-inside:avoid"></div>)", 100, 30, GLAY_BREAK_APPEAL_AVOIDED},
      {R"(<div class=m style="height:300px"></div><div class=m style="height:50px"></div>)", 300, 200, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div class=m style="height:60px"></div><div class=m style="height:50px;break-before:avoid"></div>)", 60, 10, GLAY_BREAK_APPEAL_AVOIDED},
      {R"(<div style="break-inside:avoid"><div class=m style="height:30px"></div><div class=m style="height:30px"></div></div><div class=m
          style="height:50px"></div>)", 60, 10, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div style="border-top:60px solid"><div style="height:80px"></div></div>)", 60, 40, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div style="border-bottom:7px solid"><div class=m style="height:97px"></div></div>)", 97, 4, GLAY_BREAK_APPEAL_LAST_RESORT},
      {R"(<div class=m style="height:20px"></div><div style="border-bottom:7px solid"><div class=m style="height:77px"></div></div>)", 20, 4,
          GLAY_BREAK_APPEAL_PERFECT},
      /* (the last line is trimmed for the break, which was taken where it was not: 85px and 18px in 100px. A line alone is trimmed on both sides.) */
      {R"(<div style="line-height:30px;orphans:1;widows:1;text-box:trim-both text;box-decoration-break:clone"><div>aa<br>aa<br>aa</div><div
          class=m style="height:18px"></div></div>)", 20, 3, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div style="line-height:30px;text-box:trim-start text"><div>aa</div><div class=m style="height:90px"></div></div>)", 25, 15,
          GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div style="line-height:30px;orphans:1;widows:1;text-box:trim-end text;box-decoration-break:clone">aa<br>aa<br>aa<br>aa</div>)", 25, 15,
          GLAY_BREAK_APPEAL_PERFECT},
      /* (the lines of a formula, 30px each) */
      {R"(<math><mn>1</mn><mo linebreak=newline>+</mo><mo linebreak=newline>+</mo><mo linebreak=newline>+</mo></math>)", 30, 20, GLAY_BREAK_APPEAL_PERFECT},
      {R"(<div class=m style="height:20px"></div><math><mn>1</mn><mo linebreak=newline>+</mo><mo linebreak=newline>+</mo><mo
          linebreak=newline>+</mo></math>)", 30, 10, GLAY_BREAK_APPEAL_PERFECT},
  };
  for (const auto & k : kinds) {
    Flow f(k.body, "math, math * { display: block math; font: 30px/1 Ahem }", "", nullptr, GLAY_MATH_EXTENSION_LINEBREAK);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.body;
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(b.pieces[0]);
    EXPECT_EQ(glay_unit_to_raw(o->tallest_unbreakable) / 64.0, k.tallest) << k.body;
    EXPECT_TRUE(o->has_shortage) << k.body;
    EXPECT_EQ(glay_unit_to_raw(o->shortage) / 64.0, k.shortage) << k.body;
    EXPECT_EQ(o->break_appeal, k.appeal) << k.body;
    EXPECT_FALSE(glay_layout_result_outputs(b.pieces.back())->has_shortage) << k.body;
  }
}

TEST(FragmentBreak, BoxesAreBrokenAsChromiumBreaksThem) {
  for (const Probe & k : kProbes) {
    compare(k);
  }
}

// ---- pages by the hundred ----

// A page of nested boxes with heights, margins and borders; with `forced`, breaks.
std::string page_of(std::mt19937 & rng, bool forced, bool fractions = false) {
  auto one = [&](std::initializer_list<const char *> of) { return std::string(*(of.begin() + rng() % of.size())); };
  auto chance = [&](unsigned percent) { return rng() % 100 < percent; };
  const char * next = "sabcdefpyz";
  std::function<std::string(int)> box = [&](int depth) -> std::string {
    if (!*next) {
      return "";
    }
    std::string out = std::string("<div id=") + *next++, style, tail = fractions ? ".3px" : "px";
    for (const char * side : {"top", "bottom"}) {
      if (chance(25)) {
        style += std::string("margin-") + side + ":" + one({"-10", "5", "10", "25", "40"}) + "px;";
      }
    }
    if (forced && chance(12)) {
      style += one({"break-before:column;", "break-after:column;"});
    }
    if (depth < 3 && chance(50)) {
      for (const char * side : {"top", "bottom"}) {
        if (chance(30)) {
          style += std::string("border-") + side + ":" + one({"5", "10", "20"}) + "px solid;";
        }
      }
      if (chance(35)) {
        style += "height:" + one({"10", "30", "50", "80", "120", "160", "260"}) + tail + ";";
      }
      else if (chance(20)) {
        style += "max-height:" + one({"10", "50", "120"}) + tail + ";";
      }
      else if (chance(20)) {
        style += "min-height:" + one({"10", "50", "120"}) + tail + ";";
      }
      if (chance(10)) {
        style += "display:flow-root;";
      }
      out += " style=\"" + style + "\">";
      for (unsigned k = rng() % 4; k; k--) {
        out += box(depth + 1);
      }
      return out + "</div>";
    }
    return out + " class=m style=\"" + style + "height:" + one({"0", "5", "10", "20", "30", "40", "50", "60", "70", "90", "100"}) + tail +
        "\"></div>";
  };
  std::string all;
  while (*next) {
    all += box(0);
  }
  return all;
}

std::string all_of(const Flow & f, const Broken & b) {
  std::string out;
  for (const auto & [id, where] : rects(f, b)) {
    out += id + " " + where + " | ";
  }
  return out + std::to_string(b.pieces.size());
}

// Self-check: with room for all of it, being in a fragmentainer changes nothing.
TEST(FragmentBreak, OneFragmentainerTallEnoughEqualsNone) {
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  for (unsigned seed = 0; seed < 120; seed++) {
    std::mt19937 rng(seed);
    const std::string body = page_of(rng, false, seed % 2);
    Flow f(body), g(body);
    const Broken a = lay(f, none), b = lay(g, high_of(100000 * 64));
    ASSERT_EQ(all_of(f, a), all_of(g, b)) << seed << " " << body;
    // And exactly enough, for whatever overflows and the last margins too.
    int32_t high = glay_unit_to_raw(glay_fragment_size(glay_layout_result_fragment(a.pieces[0])).block_size);
    for (const auto & [id, where] : rects(f, a)) {
      const size_t plus = where.find('+');
      high = std::max(high, static_cast<int32_t>((std::stod(where.substr(2)) + std::stod(where.substr(plus + 1))) * 64));
    }
    const Broken c = lay(g, high_of(high));
    ASSERT_EQ(all_of(f, a), all_of(g, c)) << seed << " " << body;
  }
}

// The same of clamped, aligned, cloned, fitted and lettered boxes, and of lines.
TEST(FragmentBreak, OneFragmentainerTallEnoughEqualsNoneForEveryKindOfBox) {
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  for (unsigned seed = 0; seed < 120; seed++) {
    std::mt19937 rng(seed);
    Parts of(rng);
    for (std::string & c : of.cls) {
      c = c == "ab" ? "" : c; // (a forced break)
    }
    const std::string body = of.body();
    Flow f(body, Parts::sheet()), g(body, Parts::sheet());
    const Broken a = lay(f, none), b = lay(g, high_of(100000 * 64));
    ASSERT_EQ(b.result, GLAY_OK) << b.field;
    ASSERT_EQ(all_of(f, a), all_of(g, b)) << seed << " " << body;
  }
}

// What a clamp point hides is laid out all the same, also where there are more lines than the fragmentainer holds.
TEST(FragmentBreak, HiddenLinesAreLaidOut) {
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  Flow f("<div id=p style=\"continue:collapse;max-lines:3\">" + times("aa<br>", 19) + "<span id=z>aa</span></div>");
  EXPECT_EQ(all_of(f, lay(f, high_of(100 * 64))), all_of(f, lay(f, none)));
}

// Whether a box begins where the fragmentainer does decides how its first line is trimmed, so what it keeps is of one of the two.
TEST(FragmentBreak, KeptTrimmedLinesAreOfTheirPlace) {
  const std::string bodies[] = {
      "<div id=p style=\"line-height:30px;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=e><div id=a>aa</div></div><div id=z>aa</div></div>",
      "<div id=p style=\"line-height:30px;text-box:trim-both text;box-decoration-break:clone\"><div id=s style=\"overflow:auto\">aa<br>aa<br>aa</div><div id=e style=\"overflow:auto\"><div id=a>aa</div></div><div id=z>aa</div></div>",
      "<div id=p style=\"line-height:30px;text-box:trim-both text;box-decoration-break:clone\"><div id=s>aa<br>aa<br>aa</div><div id=e><div id=a style=\"overflow:auto\">aa</div></div><div id=z>aa</div></div>",
  };
  for (const std::string & body : bodies) {
    Flow warm(body);
    for (int32_t high : {100, 1000, 100, 1000}) {
      Flow cold(body);
      EXPECT_EQ(all_of(warm, lay(warm, high_of(high * 64))), all_of(cold, lay(cold, high_of(high * 64)))) << high << " " << body;
    }
  }
}

// What a box keeps from one layout to the next answers another fragmentainer only where that gives the same.
TEST(FragmentBreak, KeptAnswersEqualFreshOnes) {
  size_t reused = 0, asked = 0;
  for (unsigned seed = 0; seed < 60; seed++) {
    std::mt19937 rng(seed + 1000);
    const std::string body = page_of(rng, true);
    Flow warm(body);
    for (int32_t high : {100, 230, 90, 1000, 1010, 35, 100}) {
      Flow cold(body);
      const Broken a = lay(warm, high_of(high * 64)), b = lay(cold, high_of(high * 64));
      ASSERT_EQ(a.result, GLAY_OK) << a.field;
      ASSERT_EQ(all_of(warm, a), all_of(cold, b)) << seed << " " << high << " " << body;
    }
    // A little more room than it needs, where nothing forces a break, is the same answer, and not asked for again.
    std::mt19937 again(seed + 1000);
    Flow loose(page_of(again, false));
    const Broken a = lay(loose, high_of(5000 * 64)), b = lay(loose, high_of(5001 * 64));
    const GLAY_Fragment * one = glay_layout_result_fragment(a.pieces[0]), * two = glay_layout_result_fragment(b.pieces[0]);
    asked += glay_fragment_child_count(one);
    for (size_t i = 0; i < glay_fragment_child_count(one); i++) {
      reused += glay_fragment_child(one, i) == glay_fragment_child(two, i);
    }
  }
  EXPECT_GE(reused * 20, asked * 19); // (not one that begins with an empty box: whether a break may follow that depends on where it is)
  EXPECT_GT(asked, 150u);
}

int32_t total(const Flow & f, const Broken & b, const char * id) {
  std::istringstream in(rects(f, b)[id]);
  std::string word;
  double all = 0;
  while (in >> word) {
    all += std::stod(word.substr(word.find('+') + 1));
  }
  return static_cast<int32_t>(all * 64);
}

// Progress is a fraction of the size, kept as an exact pair (CSS Fragmentation 3, 5.1).
TEST(FragmentBreak, PiecesAddUpToTheSize) {
  for (int32_t high = 1000; high < 3000; high += 97) {
    Flow f(R"(<div id=a style="height:333.34px"></div><div id=b style="height:250.02px;border-top:3px solid"><div id=c class=m
        style="height:7px"></div></div><div id=d style="min-height:123.45px"></div>)");
    const Broken b = lay(f, high_of(high));
    ASSERT_EQ(b.result, GLAY_OK);
    EXPECT_EQ(total(f, b, "a"), 21333) << high;
    EXPECT_EQ(total(f, b, "b"), 16001 + 3 * 64) << high;
    EXPECT_EQ(total(f, b, "d"), 7900) << high;
    // Heights that differ from one fragmentainer to the next change nothing in that.
    Rooms in;
    in.high = [high](size_t i) { return high + static_cast<int32_t>(i * 777 % 1999); };
    const Broken c = lay(f, in);
    EXPECT_EQ(total(f, c, "a"), 21333) << high;
    EXPECT_EQ(total(f, c, "b"), 16001 + 3 * 64) << high;
  }
}

TEST(FragmentBreak, ProgressNeverGoesBackWhereTheSizeChanges) {
  // The height follows the width: 200 at 100 wide, of which half is laid out; then half of what it is at the next width.
  Flow f(R"(<div id=a style="aspect-ratio:1/2"></div><div id=z class=m style="height:5px"></div>)");
  for (int32_t second : {10, 50, 100, 150, 400}) {
    Rooms in;
    in.width = [second](size_t i) { return (i ? second : 100) * 64; };
    const Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << b.field;
    int32_t before = 0;
    for (size_t i = 0; i < b.pieces.size(); i++) {
      if (const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(b.pieces[i]))) {
        const int32_t now = glay_unit_to_raw(glay_break_token_consumed_block_size(t));
        EXPECT_GT(now, before) << second;
        before = now;
      }
    }
    EXPECT_EQ(total(f, b, "a"), (100 + second) * 64) << second;
  }
}

// ---- forced breaks ----

TEST(FragmentBreak, AForcedBreakIsOfTheContextsTheBoxIsIn) {
  const uint8_t page = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), column = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN);
  const struct {
    const char * value;
    GLAY_FragmentationKind kind;
    uint8_t enclosing;
    uint8_t force; // 0: no break
    uint8_t side;
  } rows[] = {
      {"column", GLAY_FRAGMENTATION_COLUMN, 0, column, 0},
      {"column", GLAY_FRAGMENTATION_PAGE, 0, 0, 0},
      {"column", GLAY_FRAGMENTATION_COLUMN, page, column, 0},
      {"page", GLAY_FRAGMENTATION_COLUMN, 0, 0, 0},
      {"page", GLAY_FRAGMENTATION_PAGE, 0, page, 0},
      {"page", GLAY_FRAGMENTATION_COLUMN, page, page, 0},
      {"left", GLAY_FRAGMENTATION_COLUMN, page, page, GLAY_BREAK_SIDE_LEFT},
      {"left", GLAY_FRAGMENTATION_COLUMN, 0, 0, 0},
      {"right", GLAY_FRAGMENTATION_PAGE, 0, page, GLAY_BREAK_SIDE_RIGHT},
      {"recto", GLAY_FRAGMENTATION_PAGE, 0, page, GLAY_BREAK_SIDE_RECTO},
      {"verso", GLAY_FRAGMENTATION_PAGE, 0, page, GLAY_BREAK_SIDE_VERSO},
      {"avoid", GLAY_FRAGMENTATION_PAGE, 0, 0, 0},
      {"region", GLAY_FRAGMENTATION_PAGE, column, 0, 0},
  };
  for (const auto & row : rows) {
    for (const char * where : {"<div id=a class=m style=\"height:20px;break-after:%\"></div><div id=b class=m style=\"height:20px\"></div>",
             "<div id=a class=m style=\"height:20px\"></div><div id=c><div id=d><div id=b class=m style=\"height:20px;break-before:%\"></div></div></div>"}) {
      std::string body = where;
      body.replace(body.find('%'), 1, row.value);
      Flow f(body);
      Rooms in;
      in.kind = row.kind;
      in.enclosing = row.enclosing;
      const Broken b = lay(f, in);
      ASSERT_EQ(b.result, GLAY_OK) << b.field;
      ASSERT_EQ(b.pieces.size(), row.force ? 2u : 1u) << row.value << " " << row.kind;
      if (row.force) {
        // What was asked for gets out to the token of the flow's root, for the contexts outside to read.
        const GLAY_BreakWish w = glay_break_token_wish(token_of(b, 0));
        EXPECT_EQ(glay_break_token_cause(token_of(b, 0)), GLAY_BREAK_CAUSE_FORCED);
        EXPECT_EQ(w.force, row.force) << row.value;
        EXPECT_EQ(w.side, row.side) << row.value;
      }
    }
  }
}

TEST(FragmentBreak, TheLastSideNamedCounts) {
  Flow f(R"(<div id=s><div id=a class=m style="height:20px;break-after:left"></div></div><div id=c style="break-before:recto"><div id=b
      class=m style="height:20px;break-before:verso"></div></div>)");
  Rooms in;
  in.kind = GLAY_FRAGMENTATION_PAGE;
  const Broken b = lay(f, in);
  ASSERT_EQ(b.pieces.size(), 2u);
  EXPECT_EQ(glay_break_token_wish(token_of(b, 0)).side, GLAY_BREAK_SIDE_VERSO);
}

// `page` (CSS Paged Media 3, 7.1), as Chromium has it but where the comment says so.
TEST(FragmentBreak, PagesAreNamedByTheBoxesThatMeet) {
  const std::string css = ".m{height:20px} .a{page:a} .b{page:b}";
  const struct {
    const char * what;
    std::string body, want;
  } rows[] = {
      {"names that differ", "<div id=p class='m a'></div><div id=q class='m b'></div><div id=r class='m b'></div>", "p 0:0+20 | q 1:0+20 | r 1:20+20"},
      {"case counts", "<div id=p class='m a'></div><div id=q class=m style='page:A'></div>", "p 0:0+20 | q 1:0+20"},
      {"but not of auto", "<div id=p class=m></div><div id=q class=m style='page:AUTO'></div>", "p 0:0+20 | q 0:20+20"},
      {"a name and none", "<div id=p class=m></div><div id=q class='m a'></div><div id=r class=m></div>", "p 0:0+20 | q 1:0+20 | r 2:0+20"},
      {"auto is what is round it", "<div class=a><div id=p class='m a'></div><div id=q class=m></div><div id=r class='m b'></div></div>",
          "p 0:0+20 | q 0:20+20 | r 1:0+20"},
      {"from first and last children", "<div class=b><div id=p class='m a'></div></div><div class=b><div class=b><div id=q class='m a'></div></div></div>",
          "p 0:0+20 | q 0:20+20"},
      {"under padding too", "<div id=p class=m></div><div id=c style='padding-top:10px'><div id=q class='m a'></div></div>", "p 0:0+20 | c 1:0+30 | q 1:10+20"},
      {"one that is avoided", "<div id=p class=m style='break-after:avoid'></div><div id=q class='m a'></div>", "p 0:0+20 | q 1:0+20"},
      {"an empty box", "<div class=a id=p></div><div id=q class=m></div>", "p 0:0+0 | q 1:0+20"},
      {"not a float or a positioned box", "<div id=p class=m></div><div id=q class=m><span class=a style='display:inline-block'>x</span></div>",
          "p 0:0+20 | q 0:20+20"},
      {"a scroll container", "<div id=p class=m></div><div style='overflow:hidden'><div id=q class='m a'></div></div>", "p 0:0+20 | q 1:0+20"},
      /* The text excepts nothing (Firefox; Chromium does not look into a box of size containment). */
      {"what is not divided", "<div id=p class=m></div><div id=c style='contain:size;height:40px'><div id=q class='m a'></div><div id=r class='m b'></div></div>",
          "p 0:0+20 | c 1:0+40 | q 1:0+20 | r 1:20+20"},
      /* `page` applies to no item (Firefox; the items' names count in Chromium). */
      {"flex items", "<div id=p class=m></div><div style='display:flex;flex-direction:column'><div id=q class='m a'></div><div id=r class='m b'></div></div>",
          "p 0:0+20 | q 0:20+20 | r 0:40+20"},
      {"but blocks in one", "<div style='display:flex'><div><div id=q class='m a'></div><div id=r class='m b'></div></div></div>", "q 0:0+20 | r 1:0+20"},
      {"the container", "<div id=p class=m></div><div class=a style='display:flex'><div id=q class=m></div></div>", "p 0:0+20 | q 1:0+20"},
      {"rows", "<table style='border-spacing:0' cellpadding=0><tr id=p style='height:20px'><td><tr id=q class=a style='height:20px'><td><tr id=r class=a style='height:20px'><td></table>",
          "p 0:0+20 | q 1:0+20 | r 1:20+20"},
      {"row groups", "<table style='border-spacing:0' cellpadding=0><tbody class=a><tr id=p style='height:20px'><td><tbody><tr id=q style='height:20px'><td></table>",
          "p 0:0+20 | q 1:0+20"},
      {"a table by its first row", "<div id=p class=m></div><table style='border-spacing:0' cellpadding=0><tr id=q class=a style='height:20px'><td></table>",
          "p 0:0+20 | q 1:0+20"},
      {"but no cell", "<div id=p class=m></div><table style='border-spacing:0' cellpadding=0><tr id=q><td><div id=r class='m a'></div></table>",
          "p 0:0+20 | q 0:20+20 | r 0:20+20"},
      {"blocks in a cell", "<table style='border-spacing:0' cellpadding=0><tr><td><div id=q class='m a'></div><div id=r class='m b'></div></table>",
          "q 0:0+20 | r 1:0+20"},
  };
  for (const auto & row : rows) {
    Flow f(row.body, css);
    Rooms in;
    in.kind = GLAY_FRAGMENTATION_PAGE;
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << row.what << b.field;
    EXPECT_TRUE(b.refused.empty()) << row.what << ": " << b.refused[0];
    EXPECT_EQ(shown(f, b, row.want), row.want) << row.what;
    // No page break is in a column.
    in.kind = GLAY_FRAGMENTATION_COLUMN;
    EXPECT_EQ(lay(f, in).pieces.size(), 1u) << row.what;
  }
}

// `break-before` applies to block-level boxes.
TEST(FragmentBreak, AnInlineBlockHandsOutNoBreak) {
  Flow f("<div id=a class=m style='height:20px'></div><div id=b><span style='display:inline-block;break-before:column;height:20px;width:20px'></span></div>");
  EXPECT_EQ(lay(f).pieces.size(), 1u);
}

// ---- tokens ----

TEST(FragmentBreak, WhatOverflowsABoxGoesOnBesideWhatFollowsIt) {
  Flow f(R"(<div id=d style="height:50px"><div id=a class=m style="height:90px"></div><div id=b class=m style="height:60px"></div></div>
      <div id=e class=m style="height:40px"></div><div id=y class=m style="height:70px"></div>)");
  const Broken b = lay(f);
  const char * want = "d 0:0+50 1:0+0 | a 0:0+90 | b 1:0+60 | e 0:50+40 | y 1:0+70";
  EXPECT_EQ(shown(f, b, want), want);
  const GLAY_BreakToken * t = token_of(b, 0);
  ASSERT_EQ(glay_break_token_child_count(t), 2u);
  EXPECT_TRUE(glay_break_token_ended(glay_break_token_child(t, 0))); // the parallel flow first
  EXPECT_FALSE(glay_break_token_before(glay_break_token_child(t, 0)));
  EXPECT_TRUE(glay_break_token_before(glay_break_token_child(t, 1))); // and the box's own last
  EXPECT_FALSE(glay_break_token_ended(t));
  EXPECT_FALSE(glay_break_token_finished(t));
}

TEST(FragmentBreak, FragmentsSayWhichPartTheyAre) {
  Flow f(R"(<div id=d style="height:250px"></div>)");
  const Broken b = lay(f);
  ASSERT_EQ(b.pieces.size(), 3u);
  EXPECT_EQ(glay_unit_to_raw(glay_break_token_consumed_block_size(token_of(b, 0))), 100 * 64);
  EXPECT_EQ(glay_unit_to_raw(glay_break_token_consumed_block_size(token_of(b, 1))), 200 * 64);
  const GLAY_BreakToken * d = glay_break_token_child(token_of(b, 0), 0);
  EXPECT_TRUE(glay_break_token_finished(d)); // only the rest of its own size is left
  EXPECT_FALSE(glay_break_token_ended(d));
}

// ---- limits ----

TEST(FragmentBreak, AFragmentainerIsAtLeastOnePixelHigh) {
  Flow f(R"(<div id=d style="height:30px"></div>)");
  for (int32_t high : {0, -640, 1, 64}) {
    const Broken b = lay(f, high_of(high));
    ASSERT_EQ(b.result, GLAY_OK);
    EXPECT_EQ(b.pieces.size(), 30u) << high;
  }
}

TEST(FragmentBreak, FragmentainersAreLimited) {
  Flow f(R"(<div id=d style="height:1000px"></div>)");
  Rooms in;
  in.most = 9;
  Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_ERR_LIMIT);
  EXPECT_EQ(b.field, "max_fragmentainers");
  in.most = 10;
  EXPECT_EQ(lay(f, in).result, GLAY_OK);
}

// Tables that no break may divide, as both browsers place them. A table is two boxes of one element, its wrapper and its grid.
TEST(FragmentBreak, ATableThatStaysWhole) {
  const Probe rows[] = {
      {"one that cuts its overflow",
      R"(<div id=s class=m style="height:50px"></div><table id=a style="border-spacing:0;overflow:hidden"><tr><td
      style="padding:0;height:30px;width:20px"></td></tr><tr><td style="padding:0;height:30px;width:20px"></td></tr><tr><td
      style="padding:0;height:30px;width:20px"></td></tr></table><div id=e class=m style="height:20px"></div>)",
          "s 0:0+50 | a 1:0+90 1:0+90 | e 2:0+20"},
      {"one in a line",
      R"(<div id=s class=m style="height:80px"></div><div id=p><table id=a
      style="border-spacing:0;display:inline-table;vertical-align:top"><td
      style="padding:0;height:40px;width:20px"></td></table></div><div id=e class=m style="height:20px"></div>)",
          "s 0:0+80 | p 1:0+40 | a 1:0+40 1:0+40 | e 1:40+20"},
      {"of several rows, in a line",
      R"(<div id=s class=m style="height:50px"></div><div id=p><table id=a
      style="border-spacing:0;display:inline-table;vertical-align:top"><tr><td
      style="padding:0;height:30px;width:20px"></td></tr><tr><td style="padding:0;height:30px;width:20px"></td></tr><tr><td
      style="padding:0;height:30px;width:20px"></td></tr></table></div><div id=e class=m style="height:20px"></div>)",
          "s 0:0+50 | p 1:0+90 | a 1:0+90 1:0+90 | e 2:0+20"},
      {"taller than its column, in a line",
      R"(<div id=s class=m style="height:20px"></div><div id=p><table id=a
      style="border-spacing:0;display:inline-table;vertical-align:top"><td
      style="padding:0;height:120px;width:20px"></td></table></div><div id=e class=m style="height:20px"></div>)",
          "s 0:0+20 | p 1:0+120 | a 1:0+120 1:0+120 | e 2:0+20"},
      {"one with room",
      R"(<div id=s class=m style="height:20px"></div><table id=a style="border-spacing:0;"><td
      style="padding:0;height:40px;width:20px"></td></table><div id=e class=m style="height:20px"></div>)",
          "s 0:0+20 | a 0:20+40 0:20+40 | e 0:60+20"},
  };
  for (const Probe & k : rows) {
    compare(k);
  }
}

// Edges that `clone` repeats may leave no room in a fragment. The box still goes on by a pixel in each, and ends.
TEST(FragmentBreak, RepeatedEdgesThatLeaveNoRoomDoNotGoOnForever) {
  for (const char * high : {"height:30px", "min-height:30px"}) {
    Flow f(std::string("<div id=p style=\"box-decoration-break:clone;border:solid;border-width:10px 0;") + high + "\"></div>");
    const Broken b = lay(f, high_of(20 * 64));
    ASSERT_EQ(b.result, GLAY_OK) << b.field;
    EXPECT_TRUE(b.refused.empty()) << high;
    EXPECT_GT(b.pieces.size(), 1u) << high;
    EXPECT_LE(b.pieces.size(), 32u) << high;
  }
}

TEST(FragmentBreak, WhatIsNotBuiltIsRefusedByNameWhereItWouldBreak) {
  const struct {
    const char * body, * refused;
  } rows[] = {
      {"<div id=a style=\"line-snap:baseline\">X</div>", "line-snap: lines whose place in their line grid is not known 7.Z9"},
      {"<div id=a style=\"height:30px;box-snap:center\"></div>", "box-snap: a box whose place in its line grid is not known 7.Z9"},
  };
  for (const auto & row : rows) {
    Flow f(row.body);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << row.refused << ": " << b.field;
    ASSERT_EQ(b.refused.size(), 1u) << row.refused;
    EXPECT_EQ(b.refused[0], row.refused);
  }
  // Where it has room it does not matter, but for what is refused in any fragmentainer.
  for (const auto & row : rows) {
    const std::string name = row.refused;
    if (name.find("fragmentainer") == std::string::npos && name.find("line grid") == std::string::npos) {
      Flow f(row.body);
      EXPECT_TRUE(lay(f, high_of(5000 * 64)).refused.empty()) << row.refused;
    }
  }
}

// ---- cost and failure ----

size_t cost(const std::string & body, int32_t high, GLAY_FragmentationKind kind = GLAY_FRAGMENTATION_COLUMN, size_t * pieces = nullptr, int32_t bar = 0) {
  Counter c; // before the boxes, which keep what they were laid out with
  Flow f(body);
  Rooms in = high_of(high);
  in.kind = kind;
  in.allocator = &c.a;
  in.wide = 90 * 64; // no width the boxes were laid out in before
  in.bar = bar;
  size_t n;
  {
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << b.field;
    n = c.count;
    if (pieces) {
      *pieces = b.pieces.size();
    }
  }
  return n;
}

TEST(FragmentBreak, WorkGrowsWithTheContentAndTheFragmentainers) {
  const std::string row = "<div style=\"border-top:1px solid\"><div class=m style=\"height:9px\"></div><div class=m style=\"height:10px\"></div></div>";
  // Content, in fragmentainers that each hold as much.
  const size_t a = cost(times(row, 200), 100 * 64), b = cost(times(row, 400), 100 * 64), c = cost(times(row, 800), 100 * 64);
  EXPECT_LT(c - b, (b - a) * 21 / 10);
  // Fragmentainers, of one tall box.
  size_t few = 0, many = 0;
  const size_t d = cost("<div style=\"height:10000px\"></div>", 100 * 64, GLAY_FRAGMENTATION_COLUMN, &few);
  const size_t e = cost("<div style=\"height:10000px\"></div>", 50 * 64, GLAY_FRAGMENTATION_COLUMN, &many);
  EXPECT_EQ(few, 100u);
  EXPECT_EQ(many, 200u);
  EXPECT_LE(e, d * 21 / 10);
  // Content that ended long before costs the later fragmentainers nothing.
  const std::string tail = "<div style=\"height:10000px\"></div>";
  const size_t none = cost(tail, 100 * 64), lots = cost(times(row, 5) + tail, 100 * 64), twice = cost(times(row, 5) + tail + tail, 100 * 64);
  EXPECT_LT(twice - lots, none * 21 / 20);
  // A pushed box is asked again by none of those around it: nesting adds, and does not multiply.
  auto nest = [&](size_t n) { return times("<div>", n) + times(row, 40) + times("</div>", n); };
  const size_t n10 = cost(nest(10), 100 * 64), n20 = cost(nest(20), 100 * 64), n40 = cost(nest(40), 100 * 64);
  EXPECT_LT(n40 - n20, (n20 - n10) * 21 / 10);
  // What is found for the box whole, its scrollbars and the size of the shape in it, is found once and not in each fragment.
  auto bars = [&](size_t n) { return cost("<div style=\"overflow:auto\">" + times(row, n) + "</div>", 100 * 64, GLAY_FRAGMENTATION_PAGE, nullptr, 15 * 64); };
  EXPECT_LT(bars(400), bars(200) * 22 / 10);
  auto shape = [&](size_t n) { return cost("<div style=\"shape-inside:polygon(0 0,100% 0,100% 100%,0 100%)\">" + times(row, n) + "</div>", 100 * 64); };
  EXPECT_LT(shape(200), shape(100) * 22 / 10);
  // (Of children that are kept that costs nothing here; lines of the box's own are laid each time. What a paragraph is made of is kept
  // from one fragment to the next only where the layout has the context's own allocator, as it always has but in tests.)
  auto lines = [](const char * style, size_t n) {
    Counter c;
    Flow f(std::string("<div style=\"") + style + "\">" + times("aa<br>", n) + "</div>", "", "", &c.a);
    Rooms in = high_of(100 * 64);
    in.kind = GLAY_FRAGMENTATION_PAGE;
    in.allocator = &c.a;
    in.wide = 90 * 64;
    in.bar = 15 * 64;
    const size_t from = c.count;
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << b.field;
    return c.count - from;
  };
  for (const char * style : {"", "overflow:auto", "shape-inside:polygon(0 0,100% 0,100% 100%,0 100%)"}) {
    EXPECT_LT(lines(style, 400), lines(style, 200) * 22 / 10) << style << " " << lines(style, 100);
  }
}

TEST(FragmentBreak, GoingBackIsOnceAFragmentainer) {
  // Every break wants to go back over a chain of avoided ones, in nested boxes: one more layout of each fragmentainer.
  auto pages = [&](size_t n) {
    return times("<div>" + times("<div>", 8) + "<div class=m style=\"height:20px\"></div>" +
        times("<div class=m style=\"height:20px;break-before:avoid\"></div>", 3) + times("</div>", 8) + "</div>", n);
  };
  Flow one(pages(20)), two(pages(40));
  const Broken a = lay(one), b = lay(two);
  ASSERT_EQ(a.result, GLAY_OK);
  EXPECT_GT(a.back, 15);
  EXPECT_LE(static_cast<size_t>(b.back), b.pieces.size());
  EXPECT_LT(cost(pages(40), 100 * 64), cost(pages(20), 100 * 64) * 21 / 10);
}

TEST(FragmentBreak, AnUnbrokenPageCostsNothingMore) {
  const std::string body = times("<div style=\"margin:3px 0\"><div class=m style=\"height:9px\"></div></div>", 300);
  // (One: the best break point of the box that holds them all.)
  EXPECT_LE(cost(body, 1000000 * 64), cost(body, 0, GLAY_FRAGMENTATION_NONE) + 1);
}

TEST(FragmentBreak, DeepNestingTakesNoStack) {
  const size_t deep = 400;
  Flow f(times("<div>", deep) + "<div id=a style=\"height:350px\"></div><div id=b class=m style=\"height:20px;break-before:column\"></div>" +
      times("</div>", deep) + "<div id=c class=m style=\"height:5px\"></div>");
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  const char * want = "a 0:0+100 1:0+100 2:0+100 3:0+50 | b 4:0+20 | c 4:20+5";
  EXPECT_EQ(shown(f, b, want), want);
  const GLAY_BreakToken * t = token_of(b, 0);
  size_t depth = 0;
  for (; glay_break_token_child_count(t); t = glay_break_token_child(t, 0)) {
    depth++;
  }
  EXPECT_GE(depth, deep + 1);
  // Equal by value, and not by being the same.
  Flow g("<div id=a style=\"height:350px\"></div>");
  const Broken one = lay(g), two = lay(g, high_of(100 * 64)), other = lay(g, high_of(99 * 64));
  EXPECT_TRUE(glay_break_token_equal(token_of(one, 0), token_of(two, 0)));
  EXPECT_FALSE(glay_break_token_equal(token_of(one, 0), token_of(one, 1)));
  EXPECT_FALSE(glay_break_token_equal(token_of(one, 0), token_of(other, 0)));
}

TEST(FragmentBreak, FailedAllocationsLeaveTheTokenUsable) {
  const std::string body = R"(<div id=d style="height:50px"><div id=a class=m style="height:90px"></div><div id=b class=m style="height:60px">
      </div></div><div id=c><div id=e style="border-top:5px solid"><div id=y class=m style="height:40px"></div><div id=z class=m
      style="height:70px;break-before:column"></div></div></div>)";
  const char * want = "d 0:0+50 1:0+0 | a 0:0+90 | b 1:0+60 | c 0:50+50 1:0+70 | e 0:50+50 1:0+70 | y 0:55+40 | z 1:0+70";
  fail_each(body, [&](const Flow & f, const Broken & b) { return shown(f, b, want); }, want);
}

TEST(FragmentBreak, FailedAllocationsInEveryKindOfBox) {
  const char * const rows[] = {
      R"(<div id=a style="box-decoration-break:clone;border:5px solid"><div id=b class=m style="height:70px"></div><div id=c class=m style="height:60px"></div></div>)",
      R"(<fieldset id=a style="margin:0;padding:0;border:5px solid;height:150px"><legend id=b style="padding:0;height:20px;width:20px"></legend><div id=c class=m style="height:90px"></div></fieldset>)",
      R"(<div id=a style="line-height:40px;orphans:1;widows:1;continue:collapse;max-lines:3">XX XX XX XX XX XX XX</div>)",
      R"(<div id=a style="line-height:40px;orphans:1;widows:1;text-fit:grow">XX<br>XXX<br>XX</div>)",
      R"x(<div id=a style="line-height:40px;orphans:1;widows:1;height:180px;shape-inside:inset(10px)">XX XX XX</div>)x",
      R"(<div id=a style="line-height:30px;text-box:trim-both text;box-decoration-break:clone"><div id=b>XX</div><div id=c style="break-before:column">XX</div></div>)",
  };
  for (const char * body : rows) {
    Flow f(body);
    const Broken whole = lay(f);
    ASSERT_EQ(whole.result, GLAY_OK) << whole.field;
    ASSERT_GT(whole.pieces.size(), 1u) << body;
    fail_each(body, all_of, all_of(f, whole));
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
