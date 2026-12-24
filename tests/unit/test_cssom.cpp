/*
 * SPDX-License-Identifier: LGPL-3.0-only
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

// The object behind markup's layout interface (cssom.h): resolved values read through getComputedStyle() as a
// document has them, and the timelines of scroll-driven animations (design.md §13).

#include "../cssom_doc.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

const std::string kUnsupported = "!" + std::to_string(GMARK_CSS_E_UNSUPPORTED);
const std::string kBase = "body{font:20px/1 Ahem}";

} // namespace

// ---- used values ----

TEST(Cssom, SizesAreTheBoxBoxSizingNames) {
  Doc d("<div id=a></div><div id=b></div><span id=c>X</span>",
      kBase + "#a{width:50%;padding:10px;border:5px solid;margin:0 auto} "
              "#b{box-sizing:border-box;width:100px;height:60px;padding:10px;border:5px solid} #c{width:40px;height:9px}");
  d.lay();
  EXPECT_EQ(d.read("#a", "width"), "640px");
  EXPECT_EQ(d.read("#a", "height"), "0px");
  EXPECT_EQ(d.read("#b", "width"), "100px");
  EXPECT_EQ(d.read("#b", "height"), "60px");
  EXPECT_EQ(d.read("#b", "inline-size"), "100px");
  EXPECT_EQ(d.read("#b", "block-size"), "60px");
  // A non-replaced inline box has no used width: the computed value.
  EXPECT_EQ(d.read("#c", "width"), "40px");
  // auto margins are what layout made them: (1280 - 640 - 30) / 2.
  EXPECT_EQ(d.read("#a", "margin-left"), "305px");
  EXPECT_EQ(d.read("#a", "margin-right"), "305px");
  EXPECT_EQ(d.read("#a", "margin-inline-start"), "305px");
}

// The used borders of a cell in the collapsed model are its halves of those around it, and not its style's.
TEST(Cssom, TheContentBoxOfACellIsInsideItsHalvesOfTheBorders) {
  Doc d("<table><tr><td id=a><div></div></td><td id=b><div></div></td></tr></table>",
      "table{border-collapse:collapse} td{padding:0 1px} div{width:30px;height:10px} #a{border:10px solid} #b{border:20px solid}");
  d.lay();
  EXPECT_EQ(d.read("#a", "width"), "30px");
  EXPECT_EQ(d.read("#b", "width"), "30px");
  EXPECT_EQ(d.read("#b", "height"), "10px");
}

// The table's too. Its padding takes no room, and is answered as it was computed. (Both browsers, but that Chromium takes the
// padding off the size all the same.)
TEST(Cssom, TheContentBoxOfATableIsInsideItsHalvesOfTheBorders) {
  Doc d("<table id=t><tr><td id=a><div></div></td><td id=b><div></div></td></tr></table>"
        "<table id=u><tr><td><div></div></td></tr></table>",
      "table{border-collapse:collapse;box-sizing:content-box;padding:10px;border:8px solid} td{padding:0 1px;height:10px}"
      "div{width:30px;height:10px} #a{border:20px solid} #u{width:200px;height:90px}");
  d.lay();
  EXPECT_EQ(d.read("#t", "width") + " " + d.read("#t", "height") + " " + d.read("#t", "padding-left"), "98px 30px 10px");
  EXPECT_EQ(d.read("#u", "width") + " " + d.read("#u", "height") + " " + d.read("#u", "padding-top"), "200px 90px 10px");
}

TEST(Cssom, AScrollbarsGutterIsNotPartOfTheContentBox) {
  Doc d("<div id=a></div>", "#a{width:100px;height:80px;overflow:scroll}");
  d.env.scrollbar_thickness = U(15);
  d.lay();
  EXPECT_EQ(d.read("#a", "width"), "85px");
  EXPECT_EQ(d.read("#a", "height"), "65px");
}

// What both pinned browsers answer of a table and its parts. A row, a column and a group of either have no margins and no padding, so
// that a percentage of one is nothing, as in Firefox (Chromium takes it of what is around the part).
TEST(Cssom, ATableAndItsPartsAnswer) {
  Doc d("<table id=t><colgroup id=g><col id=c><col></colgroup><tbody id=b><tr id=r><td id=d>X<td>X<br>X</table>"
        "<table id=u><colgroup><col id=e><col></colgroup><tr id=s><td id=f>X<td>X<br>X</table>",
      "body{margin:0;font:10px/10px Ahem;width:400px}td{padding:0}table{border-spacing:7px;border:3px solid;box-sizing:content-box}"
      "#t,#t *{margin:3px 4px;padding:5px 6px}#t br{margin:0;padding:0}#t td{padding:0;border:0}#d{padding:5px 6px!important;border:1px solid!important}"
      "#u,#e,#s,#f{margin:10%;padding:5%}#b,#r,#d,#c{position:relative;left:10%;top:2px}");
  d.lay();
  auto all = [&](const char * e) {
    std::string s;
    for (const char * p : {"width", "height", "margin-top", "margin-left", "padding-top", "padding-left"}) {
      s += (s.empty() ? "" : " ") + d.read(e, p);
    }
    return s;
  };
  // The second cell has no padding here: 24 and 10 wide, 22 and 20 tall.
  EXPECT_EQ(all("#t"), "55px 36px 3px 4px 5px 6px");
  EXPECT_EQ(all("#g"), "29px 12px 3px 4px 5px 6px");
  EXPECT_EQ(all("#c"), "12px 12px 3px 4px 5px 6px");
  EXPECT_EQ(all("#b"), "41px 22px 3px 4px 5px 6px");
  EXPECT_EQ(all("#r"), "41px 22px 3px 4px 5px 6px");
  EXPECT_EQ(all("#d"), "10px 10px 3px 4px 5px 6px");
  EXPECT_EQ(d.read("#u", "margin-left"), "40px");
  EXPECT_EQ(d.read("#u", "padding-left"), "20px");
  EXPECT_EQ(d.read("#s", "padding-left") + d.read("#s", "margin-top") + d.read("#e", "padding-top") + d.read("#f", "margin-left"),
      "0px0px0px0px");
  // The offsets are of the part around; they do not move a column, whose are as they were computed.
  EXPECT_EQ(d.read("#b", "left") + " " + d.read("#r", "left") + " " + d.read("#d", "left") + " " + d.read("#c", "left"),
      "5.5px 4.09375px 4.09375px 10%");
  EXPECT_EQ(d.read("#r", "top"), "2px");
}

// A table's sizes are its grid's, without the captions and without what is collapsed; its margins and offsets, its wrapper's.
TEST(Cssom, ATableAnswersForItsGridAndItsWrapper) {
  Doc d("<table id=a><caption style='margin:4px;height:30px'>X</caption><tr><td>XX<td>X</table>"
        "<table id=b style='position:absolute;top:10%;left:5px;height:80px'><caption>X</caption><tr><td>XX<td>X</table>"
        "<table id=c style='position:absolute;inset:5px;margin:auto;width:50%'><caption id=e style='position:relative;left:50%'>X</caption>"
        "<tr><td>XX<td>X</table>"
        "<table id=f style='margin:0 auto'><col id=k style='visibility:collapse'><col><tr id=r><td colspan=2>XX X<tr><td>X<td>X</table>"
        "<table id=g><caption>X XX</caption><tr id=h><td>X<tr id=s style='visibility:collapse'><td>X</table>",
      "body{margin:0;position:relative;height:400px;font:10px/1 Ahem;width:400px}"
      "table{border-spacing:2px 5px;border:1px solid;padding:3px}td{padding:1px}caption{padding:0}");
  d.lay();
  auto all = [&](const char * e) {
    return d.read(e, "width") + " " + d.read(e, "height") + " " + d.read(e, "margin-top") + " " + d.read(e, "margin-left") + " " +
           d.read(e, "top") + " " + d.read(e, "left");
  };
  EXPECT_EQ(all("#a"), "48px 30px 0px 0px auto auto");
  EXPECT_EQ(all("#b"), "48px 80px 0px 0px 40px 5px");
  EXPECT_EQ(all("#c"), "200px 30px 175px 95px 5px 5px");
  EXPECT_EQ(d.read("#e", "left"), "100px");
  EXPECT_EQ(all("#f"), "32px 47px 0px 184px auto auto");
  EXPECT_EQ(d.read("#k", "width") + " " + d.read("#r", "width"), "0px 20px");
  EXPECT_EQ(all("#g"), "24px 30px 0px 0px auto auto");
  EXPECT_EQ(d.read("#s", "height") + " " + d.read("#s", "width") + " " + d.read("#h", "height"), "0px 12px 12px");
}

TEST(Cssom, PercentagesOfPaddingAndMarginAreOfTheContainingBlock) {
  Doc d("<div id=o><div id=a></div><span id=b>X</span><span id=e></span></div>",
      kBase + "#o{width:200px} #a{padding-top:10%;margin-left:25%} #b,#e{padding-left:5%;margin-right:auto}");
  d.lay();
  EXPECT_EQ(d.read("#a", "padding-top"), "20px");
  EXPECT_EQ(d.read("#a", "margin-left"), "50px");
  EXPECT_EQ(d.read("#b", "padding-left"), "10px");
  EXPECT_EQ(d.read("#b", "margin-right"), "0px");
  // With nothing on a line, the same.
  EXPECT_EQ(d.read("#e", "padding-left"), "10px");
  EXPECT_EQ(d.read("#e", "margin-right"), "0px");
}

TEST(Cssom, AMarginThatIsNotAutoAnswersItsOwnValueWhereverTheBoxIsPut) {
  // Each box is 100px in 200px with 10px at both ends: CSS 2 §10.3.3 puts 90px at one end, which is where the box's
  // position shows it, and the margin still answers 10px.
  Doc d("<div class=o><div id=l></div></div><div class=o dir=rtl><div id=r></div></div>"
        "<div class=o><div id=c></div></div><div class=o><div id=e></div></div>"
        "<div class=o align=center><div id=g></div></div><div class=o><div id=p></div></div>"
        "<div class=v><div id=v></div></div><div class=o><div id=u></div></div><div class=o><div id=w></div></div>",
      "body{margin:0} .o{width:200px} .v{writing-mode:vertical-rl;height:200px} "
      ".o>div{width:100px;height:5px;margin:0 10px} .v>div{width:5px;height:100px;margin:10px 0} "
      "#c{justify-self:center} #e{justify-self:end} .o>#p{margin:0 5%} "
      ".o>#u{margin-left:auto} .o>#w{width:260px;margin:0 auto}");
  d.lay();
  for (const char * id : {"#l", "#r", "#c", "#e", "#g", "#p"}) {
    EXPECT_EQ(d.read(id, "margin-left"), "10px") << id;
    EXPECT_EQ(d.read(id, "margin-right"), "10px") << id;
  }
  EXPECT_EQ(d.read("#v", "margin-top"), "10px");
  EXPECT_EQ(d.read("#v", "margin-bottom"), "10px");
  // An auto margin is what layout solved: the space left, and nothing or less where the box is too wide.
  EXPECT_EQ(d.read("#u", "margin-left"), "90px");
  EXPECT_EQ(d.read("#u", "margin-right"), "10px");
  EXPECT_EQ(d.read("#w", "margin-left"), "0px");
  EXPECT_EQ(d.read("#w", "margin-right"), "-60px");
}

TEST(Cssom, AnAutoMarginBesideAFloatReachesTheContainingBlocksEdge) {
  // csswg-drafts issue 9174: what lies between the box and the edge, the float included; other margins are as specified.
  const std::string left = "<i style='float:left;width:20px;height:40px'></i>", right = "<i style='float:right;width:30px;height:40px'></i>";
  struct {
    const char * margins;
    const char * start;
    const char * end;
  } rows[] = {{"0 auto", "35px", "45px"}, {"0 0 0 auto", "50px", "0px"}, {"0 auto 0 0", "0px", "60px"}, {"0 10px 0 auto", "50px", "10px"},
      {"0 5px 0 30px", "30px", "5px"}};
  for (const auto & row : rows) {
    for (const char * box : {"<p id=a style='display:flow-root;height:10px'></p>", "<img id=a style='display:block;height:10px'>",
             "<p id=a style='display:flow-root;writing-mode:vertical-rl;height:10px;justify-self:end'></p>"}) {
      for (const char * dir : {"ltr", "rtl"}) {
        Doc d("<div dir=" + std::string(dir) + " style='width:100px'>" + left + right + box + "</div>",
            "body{margin:0} #a{width:20px;margin:" + std::string(row.margins) + "}");
        d.lay();
        EXPECT_EQ(d.read("#a", "margin-left"), row.start) << row.margins << box << dir;
        EXPECT_EQ(d.read("#a", "margin-right"), row.end) << row.margins << box << dir;
      }
    }
  }
}

TEST(Cssom, TheRootsMarginsAnswerTheirOwnValuesToo) {
  Doc d("x", "html{width:100px;margin:0 10px} body{margin:0}");
  d.lay();
  EXPECT_EQ(d.read("html", "margin-left"), "10px");
  EXPECT_EQ(d.read("html", "margin-right"), "10px");
}

TEST(Cssom, InsetsAreWhatMovedTheBox) {
  Doc d("<div id=cb><div id=a></div><div id=b></div><div id=c></div><div id=e></div></div>",
      "#cb{position:relative;width:200px;height:100px} "
      "#a{position:absolute;top:10%;left:5px;width:20px;height:20px} "
      "#b{position:absolute;width:20px;height:20px;right:0;bottom:0} "
      "#c{position:relative;top:7px} #e{position:sticky;top:10%}");
  d.lay();
  EXPECT_EQ(d.read("#a", "top"), "10px");
  EXPECT_EQ(d.read("#a", "left"), "5px");
  EXPECT_EQ(d.read("#a", "right"), "175px");
  EXPECT_EQ(d.read("#a", "bottom"), "70px");
  EXPECT_EQ(d.read("#b", "top"), "80px");
  EXPECT_EQ(d.read("#b", "inset-inline-start"), "180px");
  EXPECT_EQ(d.read("#c", "top"), "7px");
  EXPECT_EQ(d.read("#c", "bottom"), "-7px");
  EXPECT_EQ(d.read("#c", "left"), "0px");
  EXPECT_EQ(d.read("#e", "top"), "80px");
  EXPECT_EQ(d.read("#e", "bottom"), "auto");
  // A relatively positioned box is not moved: 0.
  EXPECT_EQ(d.read("#cb", "top"), "0px");
}

// Three columns of 100x100, 50px into the first. The size of a divided box is that of all its fragments, with what its breaks leave empty
// (CSS Fragmentation 4, 5.3); the size a transform and its origin are of is its first fragment's.
TEST(Cssom, ADividedBoxIsAsLargeAsItsFragments) {
  const std::string three = "<p></p><p></p><p></p>", some = "<div id=q></div>";
  const struct {
    const char * style;
    std::string body;
    const char * property, * want;
  } rows[] = {
      {"", "<div id=q>" + three + "</div>", "height", "260px"},
      {"", "<div id=q>" + three + "</div>", "width", "100px"},
      {"height:230px", some, "height", "230px"},
      {"height:230px", some, "block-size", "230px"},
      {"border:3px solid;padding:5px 7px;margin:4px 0 6px", "<div id=q>" + three + "</div>", "height", "252px"},
      {"border:3px solid;padding:5px 7px;margin:4px 0 6px", "<div id=q>" + three + "</div>", "width", "80px"},
      {"border:3px solid;padding:5px 7px;margin:4px 0 6px", "<div id=q>" + three + "</div>", "padding-top", "5px"},
      {"border:3px solid;padding:5px 7px;margin:4px 0 6px", "<div id=q>" + three + "</div>", "padding-bottom", "5px"},
      {"border:3px solid;padding:5px 7px;margin:4px 0 6px", "<div id=q>" + three + "</div>", "margin-top", "4px"},
      {"border:3px solid;padding:5px 7px;margin:4px 0 6px", "<div id=q>" + three + "</div>", "margin-bottom", "6px"},
      {"border:3px solid;padding:5px;height:230px;box-sizing:border-box", some, "height", "230px"},
      {"border:3px solid;padding:5px;box-decoration-break:clone", "<div id=q>" + three + "</div>", "height", "228px"},
      {"border:3px solid;padding:5px;box-decoration-break:clone;height:230px", some, "height", "230px"},
      {"border:3px solid;padding:5px;box-decoration-break:clone;height:230px;box-sizing:border-box", some, "height", "230px"},
      {"height:20px;border:3px solid", "<div id=q>" + three + "</div>", "height", "20px"},
      {"height:230px", "<div id=o><div id=q style='position:relative;top:10%;height:50%'></div></div>", "height", "115px"},
      {"height:230px", "<div id=o><div id=q style='position:relative;top:10%;height:50%'></div></div>", "top", "23px"},
      {"height:230px", "<div id=o><div id=q style='position:relative;top:10%;height:50%'></div></div>", "bottom", "-23px"},
      {"height:230px;position:relative", "<div id=o><div id=q style='position:absolute;top:120px;bottom:20px;width:9px'></div></div>", "height", "90px"},
      {"height:230px;position:relative", "<div id=o><div id=q style='position:absolute;top:120px;bottom:20px;width:9px'></div></div>", "bottom", "20px"},
      {"height:230px;position:relative", "<div id=o><div id=q style='position:absolute;top:10%;height:150px;width:9px'></div></div>", "height", "150px"},
      {"height:230px;position:relative", "<div id=o><div id=q style='position:absolute;top:10%;height:150px;width:9px'></div></div>", "top", "23px"},
      {"height:230px;position:relative", "<div id=o><div id=q style='position:absolute;top:10%;height:150px;width:9px'></div></div>", "bottom", "57px"},
      {"height:230px", some, "transform-origin", "50px 25px"},
      {"height:230px", some, "perspective-origin", "50px 25px"},
      {"height:230px;border:3px solid;padding:5px;transform-box:content-box", some, "transform-origin", "42px 21px"},
      {"height:230px;border:3px solid;padding:5px;transform-box:content-box;box-decoration-break:clone", some, "transform-origin", "42px 17px"},
      {"height:230px;transform:translateY(10%)", some, "transform", "matrix(1, 0, 0, 1, 0, 5)"},
      {"display:flex", "<div id=q><div style='height:230px;width:20px'></div></div>", "height", "230px"},
      {"display:grid", "<div id=q><div style='height:230px;width:20px'></div></div>", "height", "230px"},
      {"display:grid", "<div id=q><div style='height:230px;width:20px'></div></div>", "grid-template-rows", "230px"},
      {"float:left;width:20px;height:230px", some, "height", "230px"},
      {"border-spacing:0", "<table id=q><tr><td>" + three + "</table>", "height", "260px"},
      {"border-spacing:0", "<table style='border-spacing:0'><tr id=q><td>" + three + "</table>", "height", "260px"},
      {"border-spacing:0", "<table style='border-spacing:0'><tr><td id=q>" + three + "</table>", "height", "260px"},
      {"border-spacing:0", "<table style='border-spacing:0'><tbody id=q><tr><td>" + three + "</table>", "height", "260px"},
      {"border-spacing:0", "<table id=q><caption style='height:10px'></caption><tr><td><p></p><tr><td><p></p></table>", "height", "160px"},
      {"", "<table style='border-spacing:0'><thead id=q style='break-inside:avoid'><tr><td style='height:20px'></thead><tr><td><p></p><tr><td><p></p><tr><td><p></p></table>", "height", "20px"},
      {"", "<table style='border-spacing:0'><thead style='break-inside:avoid'><tr id=q><td style='height:20px'></thead><tr><td><p></p><tr><td><p></p><tr><td><p></p></table>", "transform-origin", "0px 10px"},
      {"writing-mode:vertical-rl;height:230px;width:50%;padding:0 5px 0 7px", some, "height", "230px"},
      {"position:relative} #m{writing-mode:vertical-rl;width:100px;height:300px", "<div id=o><div style='width:50px'></div><div style='width:130px;anchor-name:--a'>"
          "</div><div style='width:60px'></div><div id=q style='position:absolute;position-anchor:--a;width:9px;height:9px;right:anchor(left)'></div></div>", "right", "180px"},
      {"position:relative} #m{writing-mode:vertical-lr;width:100px;height:300px", "<div id=o><div style='width:50px'></div><div style='width:130px;anchor-name:--a'>"
          "</div><div style='width:60px'></div><div id=q style='position:absolute;position-anchor:--a;width:9px;height:9px;left:anchor(right)'></div></div>", "left", "180px"},
      {"display:flex;margin:4px 0 6px", "<div id=q><div style='height:230px;width:20px'></div></div>", "margin-top", "4px"},
      {"margin:4px 0 6px;height:230px", "<div id=o><div id=q style='margin:9px 0 7px;height:120px'></div></div>", "margin-top", "9px"},
      {"margin:4px 0 6px;height:230px", "<div id=o><div id=q style='margin:9px 0 7px;height:120px'></div></div>", "margin-bottom", "7px"},
      {"display:flex", "<div id=o><div id=q style='margin:9px 0 7px;height:120px;width:9px'></div></div>", "margin-top", "9px"},
      {"display:flex", "<div id=o><div id=q style='margin:9px 0 7px;height:120px;width:9px'></div></div>", "margin-bottom", "7px"},
      {"display:grid", "<div id=o><div id=q style='margin:9px 0 7px;height:120px;width:9px'></div></div>", "margin-top", "9px"},
      {"display:grid", "<div id=o><div id=q style='margin:9px 0 7px;height:120px;width:9px'></div></div>", "margin-bottom", "7px"},
      {"display:flex;flex-wrap:wrap", "<div id=o><p style='width:90px'></p><div id=q style='margin:9px 0 7px;height:20px;width:90px'></div></div>", "margin-top", "9px"},
      {"display:grid", "<div id=o><p></p><p id=q style='margin:9px 0 7px'></p></div>", "margin-top", "9px"},
      {"float:left;width:20px;height:120px;margin:9px 0 7px", some, "margin-top", "9px"},
      {"float:left;width:20px;height:120px;margin:9px 0 7px", some, "margin-bottom", "7px"},
      {"float:left;width:20px;height:60px;margin:9px 0 7px;contain:size", some, "margin-top", "9px"},
      {"", "<table id=q style='border-spacing:0;margin:9px 0 7px'><tr><td><p></p><tr><td><p></p></table>", "margin-top", "9px"},
      {"", "<table id=q style='border-spacing:0;margin:9px 0 7px'><tr><td><p></p><tr><td><p></p></table>", "margin-bottom", "7px"},
      // What is in it begins in the column before it.
      {"height:20px;position:relative;border:3px solid", "<p></p><div id=q><div style='position:absolute;top:-100px;height:80px;width:9px'></div></div>", "transform-origin", "50px 13px"},
      {"height:20px;position:relative;border:3px solid", "<p></p><div id=q><div style='position:absolute;top:-100px;height:80px;width:9px'></div></div>", "height", "20px"},
      {"height:50px;position:relative", "<p></p><div id=o><div id=q style='position:absolute;top:-100px;height:80px;width:9px'></div></div>", "height", "80px"},
      {"height:50px;position:relative", "<p></p><div id=o><div id=q style='position:absolute;top:-100px;height:80px;width:9px'></div></div>", "top", "-100px"},
  };
  for (const auto & k : rows) {
    Doc d("<div id=m><div style='height:50px'></div>" + k.body + "</div>",
        "body{margin:0;font:10px/10px Ahem;orphans:1;widows:1} p,td{margin:0;padding:0} p{contain:size;height:60px} "
        "#m{columns:3;column-gap:0;width:300px;height:100px;column-fill:auto} " + std::string(k.body.find("id=o") != std::string::npos ? "#o{" : "#q{") + k.style + "}");
    d.lay();
    EXPECT_EQ(d.read("#q", k.property), k.want) << k.style << " " << k.body << " " << k.property;
  }
}

TEST(Cssom, TransformsAreMatricesOfTheReferenceBox) {
  Doc d("<div id=a></div><div id=b></div><div id=c></div><div id=n></div>",
      "div{width:100px;height:40px;padding:10px} #a{transform:translate(50%,50%)} "
      "#b{transform:translate(50%,50%);transform-box:content-box;transform-origin:left 25%} "
      "#c{transform:translateZ(3px)} #n{display:none;transform:translate(50%,2px)}");
  d.lay();
  EXPECT_EQ(d.read("#a", "transform"), "matrix(1, 0, 0, 1, 60, 30)");
  // markup writes a two-component origin with a zero third one.
  EXPECT_EQ(d.read("#a", "transform-origin"), "60px 30px");
  EXPECT_EQ(d.read("#a", "perspective-origin"), "60px 30px");
  EXPECT_EQ(d.read("#b", "transform"), "matrix(1, 0, 0, 1, 50, 20)");
  EXPECT_EQ(d.read("#b", "transform-origin"), "0px 10px");
  EXPECT_EQ(d.read("#c", "transform"), "matrix3d(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 3, 1)");
  EXPECT_EQ(d.read("#n", "transform"), "matrix(1, 0, 0, 1, 0, 2)");
}

/* The value is the number that was computed: the engine rounds what it shows, once. A value rounded to six decimals
   here would be 100.0005, which is shown as 100.001. */
TEST(Cssom, ATransformIsNotRoundedBeforeItIsShown) {
  Doc d("<div id=a></div>", "div{width:10px;height:10px} #a{transform:scale(100.0004996)}");
  d.lay();
  EXPECT_EQ(d.read("#a", "transform"), "matrix(100, 0, 0, 100, 0, 0)");
}

/* The entry that is 0 but for the rounding of the arithmetic is 0, though a number the page writes as small has an exponent. */
TEST(Cssom, WhatTheArithmeticLeavesInAMatrixIsZero) {
  Doc d("<div id=a></div><div id=b></div><div id=c></div>", "div{width:10px;height:10px} #a{transform:skewX(180deg)} "
        "#b{transform:rotate(30deg) rotate(60deg)} #c{transform:rotate(45deg) rotate(45deg)}");
  d.lay();
  EXPECT_EQ(d.read("#a", "transform"), "matrix(1, 0, 0, 1, 0, 0)");
  EXPECT_EQ(d.read("#b", "transform"), "matrix(0, 1, -1, 0, 0, 0)");
  EXPECT_EQ(d.read("#c", "transform"), "matrix(0, 1, -1, 0, 0, 0)");
}

// Numbers past 32 bits and past 10^18 millionths, and one that rounds to zero from below, which has no sign.
TEST(Cssom, LargeNumbersAreWrittenInFull) {
  Doc d("<div id=a></div>", "div{width:10px;height:10px} #a{transform:matrix(2000000000000,0,0,-2500000000.25,0.0000004,-0.0000004)}");
  d.lay();
  EXPECT_EQ(d.read("#a", "transform"), "matrix(2000000000000, 0, 0, -2500000000.25, 0, 0)");
}

TEST(Cssom, ANumberLineHeightIsThatManyFontSizes) {
  Doc d("<div id=a></div><div id=n></div><div id=l></div>",
      "#a{font-size:20px;line-height:1.5} #n{display:none;font-size:30px;line-height:2} #l{line-height:normal}");
  d.lay();
  EXPECT_EQ(d.read("#a", "line-height"), "30px");
  EXPECT_EQ(d.read("#n", "line-height"), "60px");
  EXPECT_EQ(d.read("#l", "line-height"), "normal");
}

TEST(Cssom, ValuesAreNotScaledByZoom) {
  Doc d("<div id=a></div>", "#a{zoom:2;width:50px;height:10px;padding-left:3px;position:relative;top:4px;line-height:2}");
  d.lay();
  EXPECT_EQ(d.read("#a", "width"), "50px");
  EXPECT_EQ(d.read("#a", "padding-left"), "3px");
  EXPECT_EQ(d.read("#a", "top"), "4px");
  EXPECT_EQ(d.read("#a", "line-height"), "32px");
  // A margin, and the inset of a sticky box, which is answered from the style and not from where the box was put.
  Doc s("<div id=s><div id=t></div></div>",
      "#s{overflow:hidden;height:100px} #t{zoom:2;position:sticky;top:4px;margin-left:3px;width:10px;height:10px}");
  s.lay();
  EXPECT_EQ(s.read("#t", "top"), "4px");
  EXPECT_EQ(s.read("#t", "margin-left"), "3px");
}

TEST(Cssom, APseudoElementHasItsOwn) {
  Doc d("<div id=a></div>", kBase + "#a::before{content:'XX';display:inline-block;padding:1px}");
  d.lay();
  EXPECT_EQ(d.read("#a", "width", "::before"), "40px");
  EXPECT_EQ(d.read("#a", "width", ":before"), "40px");
  EXPECT_EQ(d.read("#a", "width", "::after"), "auto");
}

TEST(Cssom, TrimmedMarginsAreZeroWithThoseCollapsedIntoThem) {
  Doc d("<div id=o><div id=a><div id=b></div></div><div id=c></div></div>",
      "#o{margin-trim:block;display:flow-root} #a{margin:10px 0} #b{margin:30px 0;height:5px} #c{margin:8px 0;height:5px}");
  d.lay();
  EXPECT_EQ(d.read("#a", "margin-top"), "0px");
  EXPECT_EQ(d.read("#b", "margin-top"), "0px");
  EXPECT_EQ(d.read("#c", "margin-bottom"), "0px");
  EXPECT_EQ(d.read("#c", "margin-top"), "8px");
}

TEST(Cssom, BeforeALayoutAndAfterClearingItUsedValuesAreUnsupported) {
  Doc d("<div id=a></div>");
  EXPECT_EQ(d.read("#a", "width"), kUnsupported);
  EXPECT_EQ(d.read("#a", "display"), "block");
  d.lay();
  EXPECT_EQ(d.read("#a", "width"), "1280px");
  EXPECT_TRUE(glay_cssom_element_rendered(d.cssom.c, d.page.el("#a")));
  glay_cssom_clear_layout(d.cssom.c);
  d.page.sync();
  EXPECT_EQ(d.read("#a", "width"), kUnsupported);
  EXPECT_FALSE(glay_cssom_element_rendered(d.cssom.c, d.page.el("#a")));
}

TEST(Cssom, AnElementWithNoBoxHasTheComputedValue) {
  Doc d("<div id=n><div id=a></div></div><div style=display:contents id=c></div>", "#n{display:none} #a{width:50%}");
  d.lay();
  EXPECT_EQ(d.read("#a", "width"), "50%");
  EXPECT_EQ(d.read("#c", "width"), "auto");
}

TEST(Cssom, ARefusedElementAndWhatIsUnderItAreUnsupported) {
  Doc d("<div id=g><div id=a></div></div><div id=b></div>", "#g{display:grid-lanes}", false, false);
  d.lay();
  EXPECT_EQ(d.read("#g", "width"), kUnsupported);
  EXPECT_EQ(d.read("#a", "width"), kUnsupported);
  EXPECT_EQ(d.read("#b", "width"), "1280px");
}

TEST(Cssom, ARefusedPropertyLeavesTheOthersReadable) {
  Doc d("<div id=g></div>", "#g{display:grid-lanes;color:rgb(1,2,3);min-width:5px}", false, false);
  d.lay();
  // Layout's refusals are of used values, one property each: the box not being built, its sizes and margins. A
  // shorthand holding one is refused with it.
  for (const char * name : {"width", "margin-left", "margin"}) {
    EXPECT_EQ(d.read("#g", name), kUnsupported) << name;
  }
  EXPECT_EQ(d.read("#g", "display"), "grid-lanes");
  EXPECT_EQ(d.read("#g", "color"), "rgb(1, 2, 3)");
  EXPECT_EQ(d.read("#g", "min-width"), "5px");
}

// CSS Grid 2, 7.2.6.1: a grid container's tracks resolve to its used track sizes, the implicit ones too, with the names of
// its track list and no others; on a box that is no grid the list is the computed one.
TEST(Cssom, AGridContainersTracksAreTheUsedOnes) {
  Doc d("<div id=g><i id=x></i><i id=y></i></div><div id=b></div><div id=n></div><div id=f><i></i></div><div id=z></div>"
        "<span id=i></span><div id=w><div id=u></div></div>",
      "#g{display:grid;width:100px;grid-template-columns:[a] repeat(2,[b c] 10px [d]) [e] 1fr;grid-auto-columns:7px;"
      "grid-template-areas:'p q r';grid-template-rows:none;gap:5px} #x{grid-column:-6;height:12.5px} #y{grid-column:5}"
      "#b{grid-template-columns:repeat(2,10px)} #n{display:grid;grid-template-columns:none}"
      "#f{display:grid;width:35px;grid-template-columns:repeat(auto-fit,[\\31 k] 10px)}"
      "#z{display:grid;zoom:2;width:40px;grid-template-columns:10px 25%} #w{display:none} #u{display:grid;"
      "grid-template-columns:repeat(2,1fr)} #i{display:inline-grid;grid-template-rows:3px [q]}", false, false);
  d.lay();
  EXPECT_EQ(d.read("#g", "grid-template-columns"), "7px 7px [a b c] 10px [d b c] 10px [d e] 22px 7px 7px");
  EXPECT_EQ(d.read("#g", "grid-template-rows"), "12.5px");
  EXPECT_EQ(d.read("#b", "grid-template-columns"), "repeat(2, 10px)");
  EXPECT_EQ(d.read("#n", "grid-template-columns"), "none");
  EXPECT_EQ(d.read("#f", "grid-template-columns"), "[\\31 k] 10px [\\31 k] 0px [\\31 k] 0px");
  EXPECT_EQ(d.read("#z", "grid-template-columns"), "10px 10px");
  EXPECT_EQ(d.read("#u", "grid-template-columns"), "repeat(2, 1fr)");
  EXPECT_EQ(d.read("#i", "grid-template-rows"), "3px [q]");
}

// CSS Grid 2, #resolved-track-list-subgrid: a subgridded axis is `subgrid` and the names its own list gives each of its
// lines; one with no parent grid's tracks is a standalone axis, whose used value is its tracks'.
TEST(Cssom, SubgridTracks) {
  Doc d("<div id=g><div id=a></div><div id=b></div><div id=c><i></i></div></div><div id=n><i></i></div>",
      "#g{display:grid;width:300px;grid-template-columns:[p] repeat(4,30px)} #g div{display:grid;grid-column:1/-1}"
      "#a{grid-template-columns:subgrid [a] repeat(auto-fill,[b]) [c]}"
      "#b{grid-template-columns:subgrid [] [a \\31 k];grid-template-rows:7px}"
      "#c{contain:layout;grid-template-columns:subgrid [a]} #n{display:grid;width:90px;grid-template-columns:subgrid [a]}",
      false, false);
  ASSERT_NO_FATAL_FAILURE(d.lay());
  EXPECT_EQ(d.read("#a", "grid-template-columns"), "subgrid [a] [b] [b] [b] [c]");
  EXPECT_EQ(d.read("#b", "grid-template-columns"), "subgrid [] [a \\31 k] [] [] []");
  EXPECT_EQ(d.read("#b", "grid-template-rows"), "7px");
  EXPECT_EQ(d.read("#c", "grid-template-columns"), "120px");
  EXPECT_EQ(d.read("#n", "grid-template-columns"), "90px");
}

// A track list is as long as its tracks are many.
TEST(Cssom, ALongTrackListIsWhole) {
  Doc d("<div id=g></div>", "#g{display:grid;grid-template-columns:repeat(1000,[name] 10px)}", false, false);
  d.lay();
  std::string want;
  for (int i = 0; i < 1000; i++) {
    want += i ? " [name] 10px" : "[name] 10px";
  }
  EXPECT_EQ(d.read("#g", "grid-template-columns"), want);
}

TEST(Cssom, SkippedContentsAreUnsupportedUnlessLaidOut) {
  const std::string body = "<div id=h><div id=a></div></div><details id=d><summary id=s>X</summary><div id=b></div></details>";
  const std::string sheet = kBase + "#h{content-visibility:hidden;width:300px;height:10px;overflow:auto} #a{width:50%;height:99px}";
  Doc plain(body, sheet);
  plain.lay();
  EXPECT_EQ(plain.read("#a", "width"), kUnsupported);
  EXPECT_EQ(plain.read("#b", "width"), kUnsupported);
  EXPECT_EQ(plain.read("#s", "height"), "20px");
  Doc all(body, sheet, true);
  all.lay();
  EXPECT_EQ(all.read("#a", "width"), "150px");
  EXPECT_EQ(all.read("#b", "width"), "1280px");
  // Laid out, and still not there: the skipping box has no fragment of them to paint or scroll over.
  const GLAY_Fragment * icb = glay_layout_result_fragment(all.result);
  const GLAY_Fragment * body_fragment = glay_fragment_child(glay_fragment_child(icb, 0), 0);
  const GLAY_Fragment * h = glay_fragment_child(body_fragment, 0);
  EXPECT_EQ(glay_box_node(glay_fragment_box(h)), all.page.el("#h"));
  ASSERT_EQ(glay_fragment_child_count(h), 1u);
  EXPECT_TRUE(glay_fragment_child_suppressed(h, 0));
  GLAY_LogicalRect area{};
  ASSERT_TRUE(glay_fragment_scrolling_area(h, &area));
  EXPECT_EQ(glay_unit_to_px(area.size.block_size), 10);
}

// Framesets and frames have the boxes they are given, and still answer with their padding and margins; both pinned browsers
// answer so, but for the comments below. A frameset has no border, and neither is positioned.
TEST(Cssom, FramesetsAndFramesAnswerWithTheirEdges) {
  const auto page = [](const std::string & style) {
    return "<!DOCTYPE html><html><head><style>frameset,frame{" + style + "}</style></head><frameset id=s cols='300,*' border=0 frameborder=0>"
           "<frameset id=t cols='100,*'><frame id=u><frame></frameset><frame id=f></frameset></html>";
  };
  const auto expect = [](const std::string & html, std::initializer_list<std::array<const char *, 3>> want) {
    SCOPED_TRACE(html);
    Doc d("", "", false, true, html.c_str());
    d.env = viewport(900, 400);
    d.env.view = &d.scrolls.source;
    d.lay();
    for (const auto & w : want) {
      EXPECT_EQ(d.read(w[0], w[1]), w[2]) << w[0] << " " << w[1];
    }
  };
  expect(page(""), {{"#s", "width", "900px"}, {"#s", "margin-top", "0px"}, {"#t", "height", "400px"}, {"#t", "margin-inline-end", "0px"},
                       {"#t", "padding-left", "0px"}, {"#f", "width", "600px"}, {"#f", "margin-top", "0px"}, {"#f", "top", "auto"},
                       {"#f", "transform-origin", "300px 200px"}, {"#t", "perspective-origin", "150px 200px"}});
  expect(page("margin:1px 2px 3px 4px;padding:5px 6px 7px 8px;border:9px solid;width:50px;height:60px"),
      {{"#s", "width", "886px"}, {"#s", "height", "388px"}, {"#s", "margin-left", "4px"}, {"#t", "width", "286px"}, {"#t", "height", "388px"},
          {"#t", "margin-top", "1px"}, {"#t", "margin-right", "2px"}, {"#t", "padding-left", "8px"}, {"#f", "width", "568px"},
          {"#f", "height", "370px"}, {"#f", "margin-left", "4px"}, {"#f", "padding-top", "5px"}, {"#f", "perspective-origin", "300px 200px"}});
  expect(page("box-sizing:border-box;padding:5px;border:9px solid"), {{"#s", "width", "900px"}, {"#t", "width", "300px"}, {"#f", "height", "400px"}});
  expect(page("writing-mode:vertical-rl;margin:1px 2px 3px 4px;padding-inline-start:9px"),
      {{"#t", "inline-size", "391px"}, {"#t", "margin-inline-end", "3px"}, {"#t", "padding-top", "9px"}, {"#f", "block-size", "600px"}});
  expect(page("margin:auto;transform:translate(50%,10px)"), {{"#t", "margin-left", "0px"}, {"#f", "margin-left", "0px"},
                                                               {"#t", "transform", "matrix(1, 0, 0, 1, 150, 10)"}, {"#f", "transform", "matrix(1, 0, 0, 1, 300, 10)"}});
  // A percentage is of the box of the frameset around, which contains it. (Chromium: so for padding, and its own width for
  // margins. Firefox: of that frameset's box less its padding.)
  expect(page("padding:10%;margin-left:1%"), {{"#s", "padding-left", "90px"}, {"#s", "margin-left", "9px"}, {"#t", "padding-left", "90px"},
                                                 {"#t", "padding-top", "90px"}, {"#t", "width", "120px"}, {"#t", "margin-left", "9px"},
                                                 {"#u", "padding-left", "30px"}, {"#u", "width", "40px"}, {"#u", "margin-left", "3px"}});
  // They are not positioned, so an inset is the computed one. (Firefox positions a frame.) Nor are they grids.
  for (const char * position : {"relative", "absolute", "fixed", "sticky"}) {
    expect(page(std::string("position:") + position + ";top:10%;left:12px;display:grid;grid-template-rows:20% auto"),
        {{"#s", "top", "10%"}, {"#t", "left", "12px"}, {"#t", "bottom", "auto"}, {"#f", "top", "10%"}, {"#f", "inset-inline-start", "12px"},
            {"#t", "grid-template-rows", "20% auto"}, {"#f", "width", "600px"}});
  }
  // A frame that no cell is left for has no box.
  expect("<frameset id=s><frame><frame id=f style='width:50px;margin:1%'></frameset>", {{"#f", "width", "50px"}, {"#f", "margin-top", "1%"}});
}

// Every element of every corpus case answers, or says it cannot: never a layout defect.
TEST(Cssom, EveryElementOfTheCorpusAnswers) {
  static const char * const names[] = {"width", "height", "margin-top", "margin-inline-end", "padding-left", "top",
      "inset-inline-start", "transform", "transform-origin", "perspective-origin", "line-height", "grid-template-rows"};
  // Not opendir(): a 32-bit program's readdir() fails on a filesystem whose entries need 64 bits.
  std::vector<std::string> cases;
  for (const auto & e : std::filesystem::directory_iterator("tools/corpus/cases")) {
    if (e.path().extension() == ".html") {
      cases.push_back(e.path().string());
    }
  }
  std::sort(cases.begin(), cases.end());
  ASSERT_GT(cases.size(), 600u);
  size_t answered = 0, unsupported = 0;
  for (const std::string & path : cases) {
    SCOPED_TRACE(path);
    std::string html;
    FILE * f = std::fopen(path.c_str(), "rb");
    ASSERT_NE(f, nullptr);
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, f)) > 0;) {
      html.append(buffer, n);
    }
    std::fclose(f);
    Doc d("", "", false, false, html.c_str());
    GLAY_Error error{};
    GLAY_Result r = glay_context_layout(d.context.c, &d.env, &d.result, &error);
    if (r != GLAY_OK) {
      continue; // the corpus gate judges layout; this one judges what is answered of a layout
    }
    ASSERT_EQ(glay_cssom_set_layout(d.cssom.c, d.context.c, d.result, &d.env, &error), GLAY_OK)
        << (error.message ? error.message : "");
    const GMARK_CSSOM_Layout_Interface * face = glay_cssom_interface(d.cssom.c);
    const GLAY_StyledTree * tree = d.page.t();
    for (std::vector<GLAY_Node> stack{tree->root(tree->user)}; !stack.empty();) {
      GLAY_Node node = stack.back();
      stack.pop_back();
      if (!node) {
        continue;
      }
      stack.push_back(tree->next_sibling(tree->user, node));
      if (tree->kind(tree->user, node) != GLAY_NODE_ELEMENT) {
        continue;
      }
      stack.push_back(tree->first_child(tree->user, node));
      for (const char * name : names) {
        bool applies = false;
        GMARK_CSS_Value_Set * set = nullptr;
        GMARK_CSS_Property_Id id = gmark_css_registry_find_property(registry(), name, std::strlen(name));
        GMARK_CSS_Status st = face->used_value(face->user, node, nullptr, id, &applies, &set);
        ASSERT_TRUE(st == GMARK_CSS_OK || st == GMARK_CSS_E_UNSUPPORTED) << name << ": " << st;
        answered += applies;
        unsupported += st == GMARK_CSS_E_UNSUPPORTED;
        gmark_css_value_set_free(set);
      }
    }
  }
  std::printf("cssom corpus sweep: %zu used values, %zu unsupported\n", answered, unsupported);
  EXPECT_GT(answered, 10000u);
}

// ---- timelines ----

namespace {

// An animation of opacity from 0 to 1 over a timeline: its computed value is the progress.
const std::string kAnimate = "@keyframes a{from{opacity:0}to{opacity:1}} .t{animation:a linear both;opacity:0.9} ";

} // namespace

TEST(Cssom, AScrollTimelineIsItsContainersScroll) {
  Doc d("<div id=s><div id=t class=t></div><div id=tall></div></div><div id=r class=t></div><div id=o class=t></div>",
      kAnimate + "#s{overflow:hidden;height:100px} #t{animation-timeline:scroll()} #tall{height:400px} "
                 "#r{animation-timeline:scroll(root);height:2000px} #o{animation-timeline:scroll(self)}");
  d.lay();
  EXPECT_EQ(d.read("#t", "opacity"), "0");
  d.scrolls.block[d.page.el("#s")] = 150;
  glay_cssom_scrolled(d.cssom.c);
  EXPECT_EQ(d.read("#t", "opacity"), "0.5");
  // The document is 100 + 2000 high in a viewport of 800.
  d.scrolls.block[d.page.el("html")] = 325;
  glay_cssom_scrolled(d.cssom.c);
  EXPECT_EQ(d.read("#r", "opacity"), "0.25");
  // No scroll container: the timeline is inactive, and the value underneath shows.
  EXPECT_EQ(d.read("#o", "opacity"), "0.9");
}

// The viewport's scrolling is the root element's where that has fragment boxes too: 2000 high in a viewport of 800.
TEST(Cssom, TheRootScrollsWithFragmentBoxes) {
  Doc d("<div id=r class=t></div>", kAnimate + "html{continue:fragments} #r{animation-timeline:scroll(root);height:2000px}");
  d.lay();
  d.scrolls.block[d.page.el("html")] = 300;
  glay_cssom_scrolled(d.cssom.c);
  EXPECT_EQ(d.read("#r", "opacity"), "0.25");
}

TEST(Cssom, AViewTimelineIsTheSubjectsPlaceInItsContainer) {
  // Unlike before and after the subject, so that neither edge stands for the other.
  const std::string content = "<div style=height:200px></div><div id=%s class=t></div><div style=height:400px></div>";
  auto scroller = [&](const char * outer, const char * inner) {
    std::string in = content;
    in.replace(in.find("%s"), 2, inner);
    return "<div id=" + std::string(outer) + ">" + in + "</div>";
  };
  Doc d(scroller("s", "t") + scroller("p", "u") + scroller("q", "v"),
      kAnimate + "#s,#p,#q{overflow:hidden;height:100px} #t,#u,#v{height:100px} #t,#u{animation-timeline:view()} "
                 "#v{view-timeline:--v;animation-timeline:--v} #p,#q{scroll-padding-bottom:50%}");
  d.lay();
  // cover: from the subject's start at the port's end (200 - 100) to its end at the port's start (300).
  for (const char * id : {"#s", "#p", "#q"}) {
    d.scrolls.block[d.page.el(id)] = 150;
  }
  glay_cssom_scrolled(d.cssom.c);
  EXPECT_EQ(d.read("#t", "opacity"), "0.25");
  // The end inset of 50px makes it from 150 to 300, for view() and for a named timeline's auto inset alike.
  EXPECT_EQ(d.read("#u", "opacity"), "0");
  EXPECT_EQ(d.read("#v", "opacity"), "0");
  d.scrolls.block[d.page.el("#p")] = 225;
  d.scrolls.block[d.page.el("#q")] = 225;
  glay_cssom_scrolled(d.cssom.c);
  EXPECT_EQ(d.read("#u", "opacity"), "0.5");
  EXPECT_EQ(d.read("#v", "opacity"), "0.5");
}

TEST(Cssom, ANamedTimelineIsLookedUpInTheFlatTree) {
  Doc d("<div id=w><div id=s><div id=a class=t></div><div style=height:400px></div></div><div id=b class=t></div></div>"
        "<div id=c class=t></div><details id=d open><summary>X</summary><div id=e class=t></div></details>",
      kAnimate + "#w{timeline-scope:--x} #s{overflow:hidden;height:100px;scroll-timeline:--x y} "
                 ".t{animation-timeline:--x} #d{timeline-scope:--x}");
  d.lay();
  d.scrolls.block[d.page.el("#s")] = 75;
  glay_cssom_scrolled(d.cssom.c);
  double at = 75.0 / (400 - 100);
  EXPECT_EQ(std::stod(d.read("#a", "opacity")), at);
  EXPECT_EQ(std::stod(d.read("#b", "opacity")), at);
  // Out of the scope.
  EXPECT_EQ(d.read("#c", "opacity"), "0.9");
  EXPECT_EQ(d.read("#e", "opacity"), "0.9");
}

TEST(Cssom, ANamedViewTimelineMeasuresItsElement) {
  Doc d("<div id=s><div style=height:200px></div><div id=v><div id=t class=t></div></div><div style=height:200px></div></div>",
      kAnimate + "#s{overflow:hidden;height:100px} #v{height:100px;view-timeline:--v;view-timeline-inset:0 50px} "
                 "#t{animation-timeline:--v}");
  d.lay();
  d.scrolls.block[d.page.el("#s")] = 225;
  glay_cssom_scrolled(d.cssom.c);
  EXPECT_EQ(d.read("#t", "opacity"), "0.5");
}

// A scroller 100px high over 150px, a containing block of 100px holding `held`, and 200px. The two readers in the subject
// (`id=t`, 20px high) are animated from 0 to 1 over its view timeline's `cover` and `contain` ranges.
struct Stuck {
  Doc d;
  Stuck(const std::string & held, const std::string & more = "", const std::string & above = "")
      : d("<div id=s>" + above + "<div style=height:150px></div><div style=height:100px>" + held +
                "</div><div style=height:200px></div></div>",
            "@keyframes k{from{opacity:0}to{opacity:1}} #s{overflow:hidden;height:100px;width:100px} "
            "#t{height:20px;view-timeline:--t} i{display:block;height:0;animation:k linear both;animation-timeline:--t} "
            "#cover{animation-range:cover} #contain{animation-range:contain}" +
                more) {
    d.lay();
  }
  std::string at(double offset, const char * range) {
    d.scrolls.block[d.page.el("#s")] = offset;
    glay_cssom_scrolled(d.cssom.c);
    return d.read(range, "opacity");
  }
};
const std::string kReaders = "<i id=cover></i><i id=contain></i>";

std::vector<std::string> along(Stuck & s, const char * range) {
  std::vector<std::string> out;
  for (int offset : {40, 70, 100, 130, 160, 190, 220, 250}) {
    out.push_back(s.at(offset, range));
  }
  return out;
}

using Read = std::vector<std::string>;

TEST(Cssom, AStickySubjectIsMeasuredWhereItSticks) {
  const Read cover{"0", "0.1", "0.25", "0.4", "0.55", "0.7", "0.85", "1"};
  const Read contain{"0", "0", "0.1875", "0.375", "0.5625", "0.75", "0.9375", "1"};
  for (const char * held : {"<div id=t style=position:sticky;top:10px>",
           "<div style=height:80px></div><div id=t style=position:sticky;bottom:10px>",
           "<div style=height:30px></div><div id=t style=position:sticky;top:10px;bottom:10px>"}) {
    Stuck s(held + kReaders + "</div>");
    EXPECT_EQ(along(s, "#cover"), cover) << held;
    EXPECT_EQ(along(s, "#contain"), contain) << held;
  }
}

// The same where content alignment has the scroller start at the far end of what it can scroll back to
// (`block_start_reach`, 350px): the view source's offsets are from there, the timeline's from the start.
TEST(Cssom, AStickySubjectInAScrollerThatStartsAtItsEnd) {
  Stuck s("<div id=t style=position:sticky;top:10px>" + kReaders + "</div>", " #s{align-content:end}");
  Read cover;
  for (int offset : {40, 70, 100, 130, 160, 190, 220, 250}) {
    cover.push_back(s.at(offset - 350, "#cover"));
  }
  EXPECT_EQ(cover, (Read{"0", "0.1", "0.25", "0.4", "0.55", "0.7", "0.85", "1"}));
}

TEST(Cssom, ASubjectInStickyBoxesIsMeasuredWithAllOfTheirShifts) {
  // In a sticky box, and a sticky box in a sticky box: each sticks by what the one around it did not take up.
  Stuck in("<div style=position:sticky;top:10px;height:40px><div style=height:10px></div><div id=t>" + kReaders +
      "</div></div>");
  EXPECT_EQ(along(in, "#contain"), (Read{"0", "0", "0.142857", "0.357143", "0.571429", "0.785714", "1", "1"}));
  Stuck nest("<div style=position:sticky;top:20px;height:60px><div id=t style=position:sticky;top:30px>" + kReaders +
      "</div></div>");
  // At 250px the outer box has given its 40px and run out of room, and the inner one has gone 40px further: the subject
  // is 80px below its place in the flow, as glay_fragment_sticky_shifts() paints it.
  EXPECT_EQ(along(nest, "#contain"), (Read{"0", "0", "0.1875", "0.375", "0.5625", "0.75", "0.9375", "1"}));
  // Two stretches with a gap between them, on the start side and then mirrored on the end side: the outer box holds from
  // 130px to 170px and the inner one from 190px to 230px (from 70px to 110px and from 130px to 170px mirrored).
  for (const char * held : {"<div style=position:sticky;top:20px;height:60px><div id=t style=position:sticky;top:0>",
           "<div style=height:40px></div><div style=position:sticky;bottom:20px;height:60px><div style=height:40px></div>"
           "<div id=t style=position:sticky;bottom:0>"}) {
    Stuck two(held + kReaders + "</div></div>");
    EXPECT_EQ(along(two, "#cover"), (Read{"0", "0.1", "0.25", "0.4", "0.55", "0.7", "0.85", "1"})) << held;
    EXPECT_EQ(along(two, "#contain"), (Read{"0", "0", "0.1875", "0.375", "0.5625", "0.75", "0.9375", "1"})) << held;
  }
  // In a sticky inline box, whose shift the subject follows.
  Stuck inl("<span style=position:sticky;top:10px><b id=t style=display:inline-block;width:20px;vertical-align:top>" +
          kReaders + "</b></span>",
      " span{font:20px/20px Ahem}");
  EXPECT_EQ(along(inl, "#cover"), (Read{"0", "0.1", "0.25", "0.4", "0.55", "0.7", "0.85", "1"}));
}

TEST(Cssom, ANamedViewTimelineOfAStickySubjectTakesItsInsets) {
  // 50px off the end of the range: it runs from where the box's start meets the middle of the scrollport.
  Stuck s("<div id=t style=position:sticky;top:10px>" + kReaders + "</div>", " #t{view-timeline-inset:0 50px}");
  EXPECT_EQ(s.at(100, "#cover"), "0");
  EXPECT_EQ(s.at(160, "#cover"), "0.4");
  EXPECT_EQ(s.at(250, "#cover"), "1");
}

TEST(Cssom, ABoxThatDoesNotHoldAStickySubjectLeavesItsTimelineAlone) {
  Stuck s("<div id=t>" + kReaders + "</div>",
      " #other{position:sticky;top:0;height:10px}", "<div style=height:20px><div id=other></div></div>");
  EXPECT_EQ(s.at(130, "#cover"), "0.5");
}

// ---- the host's part ----

TEST(Cssom, TheHostsRenderedAndTimeCallbacksAreAsked) {
  static bool rendered = false;
  GMARK_CSSOM_Layout_Interface host{};
  host.size = sizeof host;
  host.is_rendered = [](void *, const void *, const GMARK_CSS_Selector_List *, bool * out) {
    *out = rendered;
    return GMARK_CSS_OK;
  };
  Cssom c(&host);
  const GMARK_CSSOM_Layout_Interface * face = glay_cssom_interface(c.c);
  bool answer = true;
  EXPECT_EQ(face->is_rendered(face->user, nullptr, nullptr, &answer), GMARK_CSS_OK);
  EXPECT_FALSE(answer);
  EXPECT_EQ(face->animation_time, nullptr);
  EXPECT_NE(face->timeline_version, nullptr);
  host.animation_time = [](void *, const void *, const GMARK_CSS_Selector_List *, const GMARK_CSS_Anim_Effect *, double *,
                            bool *) { return GMARK_CSS_OK; };
  Cssom clock(&host);
  // A clock with no version of it: nothing may be kept across reads.
  EXPECT_EQ(glay_cssom_interface(clock.c)->timeline_version, nullptr);
}

TEST(Cssom, BadArgumentsAreRefused) {
  GLAY_CSSOM * out = nullptr;
  GLAY_CSSOMOptions o = glay_cssom_options_default();
  EXPECT_EQ(glay_cssom_create(nullptr, &out, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_cssom_create(&o, nullptr, nullptr), GLAY_ERR_INVALID);
  o.size = 1;
  EXPECT_EQ(glay_cssom_create(&o, &out, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_cssom_set_layout(nullptr, nullptr, nullptr, nullptr, nullptr), GLAY_ERR_INVALID);
  glay_cssom_destroy(nullptr);
  glay_cssom_clear_layout(nullptr);
  glay_cssom_scrolled(nullptr);
  EXPECT_EQ(glay_cssom_interface(nullptr), nullptr);
  EXPECT_FALSE(glay_cssom_element_rendered(nullptr, nullptr));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
