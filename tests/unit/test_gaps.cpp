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

// The record of a container's gaps (gaps.h; design.md section 14, "Gap decorations"). Every offset is worked by hand.

#include "../../src/flow/gaps.h"
#include "../test_helpers.h"

#include <cstring>
#include <sstream>
#include <string>
#include <vector>

namespace {

const std::string kBase = "body{margin:0;font:10px/10px Ahem} .g{display:grid;gap:20px;rule:4px solid red}"
                          " .f{display:flex;flex-wrap:wrap;gap:20px;rule:4px solid red;width:220px} .f>*{width:60px;height:40px}";

std::string number(GLAY_Unit u) {
  std::ostringstream o;
  o << glay_unit_to_raw(u) / 64.0;
  return o.str();
}

// `start+length`, or `start-end>crossing` for a junction (`>.` where no one gap crosses).
std::string junction(const GLAY_GapJunction & j) {
  return number(j.start) + "-" + number(j.end) + ">" + (j.crossing == GLAY_GAP_NONE ? "." : std::to_string(j.crossing) + (j.beside == GLAY_GAP_NONE ? "" : "," + std::to_string(j.beside)));
}

// One gap in words: where it lies across, where along, its junctions, its runs as `end:flags`, and what touches its ends.
std::string words(const GLAY_FragmentGaps * g, int axis, size_t i) {
  if (!g || i >= g->count[axis]) {
    return "";
  }
  const GLAY_Gap & gap = g->gaps[axis][i];
  const GLAY_LogicalRect & r = gap.rect;
  const bool column = axis == GLAY_GAP_COLUMN;
  std::string out = number(column ? r.offset.inline_offset : r.offset.block_offset) + "+" +
                    number(column ? r.size.inline_size : r.size.block_size) + " along " +
                    number(column ? r.offset.block_offset : r.offset.inline_offset) + "+" +
                    number(column ? r.size.block_size : r.size.inline_size);
  for (size_t k = 0; k < gap.junction_count; k++) {
    out += " " + junction(gap.junctions[k]);
  }
  out += " |";
  for (size_t k = 0; k < gap.run_count; k++) {
    out += " " + std::to_string(gap.runs[k].end) + ":" + std::to_string(gap.runs[k].flags);
  }
  if (gap.before.crossing != GLAY_GAP_NONE) {
    out += " before " + junction(gap.before);
  }
  if (gap.after.crossing != GLAY_GAP_NONE) {
    out += " after " + junction(gap.after);
  }
  return out;
}

const GLAY_Fragment * find(const GLAY_Fragment * f, const void * node) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && glay_box_node(b) == node && !glay_box_anonymous(b)) {
    return f;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    if (const GLAY_Fragment * found = find(glay_fragment_child(f, i), node)) {
      return found;
    }
  }
  return nullptr;
}

struct GapPage {
  Page p;
  Context cx;
  GLAY_LayoutResult * result = nullptr;
  GapPage(const std::string & body, const std::string & sheet = "") : p(body, kBase + sheet), cx(p) {
    lay();
  }
  GapPage(const GapPage &) = delete;
  GapPage & operator=(const GapPage &) = delete;
  ~GapPage() {
    glay_layout_result_unref(result);
  }
  void lay() {
    GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    glay_layout_result_unref(result);
    result = nullptr;
    EXPECT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (cx.refused.features.empty() ? "" : cx.refused.features[0]);
  }
  const GLAY_FragmentGaps * gaps(const char * id) {
    const GLAY_Fragment * f = result ? find(glay_layout_result_fragment(result), p.el(id)) : nullptr;
    EXPECT_NE(f, nullptr) << id;
    return glay_fragment_gaps(f);
  }
  std::string col(size_t i) {
    return words(gaps("#g"), GLAY_GAP_COLUMN, i);
  }
  std::string row(size_t i) {
    return words(gaps("#g"), GLAY_GAP_ROW, i);
  }
};

const char * const kThree = "grid-template:40px 40px 40px/60px 60px 60px;";

} // namespace

// Three tracks by three from (6, 6): the gutters are at 66 and 146 and at 46 and 106. One item lies across the first
// column gap in the first row; another is alone in the last cell.
TEST(Gaps, Grid) {
  GapPage f("<div id=g class=g style='width:220px;padding:5px;border:1px solid;" + std::string(kThree) +
            "'><i style='grid-area:1/1/2/3'></i><i style='grid-area:3/3'></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->container, GLAY_GAPS_GRID);
  EXPECT_EQ(g->count[0], 2u);
  EXPECT_EQ(g->count[1], 2u);
  EXPECT_EQ(f.col(0), "66+20 along 6+160 46-66>0 106-126>1 | 1:7 3:0");
  EXPECT_EQ(f.col(1), "146+20 along 6+160 46-66>0 106-126>1 | 1:2 2:0 3:4");
  EXPECT_EQ(f.row(0), "46+20 along 6+220 66-86>0 146-166>1 | 2:2 3:0");
  EXPECT_EQ(f.row(1), "106+20 along 6+220 66-86>0 146-166>1 | 2:0 3:4");
}

// Items that overlap: a flag holds as long as one of them gives it.
TEST(Gaps, GridOverlappingItems) {
  GapPage f("<div id=g class=g style='" + std::string(kThree) +
            "'><i style='grid-area:1/1/3/2'></i><i style='grid-area:2/1/4/2'></i><i style='grid-area:2/1/3/4'></i></div>");
  EXPECT_EQ(f.col(0), "60+20 along 0+160 40-60>0 100-120>1 | 1:2 2:7 3:2");
  EXPECT_EQ(f.col(1), "140+20 along 0+160 40-60>0 100-120>1 | 1:0 2:7 3:0");
  EXPECT_EQ(f.row(0), "40+20 along 0+220 60-80>0 140-160>1 | 1:7 3:4");
  EXPECT_EQ(f.row(1), "100+20 along 0+220 60-80>0 140-160>1 | 1:7 3:2");
}

// `space-between` over 260 px gives each of the two gutters 40; `center` in 300 by 180 moves the tracks to (40, 10), and
// the gaps run from the first track to the last, not over the content box.
TEST(Gaps, GridContentDistribution) {
  GapPage f("<div id=g class=g style='width:260px;justify-content:space-between;" + std::string(kThree) + "'></div>");
  EXPECT_EQ(f.col(0), "60+40 along 0+160 40-60>0 100-120>1 | 3:0");
  EXPECT_EQ(f.col(1), "160+40 along 0+160 40-60>0 100-120>1 | 3:0");
  GapPage c("<div id=g class=g style='width:300px;height:180px;place-content:center;" + std::string(kThree) + "'></div>");
  EXPECT_EQ(c.col(0), "100+20 along 10+160 50-70>0 110-130>1 | 3:0");
  EXPECT_EQ(c.row(1), "110+20 along 40+220 100-120>0 180-200>1 | 3:0");
}

// A subgrid's gaps are its own gutters, centered in its parent's: 10px at 65 and 145 where the parent has 20 at 60 and
// 140, from the subgrid's content edge, 5px in; its own rows cut them.
TEST(Gaps, Subgrid) {
  GapPage f("<div class=g style='" + std::string(kThree) + "'><div id=g class=g style='grid-area:1/1/2/4;grid-template-columns:subgrid;"
            "grid-template-rows:10px 10px;gap:4px 10px;padding-left:5px'><i style='grid-column:1/3'></i></div></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->count[0], 2u);
  EXPECT_EQ(g->count[1], 1u);
  EXPECT_EQ(f.col(0), "65+10 along 0+24 10-14>0 | 1:7 2:0");
  EXPECT_EQ(f.col(1), "145+10 along 0+24 10-14>0 | 1:2 2:0");
  EXPECT_EQ(f.row(0), "10+4 along 5+215 65-75>0 145-155>1 | 2:2 3:0");
}

// 300 px hold four 60 px columns; `auto-fit` collapses the two in the middle, and the three gutters round them are one.
TEST(Gaps, GridCollapsedTracks) {
  GapPage f("<div id=g class=g style='width:300px;grid-template-columns:repeat(auto-fit,60px);grid-auto-rows:40px'>"
            "<i style='grid-column:1'></i><i style='grid-column:4'></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->count[0], 1u);
  EXPECT_EQ(g->count[1], 0u);
  EXPECT_EQ(f.col(0), "60+20 along 0+40 | 1:6");
}

// Two lines of 40 px centered in 160 px, 15 px in: they start at 45 and 105. The gaps between items end where the line
// gap starts; the line gap is as long as the content box and cut by the first line's gaps.
TEST(Gaps, FlexLines) {
  GapPage f("<div id=g class=f style='height:160px;padding:15px;align-content:center'><i></i><i></i><i></i><i></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->container, GLAY_GAPS_FLEX);
  EXPECT_EQ(g->count[0], 2u);
  EXPECT_EQ(g->count[1], 1u);
  EXPECT_EQ(f.col(0), "75+20 along 45+40 | 1:0 after 85-105>0");
  EXPECT_EQ(f.col(1), "155+20 along 45+40 | 1:0 after 85-105>0");
  EXPECT_EQ(f.row(0), "85+20 along 15+220 75-95>. 155-175>. | 3:0");
}

// Two column lanes of 60 px, 20 px apart. An item across both starts 20 px below the taller of the two before it, at 120,
// and one more in the first lane at 180. Each lane has gutters of its own before each item but its first: at 100 and 160
// in the first, at 100 in the second. The column gap is junctioned by them and by 20 px on either side of the spanner,
// which crosses it; `both` is where each side has an item, which a gutter does not part.
TEST(Gaps, GridLanes) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:140px;grid-template-columns:60px 60px'>"
            "<i style='grid-column:1;height:40px'></i><i style='grid-column:2;height:100px'></i>"
            "<i style='grid-column:1/3;height:40px'></i><i style='grid-column:1;height:40px'></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->container, GLAY_GAPS_LANES);
  EXPECT_EQ(g->stacking, GLAY_GAP_ROW);
  ASSERT_EQ(g->count[0], 1u);
  ASSERT_EQ(g->count[1], 3u);
  EXPECT_EQ(f.col(0), "60+20 along 0+220 100-120>0,2 160-180>1 | 1:6 2:7 3:2");
  EXPECT_EQ(f.row(0), "100+20 along 0+60 | 1:6 after 60-80>0");
  EXPECT_EQ(f.row(1), "160+20 along 0+60 | 1:6 after 60-80>0");
  EXPECT_EQ(f.row(2), "100+20 along 80+60 | 1:6 before 60-80>0");
  EXPECT_EQ(g->gaps[1][1].number, 1u);
  EXPECT_EQ(g->gaps[1][1].among, 2u);
  EXPECT_EQ(g->gaps[1][2].number, 0u);
  EXPECT_EQ(g->gaps[1][2].among, 1u);
  const auto spans = [](const GLAY_GapStretch * s, size_t n) {
    std::string out;
    for (size_t i = 0; i < n; i++) {
      out += (i ? " " : "") + number(s[i].start) + "-" + number(s[i].end);
    }
    return out;
  };
  EXPECT_EQ(spans(g->gaps[0][0].both, g->gaps[0][0].both_count), "0-40 120-160");
}

// Gaps of the two tracks that meet a column gap at one place are both named there.
TEST(Gaps, GridLanesAJunctionOfBothTracksGaps) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:180px;column-gap:20px;row-gap:20px;grid-template-columns:80px 80px'>"
            "<i style='grid-column:1;height:60px'></i><i style='grid-column:2;height:20px'></i>"
            "<i style='grid-column:2;height:20px'></i><i style='grid-column:1/3;height:60px'></i></div>");
  ASSERT_NE(f.gaps("#g"), nullptr);
  EXPECT_EQ(f.col(0), "80+20 along 0+140 20-40>1 60-80>0,2 140-140>. | 2:6 4:7");
}

// An item across both lanes, alone in one of 200 px: no gutter of the stacking axis is here, so the junction is the
// spanning item's own, 20 px past its end.
TEST(Gaps, GridLanesASpanningItemsOwnJunction) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:140px;height:200px;grid-template-columns:60px 60px'>"
            "<i style='grid-column:1/3;height:40px'></i></div>");
  ASSERT_NE(f.gaps("#g"), nullptr);
  EXPECT_EQ(f.col(0), "60+20 along 0+200 0-0>. 40-60>. | 2:7 3:0");
}

// A spanning item whose margin box is less than nothing leaves its junction nothing to cross: the junction is taken
// twice, with a crossed segment of no length between, and reaches from the gap before the item to the gap after its
// margin box, which ends above where it starts.
TEST(Gaps, GridLanesASpanningItemOfNegativeMargin) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:140px;column-gap:20px;row-gap:20px;"
            "grid-template-columns:60px 60px'><div style='height:40px'></div><div style='height:40px'></div>"
            "<div style='grid-column:1/-1;height:20px;margin-bottom:-30px'></div><div style='height:40px'></div><div style='height:40px'></div></div>");
  EXPECT_EQ(f.col(0), "60+20 along 0+110 40-70>0,3 40-70>0,3 | 1:6 2:7 3:6");
}

// Two items in the first lane, 20 px apart, beside one of 100 px: the lanes' own gutter does not part where both have one.
TEST(Gaps, GridLanesAGutterDoesNotPartTheSides) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:140px;grid-template-columns:60px 60px'>"
            "<i style='grid-column:1;height:40px'></i><i style='grid-column:2;height:100px'></i><i style='grid-column:1;height:40px'></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  ASSERT_EQ(g->gaps[0][0].both_count, 1u);
  EXPECT_EQ(number(g->gaps[0][0].both[0].start) + "-" + number(g->gaps[0][0].both[0].end), "0-100");
}

// Row lanes, centered along the stacking axis: the column gutters are the lanes' own, and the row gap runs with the
// stacking range, 60 px in, not over the content box. An empty container's gaps run over the content box.
TEST(Gaps, GridLanesRowsAndRange) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:220px;justify-content:center;grid-template-rows:40px 40px'>"
            "<i style='grid-row:1;width:40px'></i><i style='grid-row:1;width:40px'></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  EXPECT_EQ(g->stacking, GLAY_GAP_COLUMN);
  EXPECT_EQ(f.col(0), "100+20 along 0+40 | 1:6 after 40-60>0");
  EXPECT_EQ(f.row(0), "40+20 along 60+100 100-120>0 | 2:2");
  GapPage e("<div id=g class=g style='display:grid-lanes;width:140px;height:90px;grid-template-columns:60px 60px'></div>");
  EXPECT_EQ(e.col(0), "60+20 along 0+90 | 1:0");
}

// Lanes that are filled from their end, and searched from the last, count their gaps from there.
TEST(Gaps, GridLanesReversedCountFromTheirEnd) {
  GapPage f("<div id=g class=g style='display:grid-lanes;width:220px;grid-template-columns:repeat(3,60px);"
            "grid-lanes-direction:column fill-reverse track-reverse'>"
            "<i style='grid-column:1;height:40px'></i><i style='grid-column:1;height:40px'></i><i style='grid-column:1;height:40px'></i></div>");
  const GLAY_FragmentGaps * g = f.gaps("#g");
  ASSERT_NE(g, nullptr);
  ASSERT_EQ(g->count[0], 2u);
  ASSERT_EQ(g->count[1], 2u);
  EXPECT_EQ(g->gaps[0][0].number, 1u);
  EXPECT_EQ(g->gaps[0][1].number, 0u);
  EXPECT_EQ(g->gaps[1][0].number, 1u); // the higher of the lane's two
  EXPECT_EQ(g->gaps[1][1].number, 0u);
}

// Reversed in both axes: the first gap is the one nearest the right edge in the bottom line.
TEST(Gaps, FlexReversed) {
  GapPage f("<div id=g class=f style='flex-flow:row-reverse wrap-reverse'><i></i><i></i><i></i><i></i><i></i></div>");
  EXPECT_EQ(f.col(0), "140+20 along 60+40 | 1:0 before 40-60>0");
  EXPECT_EQ(f.col(1), "60+20 along 60+40 | 1:0 before 40-60>0");
  EXPECT_EQ(f.col(2), "140+20 along 0+40 | 1:0 after 40-60>0");
  EXPECT_EQ(f.row(0), "40+20 along 0+220 60-80>. 140-160>. | 3:0");
}

// A column container's gaps between items are row gaps. Its two lines share 200 px: 90 each and the gap.
TEST(Gaps, FlexColumn) {
  GapPage f("<div id=g class=f style='flex-direction:column;width:200px;height:100px'><i></i><i></i><i></i></div>");
  EXPECT_EQ(f.row(0), "40+20 along 0+90 | 1:0 after 90-110>0");
  EXPECT_EQ(f.col(0), "90+20 along 0+100 40-60>. | 2:0");
}

// Gaps of the two lines that touch or overlap make one junction; one whose place a negative margin moved before an
// earlier gap is still met in order.
TEST(Gaps, FlexJunctions) {
  GapPage f("<div id=g class=f style='width:300px'><i style='width:100px'></i><i style='width:180px'></i>"
            "<i style='width:120px'></i><i style='width:160px'></i></div>");
  EXPECT_EQ(f.row(0), "40+20 along 0+300 100-140>. | 2:0");
  // Gaps that touch are one junction: no point between them is without a gap on either side.
  GapPage t("<div id=g class=f><i></i><i style='width:80px'></i><i style='width:40px'></i><i></i><i></i><i></i></div>");
  EXPECT_EQ(t.row(0), "40+20 along 0+220 60-80>. 140-180>. | 3:0");
  // The first line's items end at 60 and 10 (80 + 60 - 130): its gaps are 60-80 and 10-30, then a 200 px item.
  GapPage n("<div id=g class=f style='width:300px'><i></i><i style='margin-right:-130px'></i><i style='width:200px'></i>"
            "<i style='width:300px'></i></div>");
  EXPECT_EQ(n.col(0), "60+20 along 0+40 | 1:0 after 40-60>0");
  EXPECT_EQ(n.col(1), "10+20 along 0+40 | 1:0 after 40-60>0");
  EXPECT_EQ(n.row(0), "40+20 along 0+300 10-30>. 60-80>. | 3:0");
}

// Nothing is recorded where no rule draws, and a restyle that turns one on records it.
TEST(Gaps, OnlyWhereARuleDraws) {
  GapPage f("<div id=g class=g style='rule-style:none'><i></i><i></i></div>"
            "<div id=h class=g style='rule-style:hidden,none'><i></i><i></i></div>"
            "<div id=r class=g style='rule-style:repeat(auto,none)'><i></i><i></i></div><div id=b style='rule:4px solid red'><p>X</div>"
            "<div id=e class=g></div><div id=k class=g style='column-rule-style:none'><i></i><i></i></div>");
  EXPECT_EQ(f.gaps("#g"), nullptr);
  EXPECT_EQ(f.gaps("#h"), nullptr);
  EXPECT_EQ(f.gaps("#r"), nullptr);
  EXPECT_EQ(f.gaps("#b"), nullptr);
  EXPECT_EQ(f.gaps("#e"), nullptr);
  ASSERT_NE(f.gaps("#k"), nullptr);
  EXPECT_EQ(f.gaps("#k")->count[1], 1u);
  EXPECT_EQ(glay_fragment_gaps(nullptr), nullptr);
}

// A rule's style is a painter's property, and what layout records depends on it: a restyle turns the record on and off.
TEST(Gaps, ARestyleRecordsAndDrops) {
  GapPage f("<div id=g class=g style='rule-style:none'><i></i><i></i></div>");
  ASSERT_EQ(f.gaps("#g"), nullptr);
  for (const char * style : {"rule-style:dotted", "rule-style:hidden", "rule-style:none,solid"}) {
    ASSERT_EQ(gmark_tree_element_set_attribute(f.p.el("#g"), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
    f.p.sync();
    GLAY_Change change = {f.p.el("#g"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(f.cx.c, &change, 1, nullptr), GLAY_OK);
    f.lay();
    EXPECT_EQ(f.gaps("#g") != nullptr, std::strcmp(style, "rule-style:hidden") != 0) << style;
  }
}

// The rules are one item right after the container's own decorations, in the chain its content scrolls through.
TEST(Gaps, PaintItem) {
  GapPage f("<div id=g class=f style='width:100px;height:50px;overflow:hidden'><i></i><i></i></div>");
  GLAY_PaintList * list = nullptr;
  ASSERT_EQ(glay_context_paint_list(f.cx.c, f.result, &list, nullptr), GLAY_OK);
  size_t found = 0;
  for (size_t i = 1; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i), * above = glay_paint_list_item(list, i - 1);
    if (it->kind != GLAY_PAINT_GAPS) {
      continue;
    }
    found++;
    EXPECT_EQ(glay_box_node(it->box), f.p.el("#g"));
    EXPECT_EQ(above->kind, GLAY_PAINT_DECORATIONS);
    EXPECT_EQ(above->fragment, it->fragment);
    EXPECT_NE(glay_fragment_gaps(it->fragment), nullptr);
    EXPECT_EQ(glay_paint_list_node(list, it->node)->kind, GLAY_PAINT_NODE_SCROLL);
    EXPECT_EQ(glay_paint_list_node(list, it->node)->parent, above->node);
    EXPECT_EQ(glay_unit_to_raw(it->rect.width), px(100));
  }
  EXPECT_EQ(found, 1u);
  glay_paint_list_destroy(list);
}

// The record grows with the gutters and the tracks the items span, not with the cells: a thousand tracks by a thousand
// under an item over all of them and one in a corner. Past the limit it is refused.
TEST(Gaps, Bounded) {
  std::vector<GLAY_GapSpan> gutters(999);
  for (int i = 0; i < 999; i++) {
    gutters[(size_t)i] = GLAY_GapSpan{U(10 + 12 * i), U(12 + 12 * i)};
  }
  const GLAY_GapSpan * const both[2] = {gutters.data(), gutters.data()};
  const size_t count[2] = {999, 999};
  const GLAY_GapSpan extent[2] = {{U(0), U(11998)}, {U(0), U(11998)}};
  const GLAY_GapArea areas[2] = {{{0, 0}, {1000, 1000}}, {{0, 0}, {1, 1}}};
  const GLAY_Allocator * a = glay_allocator_default();
  GLAY_FragmentGaps * out = nullptr;
  GLAY_Error e{};
  ASSERT_EQ(glay__gaps_grid(a, both, count, 0, extent, areas, 2, 1u << 20, &out, &e), GLAY_OK);
  size_t runs = 0;
  for (int x = 0; x < 2; x++) {
    for (size_t i = 0; i < out->count[x]; i++) {
      runs += out->gaps[x][i].run_count;
      EXPECT_EQ(out->gaps[x][i].junctions, out->gaps[x][0].junctions);
      EXPECT_EQ(out->gaps[x][i].runs[out->gaps[x][i].run_count - 1].end, 1000u);
    }
  }
  EXPECT_EQ(runs, 1998u);
  a->free_fn(a->ctx, out);
  // The items touch 999 + 1 gaps of each axis.
  EXPECT_EQ(glay__gaps_grid(a, both, count, 0, extent, areas, 2, 2000, &out, &e), GLAY_OK);
  a->free_fn(a->ctx, out);
  EXPECT_EQ(glay__gaps_grid(a, both, count, 0, extent, areas, 2, 1999, &out, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_grid_cells");
  EXPECT_EQ(out, nullptr);
}

// Every gap has its number among the container's of its axis; those between items go on counting from line to line.
TEST(Gaps, Numbers) {
  GapPage flex("<div id=g class=f><i></i><i></i><i></i><i></i><i></i></div>");
  GapPage grid("<div id=g class=g style='" + std::string(kThree) + "'><i></i></div>");
  for (const GLAY_FragmentGaps * g : {flex.gaps("#g"), grid.gaps("#g")}) {
    ASSERT_NE(g, nullptr);
    ASSERT_GT(g->count[GLAY_GAP_COLUMN], 1u);
    for (int axis = 0; axis < 2; axis++) {
      EXPECT_EQ(g->total[axis], g->count[axis]);
      for (size_t i = 0; i < g->count[axis]; i++) {
        EXPECT_EQ(g->gaps[axis][i].number, i) << axis;
      }
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
