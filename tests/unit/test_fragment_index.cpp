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

// The fragments of a divided box, found from each other (fragment_index.h).

#include <ghoti.io/layout/fragment_index.h>

#include "fragments.h"

#include <string>
#include <vector>

using namespace fragments;

namespace {

const std::string kBase = "body{margin:0;font:20px/20px Ahem} #m{column-fill:auto;column-gap:10px;width:310px;column-width:55px;height:100px;orphans:1;widows:1} "
                          "table{border-collapse:separate;border-spacing:0} td{padding:0}";

std::string raw(GLAY_Unit u) {
  return px(glay_unit_to_raw(u));
}

std::string say(const GLAY_FragmentIndexEntry & p) {
  return std::to_string(p.index) + "/" + std::to_string(p.count) + " " + raw(p.before) + "+" + raw(glay_fragment_size(p.fragment).block_size) + "/" + raw(p.whole) +
      (p.start_broken ? " s" : "") + (p.end_broken ? " e" : "") + (p.copy ? " copy " + std::to_string(p.copy) : "") + (p.past ? " past" : "");
}

struct Indexed {
  Page p;
  RecycledContext cx;
  GLAY_LayoutResult * r = nullptr;
  GLAY_FragmentIndex * x = nullptr;
  std::vector<const GLAY_Fragment *> all, columns; // in the tree's order; those with a box

  explicit Indexed(const std::string & inner, const std::string & sheet = "")
      : p("<div id=m>" + inner + "</div>", kBase + sheet), cx(p) {
    const GLAY_Environment env = viewport();
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(cx.c, &env, &r, &e), GLAY_OK) << (e.field ? e.field : e.message ? e.message : "");
    if (!r) {
      return;
    }
    EXPECT_EQ(glay_fragment_index_create(nullptr, r, &x, &e), GLAY_OK);
    std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(r)};
    const GLAY_Box * flow = nullptr; // the anonymous box the columns are fragments of
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      if (glay_fragment_box(f)) {
        all.push_back(f);
        if (glay_box_node(glay_fragment_box(f)) == p.el("#m")) {
          flow = glay_box_first_child(glay_fragment_box(f));
        }
        else if (glay_fragment_box(f) == flow) {
          columns.push_back(f);
        }
      }
      for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
  }
  Indexed(const Indexed &) = delete;
  Indexed & operator=(const Indexed &) = delete;
  ~Indexed() {
    glay_fragment_index_destroy(x);
    glay_layout_result_unref(r);
  }
  // The box of `#id`; where it has several, the outermost.
  const GLAY_Box * box(const std::string & id) const {
    for (const GLAY_Fragment * f : all) {
      if (glay_box_node(glay_fragment_box(f)) == p.el(("#" + id).c_str())) {
        return glay_fragment_box(f);
      }
    }
    return nullptr;
  }
  // The places of `#id`, by its box.
  std::string of(const std::string & id) const {
    std::string out;
    const GLAY_Box * b = box(id);
    for (size_t i = 0; i < glay_fragment_index_count(x, b); i++) {
      const GLAY_FragmentIndexEntry * at = glay_fragment_index_at(x, b, i);
      EXPECT_EQ(at->box, b);
      EXPECT_EQ(glay_fragment_box(at->fragment), b);
      out += (out.empty() ? "" : ", ") + say(*at);
    }
    EXPECT_EQ(glay_fragment_index_at(x, b, glay_fragment_index_count(x, b)), nullptr);
    return out;
  }
  // The places of `#id`, by its fragments in the tree's order.
  std::string found(const std::string & id) const {
    std::string out;
    const GLAY_Box * b = box(id);
    for (const GLAY_Fragment * f : all) {
      GLAY_FragmentIndexEntry at;
      if (glay_fragment_box(f) == b) {
        EXPECT_TRUE(glay_fragment_index_find(x, f, &at));
        EXPECT_EQ(at.fragment, f);
        EXPECT_EQ(at.box, b);
        out += (out.empty() ? "" : ", ") + say(at);
      }
    }
    return out;
  }
};

TEST(Fragment_index, ADividedBoxIsItsFragmentsPutTogether) {
  const Indexed i("<div id=a style='border:5px solid'><div id=b style='height:210px'></div></div><div id=c style='height:10px'></div>");
  const std::string a = "0/3 0+100/220 e, 1/3 100+100/220 s e, 2/3 200+20/220 s";
  EXPECT_EQ(i.of("a"), a);
  EXPECT_EQ(i.found("a"), a);
  EXPECT_EQ(i.of("b"), "0/3 0+95/210 e, 1/3 95+100/210 s e, 2/3 195+15/210 s");
  // One that was not divided is not listed, and is found whole.
  EXPECT_EQ(i.of("c"), "");
  EXPECT_EQ(i.found("c"), "0/1 0+10/10");
  EXPECT_EQ(i.of("m"), "");
  EXPECT_EQ(i.found("m"), "0/1 0+100/100");
  ASSERT_EQ(i.columns.size(), 3u);
  for (size_t k = 0; k < 3; k++) {
    EXPECT_EQ(glay_fragment_index_at(i.x, i.box("a"), k)->fragmentainer, i.columns[k]) << k;
    EXPECT_EQ(glay_fragment_index_at(i.x, i.box("b"), k)->fragmentainer, i.columns[k]) << k;
    // A column is a fragment of the flow they are made of, and is in no other one.
    GLAY_FragmentIndexEntry at;
    ASSERT_TRUE(glay_fragment_index_find(i.x, i.columns[k], &at));
    EXPECT_EQ(at.index, k);
    EXPECT_EQ(at.count, 3u);
    EXPECT_EQ(at.fragmentainer, nullptr);
  }
}

// A column and a column group of a table that columns divide are boxes of several fragments, so that what a painter positions by
// them, their backgrounds, is positioned by the whole (CSS Fragmentation 3, 5.4).
TEST(Fragment_index, TheColumnsOfADividedTableAreDividedBoxes) {
  const Indexed i("<table><colgroup id=g><col id=a></colgroup><tr><td><div class=k></div></td></tr><tr><td><div class=k></div></td></tr>"
                  "<tr><td><div class=k></div></td></tr></table>", " .k{width:20px;height:80px;break-inside:avoid}");
  const std::string want = "0/3 0+80/240 e, 1/3 80+80/240 s e, 2/3 160+80/240 s";
  EXPECT_EQ(i.of("a"), want);
  EXPECT_EQ(i.of("g"), want);
}

// The room left under content that did not fit is a part of the box (CSS Fragmentation 3, 5.1): 20px in each column here.
TEST(Fragment_index, TheRoomLeftInAFragmentainerIsPartOfTheBox) {
  const Indexed i("<div id=a><div class=k></div><div class=k></div><div class=k></div><div class=k></div><div class=k></div></div>", " .k{height:40px;break-inside:avoid}");
  EXPECT_EQ(i.of("a"), "0/3 0+100/240 e, 1/3 100+100/240 s e, 2/3 200+40/240 s");
}

// A box of 30px whose content goes on: its later fragments only hold that.
TEST(Fragment_index, FragmentsAfterTheEndOfTheBoxAreMarked) {
  const Indexed i("<div id=a style='height:30px;border-bottom:5px solid'><div id=b style='height:220px'></div></div>");
  const std::string a = "0/1 0+35/35, 1/1 35+0/35 s e past, 1/1 35+0/35 s e past";
  EXPECT_EQ(i.of("a"), a);
  EXPECT_EQ(i.found("a"), a);
  EXPECT_EQ(i.of("b"), "0/3 0+100/220 e, 1/3 100+100/220 s e, 2/3 200+20/220 s");
}

// Its first two fragments are the box's, and the third is not.
TEST(Fragment_index, ABoxThatWasDividedMayEndBeforeItsContent) {
  const Indexed i("<div id=a style='height:150px'><div id=b style='height:250px'></div></div>");
  EXPECT_EQ(i.of("a"), "0/2 0+100/150 e, 1/2 100+50/150 s, 2/2 150+0/150 s e past");
}

// A positioned box that begins in the column before its containing block is in an empty fragment of that there, which is none of the block's.
TEST(Fragment_index, AFragmentAheadOfItsBoxIsNoneOfIt) {
  const Indexed i("<div style='height:120px'></div><div id=p style='position:relative;height:50px'><div id=f style='position:absolute;top:-50px;height:100px'></div></div>");
  EXPECT_EQ(i.of("p"), "");
  EXPECT_EQ(i.of("f"), "0/2 0+30/100 e, 1/2 30+70/100 s");
  size_t ahead = 0;
  for (const GLAY_Fragment * f : i.all) {
    ahead += glay_fragment_part(f) == GLAY_FRAGMENT_AHEAD && glay_fragment_box(f) == i.box("p");
  }
  EXPECT_EQ(ahead, 1u);
  // Nor of one that has several.
  const Indexed two("<div style='height:120px'></div><div id=p style='position:relative;height:100px'><div id=f style='position:absolute;top:-50px;height:30px'></div></div>");
  EXPECT_EQ(two.of("p"), "0/2 0+80/100 e, 1/2 80+20/100 s");
  EXPECT_EQ(two.of("f"), "");
}

TEST(Fragment_index, ARepeatedHeaderIsWholeEachTime) {
  const std::string row = "<tr><td><div style='height:40px'></div></td></tr>";
  const Indexed i("<table id=t><thead id=h style='break-inside:avoid'><tr id=r><td id=d><div id=e style='height:20px'></div></td></tr></thead><tbody id=g>" + row + row + row + row +
      row + "</tbody></table>");
  EXPECT_EQ(i.of("h"), "0/1 0+20/20, 0/1 0+20/20 copy 1, 0/1 0+20/20 copy 2");
  EXPECT_EQ(i.found("h"), i.of("h"));
  EXPECT_EQ(i.of("r"), "0/1 0+20/20, 0/1 0+20/20 copy 1, 0/1 0+20/20 copy 2"); // (of the header's place)
  // What is in it is as in the first one.
  EXPECT_EQ(i.of("d"), "");
  EXPECT_EQ(i.found("d"), "0/1 0+20/20, 0/1 0+20/20, 0/1 0+20/20");
  EXPECT_EQ(i.found("e"), "0/1 0+20/20, 0/1 0+20/20, 0/1 0+20/20");
  EXPECT_EQ(i.of("g"), "0/3 0+80/200 e, 1/3 80+80/200 s e, 2/3 160+40/200 s");
}

// A box divided in a repeated one is divided alike in each copy, and none of them counts the others'.
TEST(Fragment_index, ABoxDividedInARepeatedOneIsCountedInEachCopy) {
  const std::string row = "<tr><td><div style='height:40px'></div></td></tr>";
  const Indexed i("<table id=t><thead style='break-inside:avoid'><tr><td><div id=n><div id=e style='height:30px'></div></div></td></tr></thead><tbody>" + row + row + row + row +
          "</tbody></table>",
      " #n{columns:2;column-gap:0;column-fill:auto;height:20px;width:40px}");
  const std::string once = "0/2 0+20/30 e, 1/2 20+10/30 s";
  EXPECT_EQ(i.of("e"), once + ", 0/2 0+20/30 e copy 1, 1/2 20+10/30 s copy 1");
  EXPECT_EQ(i.found("e"), once + ", " + once);
}

// What a fragment itself says of those before it is the same.
TEST(Fragment_index, WhatIsBeforeAFragmentIsWhatItWasContinuedAfter) {
  const std::string row = "<tr><td><div style='height:37px'></div></td><td style='vertical-align:top'><div style='height:61px'></div></td></tr>";
  const Indexed i("<div style='padding:3px'><div style='border:2px solid;height:130px'><div style='height:41px'></div></div><table style='border:1px solid'>" + row + row + row +
      "</table><div style='display:flex;flex-direction:column'><div style='height:70px'></div><div style='height:70px'></div></div>AB CD EF GH IJ KL</div>");
  size_t divided = 0;
  for (const GLAY_Fragment * f : i.all) {
    GLAY_FragmentIndexEntry at;
    ASSERT_TRUE(glay_fragment_index_find(i.x, f, &at));
    EXPECT_EQ(raw(at.before), raw(glay_fragment_consumed_block_size(f)));
    EXPECT_EQ(at.start_broken, glay_fragment_part(f) == GLAY_FRAGMENT_CONTINUED);
    divided += at.index > 0;
  }
  EXPECT_GT(divided, 12u);
}

TEST(Fragment_index, NothingIsListedWhereNothingWasDivided) {
  const Indexed i("<div id=a>AB <span id=s>CD EF</span></div>");
  for (const GLAY_Fragment * f : i.all) {
    GLAY_FragmentIndexEntry at;
    ASSERT_TRUE(glay_fragment_index_find(i.x, f, &at));
    EXPECT_EQ(at.count, 1u);
    EXPECT_EQ(glay_fragment_index_count(i.x, at.box), 0u);
  }
}

TEST(Fragment_index, WhatIsMissingIsRefused) {
  const Indexed i("<div id=a>AB</div>");
  GLAY_FragmentIndex * x = i.x;
  GLAY_FragmentIndexEntry at;
  GLAY_Error e{};
  EXPECT_EQ(glay_fragment_index_create(nullptr, nullptr, &x, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(x, nullptr);
  EXPECT_STREQ(e.field, "result");
  EXPECT_EQ(glay_fragment_index_create(nullptr, i.r, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "out");
  EXPECT_FALSE(glay_fragment_index_find(nullptr, i.all[0], &at));
  EXPECT_FALSE(glay_fragment_index_find(i.x, nullptr, &at));
  EXPECT_FALSE(glay_fragment_index_find(i.x, i.all[0], nullptr));
  EXPECT_EQ(glay_fragment_index_count(nullptr, i.box("a")), 0u);
  EXPECT_EQ(glay_fragment_index_count(i.x, nullptr), 0u);
  EXPECT_EQ(glay_fragment_index_at(nullptr, i.box("a"), 0), nullptr);
  glay_fragment_index_destroy(nullptr);
  // A line is no box's.
  std::vector<const GLAY_Fragment *> todo{glay_layout_result_fragment(i.r)};
  size_t lines = 0;
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    if (!glay_fragment_box(f)) {
      lines++;
      EXPECT_FALSE(glay_fragment_index_find(i.x, f, &at));
    }
    for (size_t k = 0; k < glay_fragment_child_count(f); k++) {
      todo.push_back(glay_fragment_child(f, k));
    }
  }
  EXPECT_GT(lines, 0u);
}

TEST(Fragment_index, EveryAllocationMayFail) {
  std::string inner;
  for (int k = 0; k < 40; k++) { // more boxes and more fragments than the arrays and maps begin with
    inner += "<div style='height:" + std::to_string(60 + k) + "px'><div style='height:55px'></div></div>";
  }
  const Indexed i(inner);
  size_t fails = 0;
  for (;; fails++) {
    Counter c;
    c.fail = fails;
    GLAY_FragmentIndex * x = nullptr;
    GLAY_Error e{};
    const GLAY_Result r = glay_fragment_index_create(&c.a, i.r, &x, &e);
    glay_fragment_index_destroy(x);
    EXPECT_EQ(c.live, 0u) << fails;
    if (r == GLAY_OK) {
      break;
    }
    ASSERT_EQ(r, GLAY_ERR_OOM);
    ASSERT_EQ(x, nullptr);
    ASSERT_LT(fails, 100u);
  }
  EXPECT_GT(fails, 10u);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
