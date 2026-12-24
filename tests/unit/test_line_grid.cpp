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

// Line grids (CSS Line Grid 1; design.md §12, "Line grids"). No browser of today has any of it, so every expected length is worked
// by hand from the text. Text is set in Ahem (every glyph a 1em square, 0.8em over the baseline): the root's 20px on lines of 30px make
// a grid whose first line has its text-over edge at 5, its text-under edge at 25, its middle at 15 and its baseline at 21.

#include "test_helpers.h"

#include <cstdint>
#include <cstring>
#include <ostream>
#include <random>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

extern "C" {
#include "../../src/core/fragment_internal.h"
#include "../../src/flow/flow_internal.h"
}

#include "fragments.h"

namespace {

// A layout, or what it was refused for.
struct Laid {
  GLAY_LayoutResult * result = nullptr;
  std::string refused;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  // The first fragment of `node`'s box, and its border box's block offset in the initial containing block.
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node, int32_t from, int32_t * y) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      const int32_t at = from + glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        *y = at;
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node, at, y)) {
        return r;
      }
    }
    return nullptr;
  }
  double y(const void * node) const {
    int32_t y = 0;
    return result && walk(glay_layout_result_fragment(result), node, 0, &y) ? y / 64.0 : -1;
  }
  double height(const void * node) const {
    int32_t y = 0;
    const GLAY_Fragment * f = result ? walk(glay_layout_result_fragment(result), node, 0, &y) : nullptr;
    return f ? glay_unit_to_px(glay_fragment_size(f).block_size) : -1;
  }
  // The block offset of each line box, in tree order.
  static void lines(const GLAY_Fragment * f, int32_t from, std::vector<double> & out) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      const int32_t at = from + glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset);
      if (!glay_fragment_box(k)) {
        out.push_back(at / 64.0);
      }
      else {
        lines(k, at, out);
      }
    }
  }
};

void lay(Context & cx, Laid & out, uint64_t version = 1) {
  GLAY_Error err{};
  GLAY_Environment e = viewport();
  e.version = version;
  const GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  if (r == GLAY_ERR_UNSUPPORTED) {
    out.refused = err.field ? err.field : "";
    return;
  }
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

const std::string kBase = "html{font:20px/30px Ahem} .k{height:10px} .s{line-height:20px;line-snap:baseline} ";

using L = std::vector<double>;

// The line boxes' block offsets.
L lines_of(const std::string & sheet, const std::string & body) {
  Page p(body, kBase + sheet);
  Context cx(p);
  Laid l;
  lay(cx, l);
  L out;
  EXPECT_EQ(l.refused, "");
  if (l.result) {
    Laid::lines(glay_layout_result_fragment(l.result), 0, out);
  }
  return out;
}

// The block offsets of the border boxes of `which`.
L boxes_of(const std::string & sheet, const std::string & body, const std::vector<const char *> & which) {
  Page p(body, kBase + sheet);
  Context cx(p);
  Laid l;
  lay(cx, l);
  EXPECT_EQ(l.refused, "");
  L out;
  for (const char * w : which) {
    out.push_back(l.y(p.el(w)));
  }
  return out;
}

double height_of(const std::string & sheet, const std::string & body, const char * which) {
  Page p(body, kBase + sheet);
  Context cx(p);
  Laid l;
  lay(cx, l);
  return l.height(p.el(which));
}

std::string refusal(const std::string & sheet, const std::string & body) {
  Page p(body, kBase + sheet);
  Context cx(p);
  Laid l;
  lay(cx, l);
  return l.refused;
}

const char * const kThree = "<div id=a class=s>X<br>X<br>X</div>";

} // namespace

// ---- how far ----

TEST(LineGrid, TheNextLineOfTheGridIsLessThanALineDown) {
  GLAY_LineGrid g{};
  g.active = true;
  g.pitch = U(30);
  g.baseline[GLAY_GRID_BASELINE_ALPHABETIC] = U(21);
  g.baseline[GLAY_GRID_BASELINE_TEXT_OVER] = U(5);
  g.baseline[GLAY_GRID_BASELINE_TEXT_UNDER] = U(25);
  for (int offset : {-300, -30, 0, 30, 90}) {
    g.offset = U(offset);
    for (int at = -65; at < 65; at++) {
      const int shift = glay_unit_to_raw(glay__line_grid_shift(&g, GLAY_GRID_BASELINE_ALPHABETIC, U(at))) / 64;
      EXPECT_GE(shift, 0) << at;
      EXPECT_LT(shift, 30) << at;
      EXPECT_EQ((at + shift - 21 + 300) % 30, 0) << at;
    }
    // Middles are at 15, 30, 45 and so on: between the over edge of a line and the under edge of the same one, or of the next.
    EXPECT_EQ(glay_unit_to_px(glay__line_grid_shift_center(&g, U(0), U(20))), 5);
    EXPECT_EQ(glay_unit_to_px(glay__line_grid_shift_center(&g, U(0), U(40))), 10);
    EXPECT_EQ(glay_unit_to_px(glay__line_grid_shift_center(&g, U(20), U(40))), 0);
  }
  // Where the middle is half a least unit off there is no nearer place, and a box there stays.
  g.offset = U(0);
  const GLAY_Unit one = glay_unit_from_raw(1, nullptr);
  EXPECT_EQ(glay_unit_to_raw(glay__line_grid_shift_center(&g, U(20), glay_unit_sub(U(40), one, nullptr))), 0);
}

// ---- line-snap ----

TEST(LineGrid, LinesMoveDownToABaselineOfTheGrid) {
  // The text's own figures: three lines of 20px on a grid of 30px. Their baselines, 16 down, go to 21, 51 and 81.
  EXPECT_EQ(lines_of("", kThree), (L{5, 35, 65}));
  EXPECT_EQ(height_of("", kThree, "#a"), 85) << "from its first line, unmoved, to its last";
  // "lines from h3 elements with line-snap: none ... do not shift to align to the grid, but their positions can change".
  EXPECT_EQ(lines_of("#n{line-snap:none}", "<div id=a class=s>X<div id=n>X</div>X</div>"), (L{5, 25, 65}));
  // What is on it stays, and a line of the root's own stays everywhere.
  EXPECT_EQ(lines_of("#a{line-height:30px}", kThree), (L{0, 30, 60}));
  EXPECT_EQ(lines_of("#a{line-height:30px} #b{height:1px}", std::string("<div id=b></div>") + kThree), (L{30, 60, 90}));
  // A taller line, whose baseline is 26 down, takes two of the grid's: 26 to 51, 81 (55 + 26) to 81.
  EXPECT_EQ(lines_of("#a{line-height:40px}", "<div id=a class=s>X<br>X</div>"), (L{25, 85}));
}

TEST(LineGrid, ALineIsOnTheGridToTheUnitHoweverManyAreBeforeIt) {
  std::string body = "<div id=a class=s>X";
  for (int i = 1; i < 60; i++) {
    body += "<br>X";
  }
  const L tops = lines_of("#a{line-height:20.3px}", body + "</div>");
  ASSERT_EQ(tops.size(), 60u);
  for (size_t i = 1; i < tops.size(); i++) {
    EXPECT_EQ(tops[i] - tops[i - 1], 30) << i;
  }
}

// Layout is in device px, and in 1/64 of one: at a ratio of 1.5 the grid's lines of 17.4px are 26.1 device px, 1670 units, once for the
// whole grid, and every line of it is a whole number of those down: no line's place goes to a whole device px.
TEST(LineGrid, AtARatioOfDevicePixelsEveryLineIsOnTheGridToTheUnit) {
  const AtRatio ratio(1.5);
  const std::string sheet = "html{font:10px/17.4px Ahem} .s{line-height:11.1px} .k{height:3.7px} #b{box-snap:block-start;height:5.3px} "
                            "i{float:left;width:60px;height:60.1px;shape-outside:circle(50%)} #f{width:105px}";
  std::string many = "<div class=s>X";
  for (int i = 1; i < 60; i++) {
    many += "<br>X";
  }
  many += "</div>";
  const auto units = [](double px) { return (int64_t)(px * 64); };
  // The text is 15 device px, 12 over its baseline. Half of what a line has over that is rounded down to whole device px: of the grid's lines of
  // 26.1 it is 5, of these of 16.65 none. So the grid's baselines are at 17 and theirs at 12, and the first line is 5 down: 320 units.
  const L lines = lines_of(sheet, many + "<div class=k></div>" + many + "<div class=k></div>" + many);
  ASSERT_EQ(lines.size(), 180u);
  for (size_t i = 0; i < lines.size(); i++) {
    ASSERT_EQ(units(lines[i]), 320 + 1670 * (int64_t)i) << "line " << i;
  }
  // The 60 lines end 1066 under the start of the last. A box after them goes to the next over edge.
  const L box = boxes_of(sheet, many + "<div id=b></div>", {"#b"});
  EXPECT_EQ(units(box[0]), 320 + 1670 * 60);
  // Beside a shape a line goes down until it has room, and from there to the grid: 30px have it beside the top of the circle, 80 under it.
  const L beside = lines_of(sheet, "<div class=k></div><div id=f class=s><i></i>XXX XXXXXXXX XXX XXXXXXXX XXX</div>");
  ASSERT_GE(beside.size(), 4u);
  bool skipped = false;
  for (size_t i = 0; i < beside.size(); i++) {
    EXPECT_EQ((units(beside[i]) - 320) % 1670, 0) << "line " << i << " beside the shape";
    skipped = skipped || (i > 0 && units(beside[i] - beside[i - 1]) > 1670);
  }
  EXPECT_TRUE(skipped) << "no line had to look for room";
}

TEST(LineGrid, ContainPutsTheMiddleOfALineBetweenTwoEdges) {
  // Middles at 15, 30, 45, 60...: 10 to 15, 35 to 45, 65 to 75.
  EXPECT_EQ(lines_of("#a{line-snap:contain}", kThree), (L{5, 35, 65}));
  // Lines of 40: 20 to 30, 70 to 75, 115 to 120.
  EXPECT_EQ(lines_of("#a{line-snap:contain;line-height:40px}", kThree), (L{10, 55, 100}));
}

TEST(LineGrid, EachDominantBaselineMeetsItsOwn) {
  // 10px text on lines of 10: over edge 0, under edge 10, middle 5, baseline 8.
  const auto first = [](const std::string & kind) {
    return lines_of("#a{font:10px/10px Ahem;dominant-baseline:" + kind + "}", "<div id=a class=s>X</div>").at(0);
  };
  EXPECT_EQ(first("alphabetic"), 13);
  EXPECT_EQ(first("text-top"), 5);
  EXPECT_EQ(first("text-bottom"), 15);
  EXPECT_EQ(first("central"), 10);
}

TEST(LineGrid, TheGridIsOfTheFirstAvailableFontAndTheStep) {
  // A step of 40 makes the root's lines 40 high, their baselines at 26 and 66.
  EXPECT_EQ(lines_of("html{line-height-step:40px} #a{line-height-step:0}", "<div id=a class=s>X<br>X</div>"), (L{10, 50}));
  EXPECT_EQ(lines_of("html{line-height:0}", kThree), (L{0, 20, 40})) << "lines of no height are everywhere";
  EXPECT_EQ(lines_of("html{zoom:2} #a{zoom:.5}", "<div id=a class=s>X</div>"), (L{26})) << "a grid of 60, its baseline at 42";
}

TEST(LineGrid, ABoxThatMakesAGridStartsItAtItsContent) {
  const std::string body = "<div id=g><div class=s>X<br>X</div></div>";
  EXPECT_EQ(lines_of("#g{line-grid:create;padding-top:7px}", body), (L{12, 42}));
  EXPECT_EQ(lines_of("#g{line-grid:create;font:10px/50px Ahem} .s{font-size:20px}", body), (L{12, 62})) << "baselines at 28 and 78";
  EXPECT_EQ(lines_of("#g{padding-top:7px}", body), (L{35, 65}));
  // The margins of its first child are its own: the grid is where it is once they are known, whatever is laid out for that.
  EXPECT_EQ(lines_of("#g{line-grid:create;margin-top:3px} .s{margin-top:9px}", body), (L{14, 44}));
  EXPECT_EQ(lines_of("#g{line-grid:create} .s{margin-top:9px;overflow:hidden}", body), (L{14, 44}));
  EXPECT_EQ(lines_of("#g{line-grid:create} .s{margin-top:9px} .f{float:left;width:10px;height:4px}",
                     "<div id=g><div class=f></div><div class=s>X<br>X</div></div>"),
      (L{14, 44}));
  // The root's margin moves the root and not the grid that is around it.
  EXPECT_EQ(lines_of("html{margin-top:7px}", kThree), (L{35, 65, 95}));
  // Its own lines are on it too.
  EXPECT_EQ(lines_of("#a{line-grid:create;margin-top:3px;line-height:30px}", kThree), (L{3, 33, 63}));
}

TEST(LineGrid, AnotherWritingModeMakesAGrid) {
  // Its own font's, from its content box; in its columns the over edge is at the block start in vertical-rl and at the end in vertical-lr.
  for (const char * mode : {"vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr"}) {
    const std::string sheet = std::string("#v{writing-mode:") + mode + ";margin-top:7px;height:100px;font:20px/50px Ahem} .s{text-orientation:sideways}";
    Page p("<div id=v><div id=a class=s>X</div></div>", kBase + sheet);
    Context cx(p);
    Laid l;
    lay(cx, l);
    ASSERT_TRUE(l.result) << mode << " " << l.refused;
    int32_t y = 0;
    const GLAY_Fragment * a = Laid::walk(glay_layout_result_fragment(l.result), p.el("#a"), 0, &y);
    ASSERT_TRUE(a && glay_fragment_child_count(a) == 1) << mode;
    EXPECT_EQ(glay_unit_to_px(glay_fragment_child_offset(a, 0).block_offset), 15) << mode << ": a line of 20 in the middle of one of 50";
  }
}

TEST(LineGrid, ALineMovedIsBrokenInTheRoomItHasThere) {
  // The first line is beside the float at 0, with room for one letter, and past it at 5.
  const std::string sheet = "#a{width:60px} .f{float:left;width:40px;height:4px}";
  EXPECT_EQ(lines_of(sheet, "<div id=a class=s><div class=f></div>X X X</div>"), (L{5, 35}));
  EXPECT_EQ(lines_of(sheet + ".f{height:18px}", "<div id=a class=s><div class=f></div>X X X</div>"), (L{5, 35}));
  EXPECT_EQ(lines_of(sheet + ".f{height:36px}", "<div id=a class=s><div class=f></div>X X X</div>"), (L{5, 35, 65}));
}

TEST(LineGrid, BoxesOfTheirOwnFormattingContextAreOnTheSameGrid) {
  for (const char * own : {"display:block", "display:flow-root", "overflow:hidden", "contain:layout"}) {
    const std::string sheet = std::string("#o{") + own + ";margin-top:13px;border-top:4px solid}";
    EXPECT_EQ(lines_of(sheet, "<div class=k></div><div id=o><div class=s>X<br>X</div></div>"), (L{35, 65})) << own;
  }
  // Below a float it does not fit beside, where it is put after it was laid out once.
  EXPECT_EQ(lines_of("#f{float:left;width:1200px;height:47px} #o{overflow:hidden;width:200px}",
                     "<div id=f></div><div id=o><div class=s>X</div></div>"),
      (L{65}));
}

// A region's part of a named flow is in the grid that is round the region, from where the region is.
TEST(LineGrid, TheContentOfARegionIsOnTheGridRoundIt) {
  const auto lay = [](const std::string & sheet, const std::string & regions) {
    return lines_of("#a{flow-into:n;orphans:1;widows:1} .r{flow-from:n} " + sheet, std::string(kThree) + "<div class=k></div>" + regions);
  };
  // As those of a box there: the places of a line of 20px are at 5, 35, 65.
  EXPECT_EQ(lay("", "<div class=r></div>"), (L{35, 65, 95}));
  EXPECT_EQ(lay(".r{margin-top:30px;padding-top:7px}", "<div class=r></div>"), (L{65, 95, 125}));
  EXPECT_EQ(lay(".r{line-grid:create}", "<div class=r></div>"), (L{15, 45, 75})) << "a grid of its own from 10 on";
  EXPECT_EQ(lay("", "<div class=r></div><div class=s>X</div>"), (L{35, 65, 95, 125})) << "what is below it";
  // Each region of a chain: the first has room for one line, and ends at 60; the other begins there.
  EXPECT_EQ(lay("#b{height:50px}", "<div id=b class=r></div><div class=r></div>"), (L{35, 65, 95}));
  EXPECT_EQ(lay("#b{height:47px}#c{margin-top:9px}", "<div id=b class=r></div><div id=c class=r></div>"), (L{35, 95, 125}));
  EXPECT_EQ(refusal("#a{flow-into:n} .r{flow-from:n;height:50px} .c{columns:2}", std::string(kThree) + "<div class=c><div class=r></div></div><div class=r></div>"),
      "line-grid: a region with an end in a fragmentainer");
}

// A box beside whose start the box in it finds no room begins without the margin of that; the grid then moves it by as much as the margin is.
TEST(LineGrid, ABoxThatIsMovedByTheMarginOfABoxInItThatHadNoRoom) {
  const std::string sheet = "#f{float:left;width:100px;height:7px} #p{width:120px;box-snap:block-start} #q{display:flow-root;width:60px;height:10px;margin-top:%}";
  for (const char * margin : {"5px", "4px", "0"}) {
    EXPECT_EQ(boxes_of(std::string(sheet).replace(sheet.find('%'), 1, margin), "<div id=f></div><div id=p><div id=q></div></div>", {"#p", "#q"}), (L{5, 35})) << margin; // (box-snap is inherited)
  }
}

// A region anywhere shows what a box does that begins a formatting context there.
TEST(LineGrid, TheContentOfARegionIsWhereThatOfABoxIs) {
  std::mt19937 random(11);
  const auto any = [&](int from, int to) { return from + static_cast<int>(random() % static_cast<unsigned>(to - from + 1)); };
  const char * const snaps[] = {"none", "none", "block-start", "block-end", "center", "baseline", "last-baseline"};
  const char * const outer[] = {"", "display:flow-root", "display:flex", "display:grid", "float:left", "box-snap:block-start", "box-snap:center", "columns:2;column-fill:auto;height:400px"};
  for (int k = 0; k < 300 && !testing::Test::HasFailure(); k++) {
    std::string text = "X", before;
    for (int n = any(0, 3); n; n--) {
      text += "<br>X";
    }
    for (int n = any(0, 2); n; n--) {
      before += "<div style='" + std::string(any(0, 1) ? "float:left;width:" + std::to_string(any(1, 5) * 20) + "px;" : "") + "height:" + std::to_string(any(1, 40)) + "px'></div>";
    }
    const std::string style = "width:" + std::to_string(any(1, 5) * 20) + "px;margin-top:" + std::to_string(any(0, 9)) + "px;padding-top:" + std::to_string(any(0, 9)) +
        "px;box-snap:" + snaps[any(0, 6)];
    const std::string open = before + "<div style='width:120px;" + outer[any(0, 7)] + "'>" + before + "<div class=r style='" + style + "'>", close = "</div></div><div class=s>X</div>";
    const std::string sheet = "#a{orphans:1;widows:1} ";
    const std::string content = "<div id=a class=s>" + text + "</div>";
    SCOPED_TRACE(open + content + close + style);
    EXPECT_EQ(lines_of(sheet + "#a{flow-into:n} .r{flow-from:n}", content + open + close), lines_of(sheet + ".r{display:flow-root}", open + content + close)) << k << open;
  }
}

// ---- box-snap ----

TEST(LineGrid, EachValueSnapsWhatItNames) {
  const auto top = [](const std::string & snap, const std::string & more = "") {
    return boxes_of("#a{box-snap:" + snap + "}" + more, "<div id=a class=k></div>", {"#a"}).at(0);
  };
  EXPECT_EQ(top("none"), 0);
  EXPECT_EQ(top("block-start"), 5);
  EXPECT_EQ(top("block-end"), 15);
  EXPECT_EQ(top("center"), 10) << "its middle at 15";
  EXPECT_EQ(top("center", ".k{height:30px}"), 0) << "at 15 already";
  EXPECT_EQ(top("center", ".k{height:40px}"), 10) << "at 30, between the first line's over edge and the second's under edge";
  EXPECT_EQ(top("baseline"), 0) << "it has no line box";
  const std::string two = "<div id=a>X<br>X</div>";
  EXPECT_EQ(boxes_of("#a{line-height:20px;box-snap:baseline}", two, {"#a"}), (L{5}));
  EXPECT_EQ(boxes_of("#a{line-height:20px;box-snap:last-baseline}", two, {"#a"}), (L{15})) << "36 to 51";
  EXPECT_EQ(boxes_of("#a{font:10px/10px Ahem;dominant-baseline:text-top;box-snap:baseline}", two, {"#a"}), (L{5}));
}

TEST(LineGrid, WhatFollowsABoxGoesOnFromWhereItIs) {
  const std::string sheet = ".a{box-snap:block-start} #a{margin-bottom:8px}";
  EXPECT_EQ(boxes_of(sheet, "<div id=a class='a k'></div><div id=b class=k></div><div id=c class='a k'></div>", {"#a", "#b", "#c"}),
      (L{5, 23, 35}));
  EXPECT_EQ(height_of(sheet, "<div id=p><div id=a class='a k'></div><div id=c class='a k'></div></div>", "#p"), 45);
}

TEST(LineGrid, ABoxMovesFromWhereItsMarginsPutIt) {
  // The parent begins where the margins that collapse put it, and the box is moved on in it.
  const std::string in = "<div id=p><div id=q><div id=a class=k></div></div></div>";
  EXPECT_EQ(boxes_of("#q{margin-top:8px} #a{margin-top:6px;box-snap:block-start}", in, {"#p", "#q", "#a"}), (L{8, 8, 35}));
  EXPECT_EQ(boxes_of("#q{margin-top:8px;box-snap:block-start} #a{margin-top:6px;box-snap:block-start}", in, {"#p", "#q", "#a"}), (L{8, 35, 35}));
  EXPECT_EQ(boxes_of("#q{margin-top:3px;box-snap:block-start} #a{margin-top:8px;box-snap:none}", in, {"#p", "#q", "#a"}), (L{8, 35, 35}));
  EXPECT_EQ(boxes_of("#b{margin-bottom:6px} #a{margin-top:9px;box-snap:block-start}", "<div id=b class=k></div><div id=a class=k></div>", {"#a"}),
      (L{35}))
      << "from 19";
  EXPECT_EQ(boxes_of("#f{float:left;width:10px;height:36px} #a{clear:left;box-snap:block-start}",
                     "<div id=f></div><div id=a class=k></div>", {"#a"}),
      (L{65}));
  // "If the box is an empty block that could be collapsed through, then this property has no effect".
  EXPECT_EQ(boxes_of("#a{margin:3px 0 4px;box-snap:block-start}", "<div class=k></div><div id=a></div><div id=b class=k></div>", {"#a", "#b"}),
      (L{13, 14})) << "in it the lower margin has no part (CSS 2, 8.3.1)";
}

TEST(LineGrid, ABoxUsesItsParentsGridAndNotItsOwn) {
  EXPECT_EQ(boxes_of("#g{line-grid:create;margin-top:7px} #a{box-snap:block-start}", "<div id=g><div id=a class=k></div></div>", {"#g", "#a"}),
      (L{7, 12}));
  EXPECT_EQ(boxes_of("#a{line-grid:create;box-snap:block-start;font:20px/70px Ahem}", "<div id=a class=k></div>", {"#a"}), (L{5}));
  // The root's parent is the initial containing block.
  EXPECT_EQ(boxes_of("html{margin-top:7px;box-snap:block-start} body{box-snap:none}", "", {"html", "body"}), (L{35, 35}));
}

TEST(LineGrid, ABoxAndTheLinesInItBothMeetTheGrid) {
  // The lines are where the grid is once the box is there: 5 + 16 is 21.
  EXPECT_EQ(lines_of("#o{overflow:hidden;box-snap:block-start} ", "<div class=k></div><div id=o><div class=s>X</div></div>"), (L{35}));
  EXPECT_EQ(lines_of("#o{overflow:hidden;box-snap:block-start} .s{box-snap:none}", "<div class=k></div><div id=o><div class=s>X</div></div>"), (L{35}));
  EXPECT_EQ(boxes_of("#o{overflow:hidden;box-snap:block-end} .s{box-snap:none}", "<div class=k></div><div id=o><div class=s>X<br>X</div></div>", {"#o"}),
      (L{10})) << "its lines go to 35 and 65, so that it ends at 85, an under edge";
}

// CSS Line Grid 1, "Interacting with other alignments": the lines are snapped "as if the layout constraint does not apply", the box is, and
// "exactly one line box shift or space at the beginning or end of the block" is adjusted, "the smallest shift needed to achieve the result
// without causing overflow". A line of 20px has its baseline at 16, so that it is on the grid at 5, 35, 65; the under edges are at 25, 55, 85,
// and the middles between an over and an under edge at every 15.
struct Snapped {
  double y, height, line;
  uint64_t layouts = 0;
  bool operator==(const Snapped & o) const { return y == o.y && height == o.height && line == o.line; }
};
std::ostream & operator<<(std::ostream & o, const Snapped & s) {
  return o << "at " << s.y << ", " << s.height << " tall, its first line at " << s.line;
}

Snapped snapped(const std::string & rule, double from = 0, const std::string & body = "<div id=a class=s>X</div>") {
  Page p("<div style='height:" + std::to_string(from) + "px'></div>" + body, kBase + "#a{" + rule + "}");
  Context cx(p);
  Laid l;
  lay(cx, l);
  EXPECT_EQ(l.refused, "") << rule;
  L lines;
  if (l.result) {
    Laid::lines(glay_layout_result_fragment(l.result), 0, lines);
  }
  return {l.y(p.el("#a")), l.height(p.el("#a")), lines.empty() ? -1 : lines[0], glay_context_stats(cx.c).layouts};
}

TEST(LineGrid, ACenteredBoxTakesTheSmallerOfTwoAdjustments) {
  // Its line is on the grid and its middle between two edges, with 4px over the line that are put under it too.
  EXPECT_EQ(snapped("box-snap:center"), (Snapped{5, 20, 5})) << "nothing is needed once the line needs no shift";
  EXPECT_EQ(snapped("box-snap:center;padding-top:4px"), (Snapped{1, 28, 5})) << "4px at the end, not 26 at the line";
  EXPECT_EQ(snapped("box-snap:center;padding-bottom:4px"), (Snapped{1, 28, 5})) << "4px at the line, not 26 at the end";
  EXPECT_EQ(snapped("box-snap:center;padding-top:14px"), (Snapped{21, 48, 35})) << "14 at the end, not 16 at the line";
  EXPECT_EQ(snapped("box-snap:center;padding-top:16px"), (Snapped{5, 50, 35})) << "14 at the line, not 16 at the end";
  EXPECT_EQ(snapped("box-snap:center;padding-top:15px"), (Snapped{5, 50, 35})) << "as much either way: the line's";
  EXPECT_EQ(snapped("box-snap:center;padding-top:30px"), (Snapped{5, 50, 35})) << "a whole line of the grid needs nothing";
  EXPECT_EQ(snapped("box-snap:center;padding-top:34px"), (Snapped{1, 58, 35})) << "and more than one, what is over";
  EXPECT_EQ(snapped("box-snap:center;padding-top:4px", 2), (Snapped{31, 28, 35})) << "it is shifted down, never up to 1";
  EXPECT_EQ(snapped("box-snap:center;padding-top:4px", 1), (Snapped{1, 28, 5}));
}

TEST(LineGrid, ACenteredBoxWithLinesBetweenTheEdges) {
  // `contain` puts a line every half line of the grid: the middle of one of 20px is at 15, 30, 45.
  EXPECT_EQ(snapped("box-snap:center;line-snap:contain;padding-bottom:4px"), (Snapped{1, 28, 5}));
  EXPECT_EQ(snapped("box-snap:center;line-snap:contain;padding-bottom:4px", 4), (Snapped{16, 28, 20})) << "not a whole line further";
  EXPECT_EQ(snapped("box-snap:center;line-snap:contain;border-top:3px solid;line-height:30px"), (Snapped{12, 36, 15}));
}

TEST(LineGrid, ABoxThatEndsOnTheGridHasSpaceAtItsEnd) {
  EXPECT_EQ(snapped("box-snap:block-end"), (Snapped{0, 25, 5})) << "its line is 5 down, and it ends at 25";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:4px"), (Snapped{0, 55, 5})) << "29 and 26";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:26px"), (Snapped{0, 55, 5})) << "51 and 4";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:30px"), (Snapped{0, 55, 5})) << "a whole line of the grid";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:34px"), (Snapped{0, 85, 5})) << "59 and 26";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:4px", 7), (Snapped{7, 78, 35})) << "35, 55, 59 and 26";
}

TEST(LineGrid, ABoxOnTheGridByABaselineOfItsLines) {
  const std::string none = "<div class=s style='box-snap:none;line-snap:none'>X</div>", on = "<div class=s style='box-snap:none'>X</div>";
  EXPECT_EQ(snapped("box-snap:baseline"), (Snapped{0, 25, 5})) << "the line is there already";
  EXPECT_EQ(snapped("box-snap:last-baseline", 0, "<div id=a class=s>X<br>X</div>"), (Snapped{0, 55, 5}));
  EXPECT_EQ(snapped("box-snap:baseline", 0, "<div id=a>" + none + on + "</div>"), (Snapped{5, 50, 5})) << "its first line takes the box, 16 to 21, and the second goes to 35";
  EXPECT_EQ(snapped("box-snap:last-baseline", 0, "<div id=a>" + none + on + "</div>"), (Snapped{0, 55, 0}));
  // Where no place settles it is where the first shift puts it, which is that of the box as it is without one.
  EXPECT_EQ(snapped("box-snap:last-baseline", 0, "<div id=a>" + on + none + "</div>"), (Snapped{10, 65, 35}))
      << "the last line is 10 above the grid wherever the first is on it";
  EXPECT_EQ(snapped("box-snap:baseline;line-snap:contain;font:10px/20px Ahem", 0, "<div id=a>X</div>"), (Snapped{3, 22, 5}))
      << "at 0 its line is at 5 and has its baseline at 18; at 3 the line has its middle on the grid at 5 again, and then not its baseline";
  EXPECT_EQ(snapped("box-snap:baseline;padding-top:35px"), (Snapped{0, 55, 35})) << "more than a line of the grid down";
}

TEST(LineGrid, ABoxThatNoPlaceSettlesNearAnExclusion) {
  // Moved by what its last line lacks it lacks as much again, on and on down, which is known once it is under all that is round it.
  const std::string both = "<div id=a><div class=s style='box-snap:none'>X</div><div class=s style='box-snap:none;line-snap:none'>X</div></div>";
  const std::string sheet = "#a{box-snap:last-baseline} b{position:absolute;wrap-flow:both;left:200px;top:0;width:20px;height:50px}";
  EXPECT_EQ(boxes_of(sheet, both, {"#a"}), (L{10}));
  EXPECT_EQ(boxes_of(sheet, "<b></b>" + both, {"#a"}), (L{10}));
  // One that moves on to the same place in the lines of the grid, but beside other of its lines, is not there again. The five words are two on a
  // line, or one beside the exclusion: five lines, then four, and three, whose last is on the grid.
  EXPECT_EQ(boxes_of("#a{box-snap:last-baseline;width:100px} b{position:absolute;wrap-flow:both;left:50px;top:0;width:50px;height:225px}",
                "<b></b><div id=a><div class=s style='box-snap:none'>X</div><div class=s style='box-snap:none;line-snap:none'>XX XX XX XX XX</div></div>", {"#a"}),
      (L{160}));
}

TEST(LineGrid, TheRootThatNoPlaceSettles) {
  // As the box above whose last line is 10 above the grid wherever its first is on it.
  const std::string sheet = "html{box-snap:last-baseline} body{box-snap:none} .s{box-snap:none} .o{line-snap:none}", body = "<div class=s>X</div><div class='s o'>X</div>";
  EXPECT_EQ(boxes_of(sheet, body, {"html"}), (L{10}));
  EXPECT_EQ(lines_of(sheet, body), (L{35, 55}));
}

TEST(LineGrid, ABoxThatCannotGrowIsMovedAsItIs) {
  // Space at the end of a box whose height is its own changes nothing, nor does what its line is moved by. Its middle has two places in a
  // line of the grid, and its end one.
  EXPECT_EQ(snapped("box-snap:center;height:40px"), (Snapped{25, 40, 35})) << "10 for its line, and not 25 from the middle above, which overflows";
  EXPECT_EQ(snapped("box-snap:block-end;height:40px"), (Snapped{15, 40, 35}));
  EXPECT_EQ(snapped("box-snap:center;min-height:40px"), (Snapped{25, 40, 35}));
  // 4px more would overflow a box held to 2 more than its line, and 26 all the more: it is as tall as it may be.
  EXPECT_EQ(snapped("box-snap:center;padding-top:4px;max-height:22px"), (Snapped{17, 26, 35}));
  EXPECT_EQ(snapped("box-snap:center;padding-top:4px;max-height:24px"), (Snapped{1, 28, 5})) << "just as much as it needs";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:4px;max-height:22px"), (Snapped{29, 26, 35}));
  EXPECT_EQ(snapped("box-snap:block-end;line-snap:contain;padding:7px 0 16px;max-height:34px", 13), (Snapped{28, 57, 35}))
      << "at 13 it wants 29px more and may have 14; its line has a place 15 further down too";
  EXPECT_EQ(snapped("box-snap:block-end;padding:10px 0 31px;max-height:50px", 26), (Snapped{55, 90, 65}))
      << "at 26 it is 90 tall with its line 29 down, and may be 91: at 55 it is 61, and the 29 are at its end";
  EXPECT_EQ(snapped("box-snap:block-end;line-snap:contain;height:27px"), (Snapped{28, 27, 35})) << "from 0 its line has a place at 5, and its end none there";
  const uint64_t once = snapped("box-snap:block-end").layouts;
  EXPECT_EQ(snapped("box-snap:center;padding-top:4px;max-height:22px").layouts, once + 1) << "where it belongs is known when it was laid out once";
  EXPECT_EQ(snapped("box-snap:block-end;padding-bottom:4px;max-height:22px").layouts, once + 1);
  EXPECT_EQ(snapped("box-snap:block-end;padding:10px 0 31px;max-height:50px", 26).layouts, once + 1);
  EXPECT_EQ(snapped("box-snap:block-end;line-snap:contain;height:27px").layouts, once + 1);
}

// A box that is as tall as its `min-height` until its line is shifted by more than it leaves.
TEST(LineGrid, ABoxWithALeastHeightGrowsFromThere) {
  EXPECT_EQ(snapped("box-snap:center;min-height:24px"), (Snapped{3, 24, 5})) << "2px at the line, which makes it no taller";
  EXPECT_EQ(snapped("box-snap:center;min-height:24px;padding-bottom:10px"), (Snapped{25, 40, 35})) << "10px at the line, 4 of them for nothing, and not 16 at the end";
  EXPECT_EQ(snapped("box-snap:center;min-height:24px;padding-top:10px"), (Snapped{25, 40, 35})) << "6px at the end, not 20 at the line";
  EXPECT_EQ(snapped("box-snap:center;line-snap:contain;padding:10px 0 25px"), (Snapped{10, 70, 20}))
      << "15px at the end: by as much at the line it would be on the grid before that";
  EXPECT_EQ(snapped("box-snap:block-end;min-height:24px"), (Snapped{0, 25, 5}));
  EXPECT_EQ(snapped("box-snap:block-end;min-height:40px"), (Snapped{0, 55, 5}));
}

// Lines beside floats are others at other places. Whatever they are there, all is on the grid in the end, and nothing is refused.
TEST(LineGrid, ABoxBesideFloatsIsOnTheGridWithItsLines) {
  unsigned state = 7;
  const auto pick = [&](unsigned n) {
    state = state * 1103515245u + 12345u;
    return (state >> 16) % n;
  };
  const auto px = [&](const char * name, unsigned n) { return std::string(";") + name + ":" + std::to_string(pick(n)) + "px"; };
  const auto off = [](double at, double of) {
    const double rest = std::fmod(at, of);
    return std::min(rest, of - rest);
  };
  uint64_t layouts = 0;
  for (int i = 0; i < 300; i++) {
    const bool center = pick(2), contain = pick(2);
    std::string rule = std::string("box-snap:") + (center ? "center" : "block-end") + (contain ? ";line-snap:contain" : "") + px("padding-top", 12) + px("padding-bottom", 34);
    rule += pick(3) ? "" : ";max-height:" + std::to_string(20 + pick(60)) + "px";
    rule += pick(3) ? "" : ";min-height:" + std::to_string(20 + pick(60)) + "px";
    rule += pick(2) ? ";width:60px" : "";
    const std::string body = "<div style='float:left" + px("width", 60) + px("height", 70) + "'></div><div id=a class=s>XXX XX XXX X</div>";
    const Snapped s = snapped(rule, pick(31), body);
    layouts += s.layouts;
    /* (half the least unit for a middle; the under edges are at 25, 55 and so on) */
    EXPECT_LE(center ? off(s.y + s.height / 2, 15) : off(s.y + s.height + 5, 30), 1.0 / 64) << s << " " << rule << " " << body;
    EXPECT_LE(off(s.line + 25, contain ? 15 : 30), 1.0 / 64) << s << " " << rule << " " << body;
  }
  EXPECT_LE(layouts, 2160u) << "seven for a page, two of them of the box";
}

TEST(LineGrid, ABoxRoundABoxOnTheGridIsOnItToo) {
  const std::string in = "<div id=a><div id=b><div class=s>X</div></div></div>";
  // Each has 4px over the line in it and gets as much under it: 1 + 4 is where the inner one needs nothing.
  Page p(in, kBase + "div{box-snap:none} #a,#b{box-snap:center;padding-top:4px}");
  Context cx(p);
  Laid l;
  lay(cx, l);
  EXPECT_EQ(l.refused, "");
  EXPECT_EQ((L{l.y(p.el("#a")), l.height(p.el("#a")), l.y(p.el("#b")), l.height(p.el("#b"))}), (L{27, 36, 31, 28}));
  // The root is in the grid of the initial containing block.
  Page q("<div class=s>X</div>", kBase + "html{box-snap:center;padding-top:4px} body,div{box-snap:none}");
  Context cq(q);
  Laid r;
  lay(cq, r);
  EXPECT_EQ(r.refused, "");
  EXPECT_EQ((L{r.y(q.el("html")), r.height(q.el("html")), r.y(q.el(".s"))}), (L{1, 28, 5}));
}

TEST(LineGrid, ABoxBesideAFloatIsPlacedWhereItIsMovedTo) {
  // Beside the first float it is 0 down and moves to 5, still beside; at 60 wide more it fits only below it.
  const std::string body = "<div id=f></div><div id=a class=k></div>";
  EXPECT_EQ(boxes_of("#f{float:left;width:100px;height:47px} #a{overflow:hidden;box-snap:block-start}", body, {"#a"}), (L{5}));
  EXPECT_EQ(boxes_of("#f{float:left;width:1200px;height:47px} #a{overflow:hidden;width:200px;box-snap:block-start}", body, {"#a"}), (L{65}));
}

// ---- what depends on what ----

// Every box and every line, before and after edits that move them, against a page laid out from nothing.
TEST(LineGrid, ALayoutKeptFromBeforeIsTheOneMadeAnew) {
  const char * const body = "<div id=e0><div id=e1>X X X</div><div id=e2><div id=e3>X X X X</div><div id=e4></div></div></div><div id=e5><div id=e6>X "
                            "X</div></div><div id=e7>X</div>";
  const char * const ids[] = {"#e0", "#e1", "#e2", "#e3", "#e4", "#e5", "#e6", "#e7"};
  const std::string sheet = "html{font:10px/14px Ahem} .n{line-snap:baseline} .o{line-snap:contain;line-height:11px} .g{line-grid:create} .h{height:9px}"
                            ".m{margin:5px 0 3px} .p{padding:4px 0} .r{overflow:hidden} .f{float:left;width:35px;height:17px} .w{width:45px}"
                            ".s{box-snap:block-start} .l::first-letter{initial-letter:2} .q{float:left} .e{box-snap:block-end} .c{box-snap:center} .b{box-snap:baseline;line-height:17px} .t{display:none}";
  const char * const classes[] = {"", "n", "o", "g", "h", "m", "p", "r", "f", "w", "s", "e", "c", "b", "t", "n g", "s m", "e r", "c w r", "n m w", "s g n", "b r", "n l", "l", "n l q", "o l q", "g l", "n q", "l m w"};
  std::mt19937 rng(20261222);
  size_t compared = 0, refused = 0;
  for (int seq = 0; seq < 20; seq++) {
    Page live(body, sheet), shadow(body, sheet);
    Context inc(live);
    for (int step = 0; step < 14; step++) {
      const char * id = ids[rng() % 8];
      const char * to = classes[rng() % (sizeof classes / sizeof classes[0])];
      for (Page * page : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(page->el(id), nullptr, nullptr, "class", to, std::strlen(to)), GMARK_TREE_OK);
      }
      const GLAY_Change change = {live.el(id), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
      Context fresh(shadow);
      Laid a, b;
      lay(inc, a, 2 + step);
      lay(fresh, b, 2 + step);
      ASSERT_EQ(a.refused, b.refused);
      refused += !a.refused.empty();
      if (!a.result || !b.result) {
        continue;
      }
      L x, y;
      Laid::lines(glay_layout_result_fragment(a.result), 0, x);
      Laid::lines(glay_layout_result_fragment(b.result), 0, y);
      for (const char * i : ids) {
        x.push_back(a.y(live.el(i)));
        x.push_back(a.height(live.el(i)));
        y.push_back(b.y(shadow.el(i)));
        y.push_back(b.height(shadow.el(i)));
      }
      ASSERT_EQ(x, y) << "sequence " << seq << " step " << step;
      compared++;
    }
  }
  EXPECT_GT(compared, 200u) << refused << " refused";
}

// A box that makes its grid has it wherever it is, and one that has another's is laid out again where that is elsewhere.
TEST(LineGrid, ABoxWithItsOwnGridIsKeptWhereverItGoes) {
  const auto again = [](const std::string & rule, const char * height, const char * line = "s") {
    std::string body = "<div id=a class=k></div>";
    for (int i = 0; i < 30; i++) {
      body += std::string("<div class=g><div class=") + line + ">X</div></div>";
    }
    Page p(body, kBase + ".g{height:30px;" + rule + "}");
    Context cx(p);
    Laid first, second;
    lay(cx, first);
    EXPECT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "style", height, std::strlen(height)), GMARK_TREE_OK);
    const GLAY_Change change = {p.el("#a"), GLAY_CHANGE_STYLE};
    EXPECT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    const uint64_t before = glay_context_stats(cx.c).layouts;
    lay(cx, second, 2);
    return glay_context_stats(cx.c).layouts - before;
  };
  for (const char * own : {"", "overflow:hidden;"}) {
    const uint64_t bare = again(own, "height:11px", "none");
    EXPECT_LE(again(std::string(own) + "line-grid:create", "height:11px"), bare) << own;
    EXPECT_GE(again(own, "height:11px"), bare + 30) << own;
    EXPECT_LE(again(own, "height:40px"), bare) << own << "a whole line lower";
  }
}

// A box is laid out where it is and where it is moved to; one in it is then where it was put, so that the work is not doubled by each.
TEST(LineGrid, NestedBoxesAreNotLaidOutTwiceForEachRoundThem) {
  size_t refused = 0;
  const auto layouts = [&](int depth, const std::string & rule) {
    std::string body, end;
    for (int i = 0; i < depth; i++) {
      body += i % 2 ? "<div class='n o'>" : "<div class=n>";
      end += "</div>";
    }
    Page p(body + "X" + end, kBase + ".n{" + rule + "} .o{overflow:hidden}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    refused += !l.refused.empty();
    return glay_context_stats(cx.c).layouts;
  };
  for (const char * rule : {"box-snap:block-start", "box-snap:block-end", "box-snap:center", "box-snap:baseline;line-snap:baseline;line-height:20px",
           "box-snap:block-start;padding-top:1px", "box-snap:center;border-top:3px solid;line-snap:baseline;line-height:20px",
           "box-snap:block-end;border-top:3px solid;line-snap:baseline;line-height:20px", "box-snap:center;padding:1px 0 2px;line-snap:contain;line-height:20px",
           "box-snap:center;border-top:3px solid;line-snap:contain", "box-snap:last-baseline;margin:3px 0;padding:5px 0 1px;line-snap:contain;line-height:17px"}) {
    const uint64_t ten = layouts(10, rule), twenty = layouts(20, rule);
    /* What is round a box puts it at a few places more for each that is round it, and never at twice as many. */
    EXPECT_LE(ten, 10u * 10) << rule;
    EXPECT_LE(twenty, 20u * 20) << rule;
  }
  EXPECT_LE(refused, 6u) << "of the ten and the twenty, where no place settles all";
  refused = 0;
  EXPECT_LE(layouts(40, "box-snap:center;border-top:3px solid;line-snap:contain"), 2u * 40 + 3);
  EXPECT_LE(layouts(40, "box-snap:center;padding:1px 0 2px;line-snap:contain;line-height:20px"), 40u * 40);
  EXPECT_EQ(refused, 0u);
}

// The items of a flex or grid container, and positioned boxes, are where they are once they are laid out. The lines of 20px have a place at 5, 35, 65.
TEST(LineGrid, ItemsAndPositionedBoxesAreToldWhereTheyAre) {
  const std::string s = "<div class=s>X</div>";
  EXPECT_EQ(lines_of("#o{display:flex}", "<div id=o>" + s + "</div>"), (L{5}));
  EXPECT_EQ(lines_of("#o{display:flex;margin-top:7px}", "<div id=o>" + s + "</div>"), (L{35}));
  EXPECT_EQ(lines_of("#o{display:flex;padding-top:7px;line-grid:create;margin-top:3px}", "<div id=o>" + s + "</div>"), (L{15})) << "its own grid, from its content";
  EXPECT_EQ(lines_of("#o{display:flex;flex-direction:column}", "<div id=o>" + s + "<div style='height:11px;flex:none'></div>" + s + "</div>"), (L{5, 65}))
      << "the second item is at 36";
  EXPECT_EQ(lines_of("#o{display:grid;grid-row-gap:3px}", "<div id=o>" + s + s + s + "</div>"), (L{5, 35, 65})) << "at 0, 28 and 58";
  EXPECT_EQ(lines_of("#o{display:grid} .k{margin-top:4px}", "<div id=o><div class=k><div>" + s + "</div></div></div>"), (L{5})) << "through a box in the item";
  EXPECT_EQ(lines_of("#o{position:absolute;top:12px}", "<div id=o>" + s + "</div>"), (L{35}));
  EXPECT_EQ(lines_of("#o{position:relative;margin-top:7px} #i{position:absolute;top:3px}", "<div id=o><div id=i>" + s + "</div></div>"), (L{35}));
  EXPECT_EQ(lines_of("#o{position:relative;margin-top:7px;height:90px} #i{position:absolute;bottom:2px;height:40px}", "<div id=o><div id=i>" + s + "</div></div>"), (L{65}))
      << "at 55, which only its height says";
}

// So are a float, beside its block's boxes or in its text, and an atomic inline, which its line places.
TEST(LineGrid, FloatsAndAtomicInlinesAreToldWhereTheyAre) {
  const std::string s = "<div class=s>X</div>", o = "<div id=o>" + s + "</div>";
  EXPECT_EQ(lines_of("#o{float:left}", o), (L{5}));
  EXPECT_EQ(lines_of("#o{float:left;margin-top:7px}", o), (L{35}));
  EXPECT_EQ(lines_of("#o{float:left}", "<div class=k></div>" + o), (L{35})) << "from 10";
  EXPECT_EQ(lines_of(".f{float:left;clear:left}", "<div class=f>" + s + "</div><div class=f>" + s + "</div><div class=f>" + s + "</div>"), (L{5, 35, 65}))
      << "at 0, 25 and 55";
  EXPECT_EQ(lines_of("#o{float:left;position:relative;top:4px}", o), (L{9})) << "it is moved with its lines, off the grid";
  EXPECT_EQ(lines_of("#o{float:left;margin-top:8px}", "<div class=k></div><p style='margin:0'>" + o + "</p>"), (L{35})) << "at 18";
  EXPECT_EQ(boxes_of("#o{float:left;margin-top:8px}", "<div class=k></div>X" + o, {".s"}), (L{18}));
  EXPECT_EQ(height_of("#o{float:left;margin-top:8px}", "<div class=k></div>X" + o, "#o"), 37) << "17 over a line of 20: 34 to 51";
  // An inline-block's baseline is its line's, 21 down in the line it is on.
  EXPECT_EQ(height_of("#o{display:inline-block}", o, "#o"), 25);
  EXPECT_EQ(height_of("#o{display:inline-block;padding-top:10px}", o, "#o"), 55) << "26 to 51";
  EXPECT_EQ(height_of("#o{display:inline-block}", "<div class=k></div>" + o, "#o"), 45) << "from 10, 26 to 51";
  EXPECT_EQ(height_of("#o{display:inline-block;position:relative;top:4px}", o, "#o"), 25);
  EXPECT_EQ(height_of("#o{display:inline-block} b{position:relative;top:4px}", "<b><i>" + o + "</i></b>", "#o"), 25);
  std::string many;
  for (int i = 0; i < 9; i++) {
    many += "<div class=f>" + s + "</div>X<br>";
  }
  EXPECT_EQ(refusal(".f{display:inline-block;padding-top:3px}", many), "");
}

// And the cells of a table, whose rows are as far down as those before them are tall.
TEST(LineGrid, CellsAreToldWhereTheirRowsAre) {
  const std::string s = "<div class=s>X</div>", table = "table{border-spacing:0}td{padding:0;vertical-align:top}";
  EXPECT_EQ(lines_of(table, "<table><tr><td>" + s + "<tr><td>" + s + "<tr><td>" + s + "</table>"), (L{5, 35, 65})) << "at 0, 25 and 55";
  EXPECT_EQ(lines_of(table + "table{border-spacing:3px;margin-top:4px}", "<table><tr><td>" + s + "<tr><td>" + s + "</table>"), (L{35, 65})) << "at 7 and 58";
  EXPECT_EQ(lines_of(table + "tr{height:40px}", "<table><tr><td>" + s + "<tr><td>" + s + "</table>"), (L{5, 65})) << "at 0 and 40";
  EXPECT_EQ(lines_of(table, "<table><caption><div class=k></div></caption><tr><td>" + s + "</table>"), (L{35})) << "under 10 of a caption";
  EXPECT_EQ(lines_of(table, "<table><thead><tr><td><div class=k></div><tbody><tr><td rowspan=2>" + s + "<td><div class=k></div><tr><td>" + s + "</table>"),
      (L{35, 35})) << "at 10, and at 20";
  EXPECT_EQ(lines_of(table + "tr{visibility:collapse}tr+tr{visibility:visible}", "<table><tr><td><div class=k></div><tr><td>" + s + "</table>"), (L{5}))
      << "a row that is not there";
  EXPECT_EQ(lines_of("#o{display:table}", "<div id=o>" + s + "</div>"), (L{5}));
  EXPECT_EQ(lines_of(table + "tr{position:relative}#p{position:absolute;top:0}", "<table><tr><td>" + s + "<tr><td><div class=k></div><div id=p>" + s + "</div></table>"),
      (L{5, 35})) << "a positioned box that a row at 25 contains";
  EXPECT_EQ(refusal("#o{display:table;writing-mode:vertical-rl;margin-top:3px}", "<div id=o>" + s + "</div>"), "") << "which has a grid of its own";
  EXPECT_EQ(lines_of(table, "<div style='display:flex;margin-top:9px'><table><tr><td>" + s + "</table></div>"), (L{35}));
  EXPECT_EQ(lines_of(table, "<table><tr><td style='vertical-align:middle'>" + s + "<td style='height:90px'></table>"), (L{35})) << "20 in 90: there already";
  EXPECT_EQ(lines_of(table + "td{vertical-align:baseline}", "<table><tr><td>" + s + "<td><div style='padding-top:30px;line-height:30px'>X</div></table>"), (L{35, 30}))
      << "on one baseline, 51 down";
  // Rows that are as tall as their cells are guessed right at once, and one that is not moves all after it once.
  const auto layouts = [&](const std::string & rule) {
    std::string rows;
    for (int i = 0; i < 200; i++) {
      rows += "<tr><td>" + s;
    }
    Page p("<table>" + rows + "</table>", kBase + table + rule);
    Context cx(p);
    Laid l;
    lay(cx, l);
    EXPECT_EQ(l.refused, "");
    return glay_context_stats(cx.c).layouts;
  };
  EXPECT_LE(layouts(""), 200u * 2 + 20);
  EXPECT_LE(layouts("tr{height:33px}"), 200u * 6 + 20);
}

// "Line snap as if the layout constraint does not apply", "apply the layout constraint to the block", and "adjust exactly one line box shift or
// space at the beginning or end of the block", the smallest. A line of 20px has its baseline 16 down; those of the grid are at 21, 51, 81, 111.
TEST(LineGrid, WhatIsAlignedAndOnTheGridHasOneAdjustment) {
  const std::string s = "<div class=s>X</div>", o = "<div id=o><div id=i>" + s + "</div></div>";
  // In the middle a shift of the first line moves it by half of that, and so does space at the end.
  EXPECT_EQ(lines_of("#a{height:200px;align-content:center}", kThree), (L{65, 95, 125})) << "80 at 60, the baseline at 76: a shift of 10, and not space of 50";
  EXPECT_EQ(lines_of("#a{height:170px;align-content:center}", kThree), (L{35, 65, 95})) << "at 45, the baseline at 61: space of 20, and not a shift of 40";
  EXPECT_EQ(lines_of("#a{height:180px;align-content:center;padding-top:5px;margin-top:3px}", kThree), (L{65, 95, 125})) << "at 58, 74: a shift of 14";
  // At the end only space moves it.
  EXPECT_EQ(lines_of("#a{height:200px;align-content:end}", kThree), (L{95, 125, 155})) << "at 120, 136: space of 25";
  EXPECT_EQ(lines_of("#o{display:flex;height:100px;align-items:end}", o), (L{65})) << "at 80, 96: space of 15";
  EXPECT_EQ(lines_of("#o{display:flex;height:100px;align-items:center}", o), (L{35})) << "at 40, 56: space of 10, and not a shift of 50";
  EXPECT_EQ(lines_of("#o{display:grid;height:100px;align-items:end}", o), (L{65}));
  EXPECT_EQ(lines_of("#o{position:relative;height:100px} #i{position:absolute;bottom:0}", o), (L{65}));
  EXPECT_EQ(lines_of("#o{position:relative;height:100px} #i{position:absolute;inset:0;margin:auto 0;height:fit-content}", o), (L{35}));
  EXPECT_EQ(height_of("#i{display:inline-block;vertical-align:bottom} b{display:inline-block;height:90px}", "<b></b><div id=i>" + s + "</div>", "#i"), 34)
      << "on a line of 99, at 79, 95: space of 14";
  EXPECT_EQ(lines_of("#o{display:flex;height:100px;align-items:end} #i{max-height:20px}", o), (L{95})) << "it stays at 80, and the line leaves it";
  // Items one after another, each moved by the ones after it.
  const std::string two = "<div id=o><div>" + s + "</div><div>" + s + "</div></div>";
  EXPECT_EQ(lines_of("#o{display:flex;flex-direction:column;height:100px;justify-content:end}", two), (L{35, 65})) << "space of 15, then of 10";
  EXPECT_EQ(refusal("#o{display:flex;flex-direction:column;height:200px;justify-content:center}", two), "line-grid: a box whose place in its line grid does not settle")
      << "either moves the other by half of what it grows by, and neither has a smallest adjustment of its own: 25 under the second is the text's";
}

TEST(LineGrid, ManyItemsMoveOneAnother) {
  // Each is a line of the grid high once the ones before it are on it, or after it at the end of the column: nothing is left between them.
  std::string many = "<div id=o>";
  L down, up;
  for (int i = 0; i < 40; i++) {
    many += "<div class=s>X</div>";
    down.push_back(5 + 30 * i);
    up.push_back(3000 - 30 * (40 - i) + 5);
  }
  many += "</div>";
  EXPECT_EQ(lines_of("#o{display:flex;flex-direction:column} .s{box-snap:none}", many), down);
  EXPECT_EQ(lines_of("#o{display:grid} .s{box-snap:none}", many), down);
  EXPECT_EQ(lines_of("#o{display:flex;flex-direction:column;height:3000px;justify-content:end} .s{box-snap:none}", many), up);
}

// The rectangles of `like`'s boxes in fragmentainers `high` tall (fragments.h).
std::string broken(const std::string & sheet, const std::string & body, const std::string & like, int32_t high = 100,
    const GLAY_LineGrid * grid = nullptr) {
  fragments::Flow f(body, "#t{font:20px/30px Ahem;line-grid:create} .s{line-height:20px;line-snap:baseline} .k{height:10px} "
                          ".b{height:20px;contain:size;box-snap:block-start} " + sheet);
  fragments::Rooms in = fragments::high_of(high * 64);
  if (grid) {
    in.grid = *grid;
  }
  const fragments::Broken b = fragments::lay(f, in);
  EXPECT_EQ(b.result, GLAY_OK) << b.message;
  EXPECT_EQ(b.refused, std::vector<std::string>{});
  return fragments::shown(f, b, like);
}

// "If the box is paginated, the line grid is restarted on each page": with the box's content there. The lines of 20px have a place at 5, 35, 65.
TEST(LineGrid, IsRestartedInEachFragmentainer) {
  const auto five = [](const char * cls) {
    std::string out;
    for (const char * id : {"a", "b", "c", "d", "e"}) {
      out += std::string("<div id=") + id + " class=" + cls + ">" + (*cls == 's' ? "X" : "") + "</div>";
    }
    return out;
  };
  // (Between a box's start and its first line, which is lower, there is a gap, where a break may be: css-break-3, 4.1, class C.)
  std::string like = "a 0:0+25 | b 0:25+30 | c 0:55+30 | d 0:85+15 1:0+25 | e 1:25+30";
  EXPECT_EQ(broken("", five("s"), like), like) << "the fourth at 95 has no room";
  like = "a 0:7+25 | b 0:32+30 | c 0:62+30 | d 0:92+8 1:0+25 | e 1:25+30";
  EXPECT_EQ(broken("#t{padding-top:7px}", five("s"), like), like) << "the padding is on the first page alone";
  like = "a 0:7+25 | b 0:32+30 | c 0:62+28 1:7+25 | d 1:32+30 | e 1:62+28 2:7+25";
  EXPECT_EQ(broken("#t{padding-top:7px;box-decoration-break:clone}", five("s"), like, 90), like) << "or on each";
  like = "p 0:10+90 1:0+55 | a 0:10+25 | b 0:35+30 | c 0:65+30 | d 0:95+5 1:0+25 | e 1:25+30";
  EXPECT_EQ(broken("#p{line-grid:create}", "<div class=k></div><div id=p>" + five("s") + "</div>", like), like) << "the grid of a box in it";
  like = "s 0:0+100 1:0+25";
  EXPECT_EQ(broken("#s{orphans:1;widows:1}", "<div id=s class=s>X<br>X<br>X<br>X</div>", like), like) << "lines of one box";
  // Boxes that move, and one that does not break.
  like = "a 0:5+20 | b 0:35+20 | c 0:65+20 | d 1:5+20 | e 1:35+20";
  EXPECT_EQ(broken("", five("b"), like), like);
  like = "a 0:0+20 | b 1:0+20 | c 2:0+20 | d 3:0+20 | e 4:0+20";
  EXPECT_EQ(broken("", five("b"), like, 22), like) << "with no room at 5 it is where the page starts, and not on the next for ever";
  // One that no place settles, on the first page and on the next: 10 down, and 35 for its line that is on the grid, as on a page of its own.
  const std::string none = "<div id=%><div class=s>X</div><div class='s off'>X</div></div>";
  const auto named = [&](const char * id) { return std::string(none).replace(none.find('%'), 1, id); };
  like = "a 0:10+65";
  EXPECT_EQ(broken(".s{box-snap:none} .off{line-snap:none} #a,#b{box-snap:last-baseline;break-inside:avoid}", named("a"), like, 200), like);
  like = "a 0:10+65 | b 1:10+65";
  EXPECT_EQ(broken(".s{box-snap:none} .off{line-snap:none} #a,#b{box-snap:last-baseline;break-inside:avoid}", named("a") + named("b"), like), like);
  // One beside a float to 22, whose place is found without the page: of three lines at 0, whose end at 45 goes to 55; of two at 10, to 40; and of two
  // at 25, on the grid. There it has room for one.
  like = "a 0:25+25 1:0+15";
  EXPECT_EQ(broken("#t{width:100px} #a{line-height:15px;orphans:1;widows:1;box-snap:block-end} #f{float:left;width:60px;height:22px}",
      "<div id=f></div><div id=a>X X X X</div>", like, 50), like);
  // One that goes on is moved by what of it is in its first fragment, and from the start of a later one it is not moved.
  like = "a 0:35+65 1:0+85";
  EXPECT_EQ(broken("#a{height:150px;box-snap:block-start}", "<div class=k></div><div id=a></div>", like), like);
  like = "a 0:10+90 1:0+60";
  EXPECT_EQ(broken("#a{height:150px;box-snap:block-end}", "<div class=k></div><div id=a></div>", like), like);
  EXPECT_EQ(broken("#a{height:150px;box-snap:center}", "<div class=k></div><div id=a></div>", like), like);
  // The cells of a table, whose rows are elsewhere than in the table whole.
  std::string rows = "<table cellspacing=0 cellpadding=0>";
  for (const char * id : {"a", "b", "c", "d", "e"}) {
    rows += std::string("<tr><td><div id=") + id + " class=s>X</div>";
  }
  like = "a 0:10+45 | b 0:55+30 | c 0:85+15 1:0+25 | d 1:25+30 | e 1:55+30";
  EXPECT_EQ(broken("", "<div class=k></div>" + rows + "</table>", like), like);
  like = "a 0:0+25 | b 1:0+25 | c 2:0+25 | d 3:0+25 | e 4:0+25";
  EXPECT_EQ(broken("tr{break-inside:avoid}", rows + "</table>", like, 40), like);
  EXPECT_EQ(broken("td{overflow:hidden}", rows + "</table>", like, 40), like) << "cells that do not break";
  like = "s 0:0+100 1:0+25";
  EXPECT_EQ(broken("#s{orphans:1;widows:1}", "<table cellspacing=0 cellpadding=0><tr><td><div id=s class=s>X<br>X<br>X<br>X</div></table>", like), like);
  // The items of a column and of a grid are where their page has them.
  like = "a 0:0+25 | b 0:25+30 | c 0:55+30 | d 0:85+15 1:0+25 | e 1:25+30";
  EXPECT_EQ(broken("#f{display:flex;flex-direction:column}", "<div id=f>" + five("s") + "</div>", like), like);
  EXPECT_EQ(broken("#f{display:grid}", "<div id=f>" + five("s") + "</div>", like), like);
  // Rows of 50, two to a page. The third is at 100 in the grid undivided, 25 above its line, and begins a page here, 5 above it.
  like = "a 0:0+25 | b 0:50+35 | c 1:0+25 | d 1:50+35 | e 2:0+25";
  EXPECT_EQ(broken("#f{display:grid;grid-auto-rows:50px;align-items:start}", "<div id=f>" + five("s") + "</div>", like), like);
  // One that has no room and stays whole was laid out 85 down, where the grid is 10 further on than at the top of the next.
  like = "a 0:0+25 | b 0:25+30 | c 0:55+30 | d 1:0+25 | e 1:25+30";
  EXPECT_EQ(broken("#f{display:grid} .s{break-inside:avoid}", "<div id=f>" + five("s") + "</div>", like), like);
  EXPECT_EQ(broken("#f{display:flex;flex-direction:column} .s{break-inside:avoid}", "<div id=f>" + five("s") + "</div>", like), like);
  // A grid from outside is where the page says.
  GLAY_LineGrid grid;
  std::memset(&grid, 0, sizeof grid);
  grid.active = true;
  grid.pitch = glay_unit_from_raw(30 * 64, nullptr);
  grid.baseline[GLAY_GRID_BASELINE_ALPHABETIC] = glay_unit_from_raw(21 * 64, nullptr);
  grid.offset = glay_unit_from_raw(4 * 64, nullptr);
  like = "a 0:0+29 | b 0:29+30 | c 0:59+30 | d 0:89+11 1:0+29 | e 1:29+30";
  EXPECT_EQ(broken("#t{line-grid:match-parent}", five("s"), like, 100, &grid), like);
}

// The edges between rows and row groups are on the grid by the height of the row before them. Its text-over edges are at 5, 35 and 65, and its
// text-under ones at 25, 55 and 85.
TEST(LineGrid, RowsAreOnTheGridByTheirHeights) {
  const std::string table = "table{border-spacing:0}td{padding:0;box-snap:none}", k = "<td><div class=k></div>";
  const std::string three = "<table><tr id=a>" + k + "<tr id=b>" + k + "<tr id=c>" + k + "</table>";
  const std::vector<const char *> abc = {"#a", "#b", "#c"};
  EXPECT_EQ(boxes_of(table, three, abc), (L{0, 10, 20}));
  EXPECT_EQ(boxes_of(table + "tr{box-snap:block-start}", three, abc), (L{0, 35, 65})) << "not the first, whose edge is the table's";
  EXPECT_EQ(boxes_of(table + "table{box-snap:block-start}", "<div class=k></div>" + three, abc), (L{35, 65, 95})) << "it inherits, and the table is at 35";
  EXPECT_EQ(boxes_of(table + "tr{box-snap:block-end}", three, abc), (L{0, 25, 55}));
  EXPECT_EQ(height_of(table + "tr{box-snap:block-end}", three, "#c"), 10) << "nor the last";
  EXPECT_EQ(boxes_of(table + "#a{box-snap:block-end}#b{box-snap:block-start}", three, abc), (L{0, 35, 45})) << "the later of two edges";
  for (const char * other : {"center", "baseline", "last-baseline", "none"}) {
    EXPECT_EQ(boxes_of(table + "tr{box-snap:" + other + "}", three, abc), (L{0, 10, 20})) << other << " is of no edge";
  }
  EXPECT_EQ(boxes_of(table + "col{box-snap:block-start}", "<table><col><col>" + three.substr(7), abc), (L{0, 10, 20})) << "the grid has no lines across columns";
  EXPECT_EQ(boxes_of(table + "table{border-spacing:3px}tr{box-snap:block-start}", three, abc), (L{3, 35, 65})) << "the spacing is before the edge";
  EXPECT_EQ(boxes_of(table + "tr{box-snap:block-start}#b{visibility:collapse}", three, {"#a", "#c"}), (L{0, 35}));
  EXPECT_EQ(boxes_of(table + "#c{box-snap:block-start}#b{visibility:collapse}", three, {"#a", "#c"}), (L{0, 35})) << "the row before it is the first";
  const std::string groups = "<table><tbody id=x><tr id=a>" + k + "<tr id=b>" + k + "<tbody id=y><tr id=c>" + k + "</table>";
  EXPECT_EQ(boxes_of(table + "tr{box-snap:none}#y{box-snap:block-start}", groups, abc), (L{0, 10, 35}));
  EXPECT_EQ(boxes_of(table + "tr{box-snap:none}#x{box-snap:block-end}", groups, abc), (L{0, 10, 25}));
  EXPECT_EQ(lines_of(table + "tr{box-snap:block-start}td{vertical-align:top}", "<table><tr>" + k + "<tr><td><div class=s>X</div></table>"), (L{35})) << "with what is in them";
  EXPECT_EQ(boxes_of(table + "tr{box-snap:block-start}table{height:120px}", three, abc), (L{0, 65, 125})) << "each 40 tall before";
  // On another page the rows are as tall as they are there.
  std::string rows = "<table cellspacing=0 cellpadding=0>";
  for (const char * id : {"a", "b", "c", "d", "e"}) {
    rows += std::string("<tr id=") + id + ">" + k;
  }
  const std::string like = "a 0:0+35 | b 0:35+10 | c 1:0+35 | d 1:35+10 | e 2:0+10";
  EXPECT_EQ(broken("tr{box-snap:block-start}td{box-snap:none}", rows + "</table>", like, 50), like);
}

// The rendered legend is where its fieldset's border is, and the root where its margins put it.
TEST(LineGrid, LegendsAndTheRoot) {
  const std::string f = "fieldset{margin:0;border:5px solid;padding:0}legend{padding:0}";
  const std::string body = "<fieldset id=f><legend id=l><div class=s>X</div></legend><div class=s>X</div></fieldset>";
  EXPECT_EQ(lines_of(f, body), (L{5, 35}));
  EXPECT_EQ(lines_of(f + "#f{margin-top:7px}", body), (L{35, 65}));
  EXPECT_EQ(lines_of(f + "#l{margin-top:7px}", body), (L{35, 65}));
  EXPECT_EQ(lines_of(f + "#f{border-top-width:60px}", body), (L{5, 65})) << "in the middle of the border: at 20, 36, and a shift that lifts it by half would be a whole line: space of 30";
  EXPECT_EQ(lines_of("html{block-step-size:50px}", "<div class=s>X</div>"), (L{35})) << "25 tall, and so 12.5 down: 28.5 to 51";
}

// A box told of the grid is laid out where it was first thought to be and where it is. Many of them, one in another, are not twice as many each.
TEST(LineGrid, BoxesToldOfTheGridAreNotLaidOutTwiceForEachRoundThem) {
  for (const char * rule : {"display:flex", "display:grid", "float:left", "display:inline-block", "position:absolute", "display:table"}) {
    for (int depth : {10, 20}) {
      std::string body, end;
      for (int i = 0; i < depth; i++) {
        body += "<div class=n>";
        end += "</div>";
      }
      Page p(body + "<div class=s>X</div>" + end, kBase + ".n{margin-top:1px;" + rule + "}");
      Context cx(p);
      Laid l;
      lay(cx, l);
      EXPECT_EQ(l.refused, "") << rule;
      EXPECT_LE(glay_context_stats(cx.c).layouts, 4u * depth * depth) << rule << " " << depth;
    }
  }
}

// A box that has no place is not moved, and moves no other round it, again and again.
TEST(LineGrid, ABoxWithoutAPlaceIsNotAskedAgainForEachRoundIt) {
  const auto layouts = [](int depth) {
    std::string body = "<div style='box-snap:last-baseline'><div class=s>X</div>X</div>";
    for (int i = 0; i < depth; i++) {
      body = "<div style='box-snap:center;padding-top:1px'>" + body + "</div>";
    }
    Page p(body, kBase);
    Context cx(p);
    Laid l;
    lay(cx, l);
    EXPECT_EQ(l.refused, "");
    return glay_context_stats(cx.c).layouts;
  };
  for (const int depth : {6, 12, 24, 48}) {
    EXPECT_LE(layouts(depth), (uint64_t)(depth * depth)) << depth; // as those that settle
  }
}

// A box whose size is another where it was put is moved again, and boxes in one another that do so are held to a budget.
TEST(LineGrid, MovingAgainIsHeldToTheLimit) {
  // The line that ends the box is no line of the grid's, and stays where the ones before it are.
  Page p("<div style='box-snap:last-baseline'><div class=s>X</div><div class=s style='line-snap:none'>X</div></div>", kBase + "div{box-snap:none}");
  const auto laid = [&](uint64_t steps) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    GLAY_Limits limits{};
    limits.max_float_steps = steps;
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment e = viewport();
    GLAY_LayoutResult * out = nullptr;
    const GLAY_Result r = glay_context_layout(c, &e, &out, nullptr);
    glay_layout_result_unref(out);
    glay_context_destroy(c);
    return r;
  };
  EXPECT_EQ(laid(1 << 28), GLAY_OK);
  EXPECT_EQ(laid(1 << 14), GLAY_ERR_LIMIT);
}

// Lines that `text-fit` scales (CSS Text 5) are on the grid as they then are.
TEST(LineGrid, LinesThatAreScaled) {
  // Twice as large: lines 40 high, their baseline 32 down. The grid has one at 21, 51, 81, ...
  const std::string fit = "#a{width:40px;line-height:1;text-fit:grow;";
  EXPECT_EQ(lines_of(fit + "}", kThree), (L{19, 79, 139}));
  EXPECT_EQ(height_of(fit + "}", kThree, "#a"), 179);
  // By their middle, 20 down: it has 0, 15, 30, ...
  EXPECT_EQ(lines_of(fit + "line-snap:contain}", kThree), (L{10, 55, 100}));
  // Each by its own factor, 2 and 1: the second is 20 high, its baseline 16 down.
  const std::string both = "<div id=a class=s>X<br>XX<br>X</div>";
  EXPECT_EQ(lines_of(fit + "text-fit:grow per-line-all}", both), (L{19, 65, 109}));
  EXPECT_EQ(lines_of(fit + "text-fit:grow per-line-all} #a::first-line{color:red}", both), (L{19, 65, 109}));
  EXPECT_EQ(lines_of(fit + "text-fit:grow per-line-all;line-snap:contain}", both), (L{10, 50, 70})) << "the middle of the second is 10 down";
  // With the box at 15 its line is on the grid, at 19, and its middle is at 37. Of 16px at its end and 14 at its line, which put that at 45 and
  // at 30, the smaller is taken: it is at 1, and 4 + 14 + 40 high.
  const std::string one = "<div id=a class=s>X</div>", moved = fit + "box-snap:center;padding-top:4px}";
  EXPECT_EQ(boxes_of(moved, one, {"#a"}), (L{1}));
  EXPECT_EQ(height_of(moved, one, "#a"), 58);
  EXPECT_EQ(lines_of(moved, one), (L{19}));
  // What moves the box moves its lines' places: 25 is on the grid's middle line, and the first line is there with the box 6 lower.
  EXPECT_EQ(lines_of(fit + "margin-top:19px}", kThree), (L{19, 79, 139}));
  EXPECT_EQ(lines_of(fit + "margin-top:20px}", kThree), (L{49, 109, 169}));
  // From the top of the letters of the first line, 0 of 32 above the baseline of a font whose ascent is all of it.
  EXPECT_EQ(height_of(fit + "text-box:trim-end cap alphabetic}", kThree, "#a"), 171) << "8 under the last baseline";
  // A page of 100 has room for one, at 19 to 59, and the next begins the grid again.
  const std::string like = "a 0:0+100 1:0+100 2:0+59";
  EXPECT_EQ(broken("#a{orphans:1;widows:1;width:40px;line-height:1;text-fit:grow}", kThree, like), like);
  // What the box says that the grid moved is the first line as it is scaled: from 32 down to 51, and not from 16 to 21.
  {
    fragments::Flow f(kThree, "#t{font:20px/30px Ahem} .s{line-snap:baseline} " + fit + "}");
    fragments::Rooms in = fragments::high_of(1000 * 64);
    in.grid.active = true;
    in.grid.pitch = glay_unit_from_raw(30 * 64, nullptr);
    for (GLAY_Unit & b : in.grid.baseline) {
      b = glay_unit_from_raw(21 * 64, nullptr);
    }
    const fragments::Broken b = fragments::lay(f, in);
    ASSERT_EQ(b.pieces.size(), 1u) << b.message;
    const GLAY_SnapReport & snap = glay_layout_result_outputs(b.pieces[0])->snap;
    EXPECT_TRUE(snap.has);
    EXPECT_EQ(glay_unit_to_px(snap.shift), 19);
  }
  // One that is beside a float is not scaled, and is on the grid.
  EXPECT_EQ(lines_of(fit + "} b{float:left;width:5px;height:50px}", "<div id=a class=s><b></b>X</div>"), (L{5}));
}

// Both parts of a line that an exclusion parts are where the line is.
TEST(LineGrid, ALineInTwoParts) {
  const std::string sheet = "#c{position:relative;width:100px} #x{position:absolute;left:40px;top:0;width:20px;height:40px;wrap-flow:both}";
  EXPECT_EQ(lines_of(sheet, "<div id=c><div id=x></div><div id=a class=s>X X X X X</div></div>"), (L{5, 5, 35, 35, 65}));
  EXPECT_EQ(height_of(sheet, "<div id=c><div id=x></div><div id=a class=s>X X X X X</div></div>", "#a"), 85);
}

// The columns of a box go on with the grid it is in: lines at 5 and 35 of 60, and the third is the first of the next.
TEST(LineGrid, Columns) {
  const std::string two = "#a{columns:2;column-gap:0;column-fill:auto;height:60px;orphans:1;widows:1;";
  EXPECT_EQ(lines_of(two + "}", kThree), (L{5, 35, 5}));
  EXPECT_EQ(lines_of(two + "margin-top:10px}", kThree), (L{35, 35, 35})) << "from 10 to 70 there is one";
  EXPECT_EQ(lines_of(two + "margin-top:10px;line-grid:create;line-height:30px}", kThree), (L{10, 40, 10})) << "its own";
  // So do a box that spans the columns and the row of them under it.
  EXPECT_EQ(lines_of("#a{columns:2;column-gap:0;orphans:1;widows:1}", "<div id=a class=s>X<br>X<div style='column-span:all'>X</div>X</div>"), (L{5, 5, 35, 65}));
}

// ---- initial letters ----

// The boxes of `node` or its ::first-letter, in tree order: where each is, how wide and how high.
void boxes_at(const GLAY_Fragment * f, const void * node, double x, double y, std::vector<L> & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
    const double left = x + glay_unit_to_px(at.inline_offset), top = y + glay_unit_to_px(at.block_offset);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node && (glay_box_pseudo(b) == GLAY_PSEUDO_NONE || glay_box_pseudo(b) == GLAY_PSEUDO_FIRST_LETTER)) {
      out.push_back({left, top, glay_unit_to_px(glay_fragment_size(k).inline_size), glay_unit_to_px(glay_fragment_size(k).block_size)});
    }
    boxes_at(k, node, left, top, out);
  }
}

// The boxes of #s, and after them those of #t.
std::vector<L> letter_of(const std::string & sheet, const std::string & body) {
  Page p(body, kBase + sheet);
  Context cx(p);
  Laid l;
  lay(cx, l);
  EXPECT_EQ(l.refused, "") << sheet;
  std::vector<L> out;
  for (const char * which : {"#s", "#t"}) {
    if (l.result && p.el(which)) {
      boxes_at(glay_layout_result_fragment(l.result), p.el(which), 0, 0, out);
    }
  }
  return out;
}

using B = std::vector<L>;

// "The line height used in these calculations is the 'line-height' of the containing block (or, in the case where a baseline grid is in use,
// the baseline-to-baseline spacing required by the baseline grid)" (CSS Inline 3, Font Sizing of Initial Letters). Lines of 20px on a grid of
// 30px are 30px apart, so a letter of two is 30px and the cap height of the text, 16px, high: at 57.5px, with 46px over its baseline, which
// is the second line's, 51px down. Off the grid it is at 45px.
TEST(LineGrid, AnInitialLetterSpansLinesOfTheGrid) {
  const std::string body = "<div id=a class=s><span id=s>X</span><span id=t>X</span><br>X<br>X</div>", two = "#s{initial-letter:2} ";
  EXPECT_EQ(letter_of(two + "#a{line-snap:none}", body), (B{{0, 0, 45, 45}, {45, 0, 20, 20}}));
  EXPECT_EQ(letter_of(two, body), (B{{0, 5, 57.5, 57.5}, {57.5, 5, 20, 20}}));
  EXPECT_EQ(lines_of(two, body), (L{5, 35, 65}));
  // It goes down with its line.
  EXPECT_EQ(letter_of(two + "#a{margin-top:3px}", body), (B{{0, 5, 57.5, 57.5}, {57.5, 5, 20, 20}}));
  EXPECT_EQ(letter_of(two + "#a{margin-top:6px}", body), (B{{0, 35, 57.5, 57.5}, {57.5, 35, 20, 20}}));
  // Its block's own text says how far apart its lines are: 40px high ones, or ones rounded up to 40px, are 60px apart, the
  // first with its baseline 26px down, at 51.
  EXPECT_EQ(letter_of(two + "#a{line-height:40px}", body), (B{{0, 35, 95, 95}, {95, 35, 20, 20}}));
  EXPECT_EQ(letter_of(two + "#a{line-height-step:40px}", body), (B{{0, 35, 95, 95}, {95, 35, 20, 20}}));
  // In a grid of its own of 40px, 40 + 16 over 0.8.
  EXPECT_EQ(letter_of(two + "#o{line-grid:create;line-height:40px}", "<div id=o>" + body + "</div>"), (B{{0, 10, 70, 70}, {70, 10, 20, 20}}));
}

// With `contain` the lines are centered on a line of the grid or between two, so that lines of 15px are 15px apart: 15 + 16 over 0.8.
TEST(LineGrid, AnInitialLetterBesideContainedLines) {
  const std::string body = "<div id=a class=s><span id=s>X</span><span id=t>X</span><br>X<br>X</div>";
  EXPECT_EQ(letter_of("#s{initial-letter:2} #a{line-snap:contain;line-height:16px}", body), (B{{0, 5, 57.5, 57.5}, {57.5, 5, 20, 20}}));
  EXPECT_EQ(letter_of("#s{initial-letter:2} #a{line-snap:contain;line-height:14px}", body), (B{{0, 5, 38.75, 38.75}, {38.75, 5, 20, 20}}));
}

// A raised letter's line is below what stands out over it, 30px, and at the next line of the grid there: the letter's top is on the grid too.
TEST(LineGrid, ARaisedLetter) {
  const std::string body = "<div id=a class=s><span id=s>X</span><span id=t>X</span><br>X</div>";
  EXPECT_EQ(letter_of("#s{initial-letter:2 1}", body), (B{{0, 5, 57.5, 57.5}, {57.5, 35, 20, 20}}));
  EXPECT_EQ(lines_of("#s{initial-letter:2 1}", body), (L{35, 65}));
  EXPECT_EQ(letter_of("#s{initial-letter:2 1} #a{margin-top:6px}", body), (B{{0, 35, 57.5, 57.5}, {57.5, 65, 20, 20}}));
}

// An atomic letter's automatic block size is from the cap height on its first line to the baseline on its last: 46px.
TEST(LineGrid, AnAtomicLetter) {
  EXPECT_EQ(letter_of("#s{initial-letter:2;display:inline-block;width:25px}", "<div class=s><span id=s></span><span id=t>X</span><br>X</div>"),
      (B{{0, 5, 25, 46}, {25, 5, 20, 20}}));
}

// The lines of a letter that wraps are below one another's margin boxes (57.5px) and on the grid, 60px apart, and all go down by what its last
// does, beside which the text begins.
TEST(LineGrid, ALetterOfSeveralLines) {
  const std::string body = "<div id=a class=s><span id=s>X X</span> <span id=t>X</span></div>", two = "#s{initial-letter:2} ";
  EXPECT_EQ(letter_of(two + "#a{width:100px}", body), (B{{0, 5, 57.5, 57.5}, {0, 65, 57.5, 57.5}, {57.5, 65, 20, 20}}));
  EXPECT_EQ(lines_of(two + "#a{width:100px}", body), (L{5, 65}));
  // No room beside it: below it, at 122.5, is the line at 125.
  EXPECT_EQ(letter_of(two + "#a{width:72px}", body), (B{{0, 5, 57.5, 57.5}, {0, 65, 57.5, 57.5}, {0, 125, 20, 20}}));
  EXPECT_EQ(letter_of(two + "#a{width:100px;margin-top:6px}", body), (B{{0, 35, 57.5, 57.5}, {0, 95, 57.5, 57.5}, {57.5, 95, 20, 20}}));
  // Raised, its first line is 35px down and the next 60px below it. (The space after a raised letter stays.)
  EXPECT_EQ(letter_of("#s{initial-letter:2 1} #a{width:100px}", body), (B{{0, 5, 57.5, 57.5}, {0, 65, 57.5, 57.5}, {77.5, 95, 20, 20}}));
  // Below a float, from 50px on.
  EXPECT_EQ(letter_of(two + "#a{width:100px} b{float:left;width:50px;height:50px}",
                "<div id=a class=s><b></b><span id=s>X X</span> <span id=t>X</span></div>"),
      (B{{0, 65, 57.5, 57.5}, {0, 125, 57.5, 57.5}, {57.5, 125, 20, 20}}));
  // From 6px on its lines are clear of the float at 130, and 29px further down they are not: they go below it.
  EXPECT_EQ(letter_of(two + "#a{width:100px;margin-top:6px} b{float:left;width:50px;height:10px;clear:left} i{float:left;width:0;height:130px}",
                "<div><i></i><b></b></div>" + body),
      (B{{0, 155, 57.5, 57.5}, {0, 215, 57.5, 57.5}, {57.5, 215, 20, 20}}));
  // A box of these lines alone is 80px high from where the first needs no shift, and its middle is on the grid there.
  EXPECT_EQ(boxes_of(two + "#a{width:100px;box-snap:center}", body, {"#a"}), (L{5}));
  EXPECT_EQ(height_of(two + "#a{width:100px;box-snap:center}", body, "#a"), 80);
  // Trimmed to the text's own top, its first line stands 4px out of the block at its top, 4px + 20px over the baseline at 21, and
  // its second is below the letter, 61.5px on, so at the third line after it.
  EXPECT_EQ(letter_of(two + "#a{width:100px;line-height:28px;text-box:trim-start cap alphabetic}", body),
      (B{{0, 5, 57.5, 57.5}, {0, 95, 57.5, 57.5}, {57.5, 95, 20, 20}}));
  EXPECT_EQ(letter_of(two + "#a{width:100px;margin-top:4px;line-height:28px;text-box:trim-start cap alphabetic}", body),
      (B{{0, 5, 57.5, 57.5}, {0, 95, 57.5, 57.5}, {57.5, 95, 20, 20}})) << "1px down, where without the trim it would be 27";
}

// A box that is moved to the grid takes its floats with it: they are not where it was too.
TEST(LineGrid, AMovedBoxHasItsFloatsOnce) {
  const std::string body = "<div id=a class=s><b></b><span id=t>X</span></div>", sheet = "b{float:left;width:50px;height:20px} #a{width:100px;";
  EXPECT_EQ(boxes_of(sheet + "box-snap:center}", body, {"#a", "b", "#t"}), (L{5, 5, 5}));
  EXPECT_EQ(height_of(sheet + "box-snap:center}", body, "#a"), 20);
}

// Text of another writing mode than what is round it is on a grid of its own: 20px lines, and a letter as off any grid. That of the page is
// the principal one, the body's: its lines are on the root's grid whatever the root's own `writing-mode` says.
TEST(LineGrid, ALetterInAnotherWritingMode) {
  const std::string two = "#s{initial-letter:2} ", body = "<div id=a class=s><span id=s>X</span>X<br>X</div>";
  const auto size = [&](const std::string & sheet) {
    const std::vector<L> at = letter_of(two + sheet, body);
    return at.empty() ? -1 : std::max(at[0][2], at[0][3]);
  };
  EXPECT_EQ(size("#a{writing-mode:sideways-rl;height:200px}"), 45);
  EXPECT_EQ(size("body{writing-mode:sideways-rl}"), 57.5);
  EXPECT_EQ(size("html{writing-mode:sideways-rl}"), 57.5);
  EXPECT_EQ(size("html{writing-mode:sideways-rl} body{writing-mode:horizontal-tb;line-height:20px}"), 57.5) << "the body's is the page's";
}

// The ruby over the first line is room before it, which the letter has over it too: 20px more, and then the next line of the grid.
TEST(LineGrid, ALetterOfSeveralLinesUnderRuby) {
  const std::string sheet = "#s{initial-letter:2} #a{width:140px} rt{font-size:10px;line-height:10px} ruby{display:ruby} rt{display:ruby-text} ";
  const auto at = letter_of(sheet, "<div id=a class=s><span id=s>X X</span> <ruby><span id=t>X</span><rt>x</rt></ruby></div>");
  ASSERT_EQ(at.size(), 3u);
  EXPECT_EQ(at[1][1] - at[0][1], 60);
  EXPECT_EQ(at[2][1], at[1][1]) << "the letter is as far down as the text beside it";
  EXPECT_EQ(std::fmod(at[2][1] - 5, 30), 0) << at[2][1];
}

// A block as wide as its content is as wide as the letter is on the grid, and is again where the grid is another.
TEST(LineGrid, ABlockIsMeasuredWithItsLetterOnTheGrid) {
  const std::string sheet = kBase + "#o{line-height:40px} .g{line-grid:create} #f{float:left} #s{initial-letter:2}";
  Page p("<div id=o><div><div id=f class=s><span id=s>X</span>XX</div></div></div>", sheet);
  Context cx(p);
  const auto width = [&](const char * to, uint64_t version) {
    EXPECT_EQ(gmark_tree_element_set_attribute(p.el("#o"), nullptr, nullptr, "class", to, std::strlen(to)), GMARK_TREE_OK);
    const GLAY_Change change = {p.el("#o"), GLAY_CHANGE_STYLE};
    EXPECT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    Laid l;
    lay(cx, l, version);
    std::vector<L> at;
    boxes_at(glay_layout_result_fragment(l.result), p.el("#f"), 0, 0, at);
    return at.at(0).at(2);
  };
  EXPECT_EQ(width("", 1), 97.5);
  EXPECT_EQ(width("g", 2), 110);
  EXPECT_EQ(width("", 3), 97.5);
}

// The block after a short one goes on beside its letter, and one that clears it is below.
TEST(LineGrid, WhatIsAfterALettersBlock) {
  const std::string body = "<div class=s><span id=s>X</span>X</div><div id=t class=s>X</div>";
  EXPECT_EQ(lines_of("#s{initial-letter:2}", body), (L{5, 35}));
  EXPECT_EQ(lines_of("#s{initial-letter:2} #t{clear:left}", body), (L{5, 65}));
}

// ---- refusals ----

TEST(LineGrid, WhatIsRefusedIsNamed) {
  const std::string lines = "line-snap: lines whose place in their line grid is not known", box = "box-snap: a box whose place in its line grid is not known";
  const std::string s = "<div class=s>X</div>";
  EXPECT_EQ(refusal("#o{line-grid:create} #i{position:fixed}", "<div id=o><div id=i>" + s + "</div></div>"), lines) << "its containing block does not know where #o is";
  EXPECT_EQ(refusal("#o{line-grid:create} #i{position:fixed} .k{box-snap:center}", "<div id=o><div id=i><div class=k></div></div></div>"), box);
  // One that makes its own grid there is on it.
  EXPECT_EQ(lines_of("#o{display:flex} #i{line-grid:create;margin-top:2px}", "<div id=o><div id=i>" + s + "</div></div>"), (L{7}));
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
