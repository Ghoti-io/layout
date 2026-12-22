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

// Floats (float_internal.h): each of CSS 2 9.5.1's nine rules by hand, and all of them over random floats against a
// search that reads the rules one float at a time; the sides `float` and `clear` name in each writing mode; the
// shrink-to-fit width of 10.3.5; and how the work grows on the shapes of page that are worst for it.

#include "../test_helpers.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <random>
#include <vector>

extern "C" { // flow_internal.h, which it includes, is only ever read as C elsewhere
#include "../../src/flow/float_internal.h"
}

namespace {

constexpr GLAY_ExclusionSide kStart = GLAY_EXCLUSION_INLINE_START, kEnd = GLAY_EXCLUSION_INLINE_END;
constexpr int64_t kMax = GLAY_UNIT_MAX_RAW;

GLAY_Unit Units(int64_t raw) {
  return glay_unit_from_raw(raw, nullptr);
}
int64_t Raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

// The floats of one formatting context, placed one after the other in the containing block [from, to).
struct Floats {
  GLAY_ExclusionSpace * s = nullptr;
  GLAY_Limits limits;
  const GLAY_Allocator * allocator;
  size_t visits = 0;
  int64_t from = 0, to = 100;
  bool mirrored = false;
  explicit Floats(const GLAY_Allocator * a = nullptr) : allocator(a) {
    EXPECT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
  }
  Floats(const Floats &) = delete;
  Floats & operator=(const Floats &) = delete;
  ~Floats() {
    glay_exclusions_unref(s);
  }
  // Where a float of this margin box goes; `top` is the highest its containing block and the content before it allow.
  GLAY_Exclusion at(GLAY_ExclusionSide side, int64_t w, int64_t h, int64_t top = 0, unsigned clear = 0) {
    GLAY_FloatPlace p;
    p.side = side;
    p.clear = clear;
    p.top = Units(top);
    p.inline_start = Units(from);
    p.inline_end = Units(to);
    p.size.inline_size = Units(w);
    p.size.block_size = Units(h);
    p.mirrored = mirrored;
    GLAY_Exclusion e{};
    glay__float_position(s, &p, &e, &visits, nullptr);
    EXPECT_EQ(e.side, side);
    EXPECT_EQ(Raw(e.rect.size.inline_size), w);
    EXPECT_EQ(Raw(e.rect.size.block_size), h);
    return e;
  }
  // The space with `e` added, in place of the one before it.
  void add(const GLAY_Exclusion & e) {
    GLAY_ExclusionSpace * next = nullptr;
    ASSERT_EQ(glay__float_add(&limits, allocator, s, &e, &next, nullptr), GLAY_OK);
    glay_exclusions_unref(s);
    s = next;
  }
  std::pair<int64_t, int64_t> put(GLAY_ExclusionSide side, int64_t w, int64_t h, int64_t top = 0, unsigned clear = 0) {
    GLAY_Exclusion e = at(side, w, h, top, clear);
    add(e);
    return {Raw(e.rect.offset.inline_offset), Raw(e.rect.offset.block_offset)};
  }
};

using At = std::pair<int64_t, int64_t>; // the margin box's inline and block offset

// Rule 1: not past the containing block's edge on its own side, also where a float before it is further out.
TEST(Float, Rule1StaysInsideItsOwnEdge) {
  Floats f;
  f.put(kStart, 10, 50);
  f.put(kEnd, 10, 50);
  f.from = 20; // a narrower block below the two, within their reach and clear of them
  f.to = 80;
  EXPECT_EQ(f.put(kStart, 5, 5), At(20, 0));
  EXPECT_EQ(f.put(kEnd, 5, 5), At(75, 0));
}

// Rule 2: beside each float before it on its side, or below it.
TEST(Float, Rule2GoesBesideOrBelowTheOnesOnItsSide) {
  Floats f;
  EXPECT_EQ(f.put(kStart, 40, 10), At(0, 0));
  EXPECT_EQ(f.put(kStart, 40, 20), At(40, 0));
  EXPECT_EQ(f.put(kStart, 40, 5), At(0, 20)); // not in the gap under the first: the second is still beside that
  EXPECT_EQ(f.put(kStart, 70, 5), At(0, 25));
  Floats e;
  EXPECT_EQ(e.put(kEnd, 40, 10), At(60, 0));
  EXPECT_EQ(e.put(kEnd, 40, 20), At(20, 0));
  EXPECT_EQ(e.put(kEnd, 40, 5), At(60, 20));
  EXPECT_EQ(e.put(kEnd, 70, 5), At(30, 25));
}

// Rule 3: no overlap with a float of the other side that is next to it, though it may touch it.
TEST(Float, Rule3KeepsClearOfTheOtherSide) {
  Floats f;
  EXPECT_EQ(f.put(kEnd, 40, 10), At(60, 0));
  EXPECT_EQ(Raw(f.at(kStart, 60, 10).rect.offset.block_offset), 0);
  EXPECT_EQ(f.put(kStart, 61, 10), At(0, 10));
  Floats e;
  EXPECT_EQ(e.put(kStart, 40, 10), At(0, 0));
  EXPECT_EQ(Raw(e.at(kEnd, 60, 10).rect.offset.block_offset), 0);
  EXPECT_EQ(e.put(kEnd, 61, 10), At(39, 10));
}

// Where it departs from rules 3 and 7, as browsers do: one wider than its containing block sticks out over a float beside
// that block, of either side, and only one that reaches into the block pushes it down.
TEST(Float, OneWiderThanItsBlockIsPlacedByTheFloatsInTheBlock) {
  Floats o;
  EXPECT_EQ(o.put(kEnd, 10, 10), At(90, 0));
  o.to = 90; // the block touches the float
  EXPECT_EQ(Raw(o.at(kStart, 90, 5).rect.offset.block_offset), 0);
  EXPECT_EQ(Raw(o.at(kStart, 91, 5).rect.offset.block_offset), 0);
  EXPECT_EQ(Raw(o.at(kStart, 500, 5).rect.offset.block_offset), 0);
  o.to = 91; // and now it reaches under it
  EXPECT_EQ(Raw(o.at(kStart, 90, 5).rect.offset.block_offset), 0);
  EXPECT_EQ(Raw(o.at(kStart, 91, 5).rect.offset.block_offset), 10);
  EXPECT_EQ(Raw(o.at(kStart, 500, 5).rect.offset.block_offset), 10);
  Floats e;
  EXPECT_EQ(e.put(kStart, 10, 10), At(0, 0));
  e.from = 10;
  EXPECT_EQ(e.put(kEnd, 91, 5), At(9, 0));
  Floats b; // between one of each side, clear of both
  b.put(kStart, 10, 10);
  b.put(kEnd, 10, 10);
  b.from = 20;
  b.to = 80;
  EXPECT_EQ(Raw(b.at(kStart, 90, 5).rect.offset.block_offset), 0);
  EXPECT_EQ(b.put(kStart, 90, 5), At(20, 0));
  EXPECT_EQ(b.put(kStart, 90, 5), At(20, 5)); // below its own, which is in the block
}

// Rules 4 and 6: not above its containing block's top, nor above the line of the content before it, which `top` says.
TEST(Float, Rules4And6StayBelowTheTopTheyAreGiven) {
  Floats f;
  f.put(kStart, 10, 10);
  EXPECT_EQ(f.put(kStart, 10, 10, 4), At(10, 4));
  EXPECT_EQ(f.put(kEnd, 10, 10, 30), At(90, 30));
}

// Rule 5: not above any float before it, on either side.
TEST(Float, Rule5StaysBelowTheTopOfEveryFloatBefore) {
  Floats f;
  f.put(kStart, 60, 10);
  EXPECT_EQ(f.put(kStart, 60, 10), At(0, 10));
  EXPECT_EQ(f.put(kEnd, 40, 10), At(60, 10)); // there was room at 0
  EXPECT_EQ(f.put(kEnd, 0, 0), At(60, 10));
  Floats z; // one that takes up no room has a top all the same
  z.put(kStart, 0, 0, 7);
  EXPECT_EQ(z.put(kEnd, 10, 10), At(90, 7));
}

// Rule 7: with one of its side beside it, not past the containing block's other edge; alone at its edge it may stick out.
TEST(Float, Rule7SticksOutOnlyWhereItIsFirst) {
  Floats f;
  EXPECT_EQ(f.put(kStart, 150, 10), At(0, 0));
  EXPECT_EQ(f.put(kStart, 1, 10), At(0, 10));
  EXPECT_EQ(f.put(kStart, 100, 10), At(0, 20));
  Floats e;
  EXPECT_EQ(e.put(kEnd, 150, 10), At(-50, 0));
  EXPECT_EQ(e.put(kEnd, 1, 10), At(99, 10));
  EXPECT_EQ(e.put(kEnd, 100, 10), At(0, 20));
}

// Rules 8 and 9: as high as it can be, and only then as far to its side: a higher place further in is preferred.
TEST(Float, Rules8And9PreferHigherToFurtherOut) {
  Floats f;
  f.put(kStart, 50, 100);
  f.put(kStart, 30, 10);
  EXPECT_EQ(Raw(f.at(kStart, 20, 5).rect.offset.inline_offset), 80); // at the top, furthest in
  EXPECT_EQ(f.put(kStart, 21, 5), At(50, 10));                      // at 10, and not at the edge at 100
  EXPECT_EQ(f.put(kEnd, 10, 5), At(90, 10));
}

// The rule `clear` adds: below the outer bottom of every earlier float of the sides it names.
TEST(Float, ClearGoesBelowTheSidesItNames) {
  Floats f;
  f.put(kStart, 10, 30);
  f.put(kEnd, 10, 50);
  EXPECT_EQ(Raw(f.at(kStart, 10, 10, 0, GLAY_EXCLUSION_SIDE_START).rect.offset.block_offset), 30);
  EXPECT_EQ(Raw(f.at(kStart, 10, 10, 0, GLAY_EXCLUSION_SIDE_END).rect.offset.block_offset), 50);
  EXPECT_EQ(Raw(f.at(kEnd, 10, 10, 0, GLAY_EXCLUSION_SIDE_START).rect.offset.block_offset), 30);
  EXPECT_EQ(Raw(f.at(kEnd, 10, 10, 0, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END).rect.offset.block_offset), 50);
  EXPECT_EQ(Raw(f.at(kEnd, 10, 10, 60, GLAY_EXCLUSION_SIDE_START).rect.offset.block_offset), 60);
}

// A margin box of no block size, or a negative one, has nothing beside it (9.5's note), and one of a negative inline
// size, or none, takes nothing from the side it is on, though a float or a box after it is not above it.
TEST(Float, EmptyAndNegativeMarginBoxes) {
  Floats f;
  EXPECT_EQ(f.put(kStart, 40, 0), At(0, 0));
  EXPECT_EQ(f.put(kStart, 40, -5), At(0, 0));
  EXPECT_EQ(f.put(kStart, 40, 10), At(0, 0));
  EXPECT_EQ(f.put(kStart, -10, 10), At(40, 0));
  EXPECT_EQ(f.put(kStart, 20, 10), At(40, 0));
  EXPECT_EQ(f.put(kEnd, -10, 10), At(110, 0));
  EXPECT_EQ(f.put(kEnd, 20, 10), At(80, 0));
  EXPECT_EQ(f.put(kStart, 100, 0), At(0, 10)); // it takes no room and needs it all the same
}

TEST(Float, AMarginBoxOfNoWidthNarrowsNothing) {
  Floats f;
  EXPECT_EQ(f.put(kStart, 40, 10), At(0, 0));
  EXPECT_EQ(f.put(kStart, 0, 50), At(40, 0));
  EXPECT_EQ(f.put(kEnd, 0, 60), At(100, 0));
  EXPECT_EQ(f.put(kStart, 100, 10), At(0, 10)); // across the one at 40
  EXPECT_EQ(f.put(kStart, 100, 10, 0, GLAY_EXCLUSION_SIDE_START), At(0, 50)); // `clear` counts it
  // Where a float that sticks out leaves less than no room, it is at the inline-start end of that, and not below.
  for (bool mirrored : {false, true}) {
    Floats g;
    g.mirrored = mirrored;
    EXPECT_EQ(g.put(kStart, 140, 10), At(0, 0));
    EXPECT_EQ(g.put(kStart, 0, 10), At(mirrored ? 100 : 140, 0));
    EXPECT_EQ(g.put(kEnd, 0, 10), At(mirrored ? 100 : 140, 0));
    EXPECT_EQ(g.put(kEnd, -8, 10), At(mirrored ? 108 : 148, 0));
  }
}

TEST(Float, StopsAtTheLimitOnFloats) {
  Floats f;
  f.limits.max_floats = 2;
  f.put(kStart, 1, 1);
  f.put(kStart, 1, 1);
  GLAY_Exclusion e = f.at(kStart, 1, 1);
  GLAY_ExclusionSpace * next = nullptr;
  GLAY_Error error{};
  EXPECT_EQ(glay__float_add(&f.limits, nullptr, f.s, &e, &next, &error), GLAY_ERR_LIMIT);
  EXPECT_STREQ(error.field, "max_floats");
  EXPECT_EQ(next, nullptr);
}

// ---- the rules read one at a time ----

struct Box {
  GLAY_ExclusionSide side;
  int64_t x, y, w, h;
  int64_t right() const {
    return std::clamp(x + w, -kMax, kMax);
  }
  int64_t bottom() const {
    return std::clamp(y + h, -kMax, kMax);
  }
};

struct Asked {
  GLAY_ExclusionSide side;
  int64_t w, h, top, from, to;
  unsigned clear;
};

// Where the rules put a float: every height where it could come to lie, in order, and there the place furthest out that
// rules 1 and 2 leave, until one satisfies rules 3 and 7, a float outside of the containing block counting for rule 3 only
// where the box itself has no part outside, and one of no width, or a negative one, for neither 2 nor 3, as in browsers.
At ByTheRules(const std::vector<Box> & before, const Asked & a) {
  int64_t top = a.top; // 4 and 6
  for (const Box & b : before) {
    top = std::max(top, b.y); // 5
    if (a.clear & (b.side == kStart ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END)) {
      top = std::max(top, b.bottom()); // 10
    }
  }
  if (a.w <= 0) { // it fits anywhere, at the start of a room that is less than nothing
    int64_t start = a.from, end = a.to;
    for (const Box & b : before) {
      if (b.w > 0 && b.y < b.bottom() && b.y <= top && top < b.bottom()) {
        start = b.side == kStart ? std::max(start, b.right()) : start;
        end = b.side == kEnd ? std::min(end, b.x) : end;
      }
    }
    end = std::max(start, end);
    return {std::clamp(a.side == kStart ? start : end - a.w, -kMax, kMax), top};
  }
  std::vector<int64_t> tops{top};
  for (const Box & b : before) {
    if (b.bottom() > top) {
      tops.push_back(b.bottom());
    }
  }
  std::sort(tops.begin(), tops.end());
  for (int64_t y : tops) { // 8
    bool start = a.side == kStart, good = true;
    int64_t near = start ? a.from : a.to; // 1 and 9: the edge the float is put against
    for (const Box & b : before) {
      if (b.side == a.side && b.w > 0 && y < b.bottom()) { // 2
        near = start ? std::max(near, b.right()) : std::min(near, b.x);
      }
    }
    int64_t x = start ? near : near - a.w;
    for (const Box & b : before) {
      if (b.side != a.side && b.w > 0 && y < b.bottom()) { // 3
        good = good && (start ? b.x == kMax || x + a.w <= b.x || (near == a.from && b.x >= a.to)
                              : b.right() == -kMax || x >= b.right() || (near == a.to && b.right() <= a.from));
      }
    }
    if (near != (start ? a.from : a.to)) { // 7
      good = good && (start ? x + a.w <= a.to : x >= a.from);
    }
    if (good) {
      return {std::clamp(x, -kMax, kMax), y};
    }
  }
  ADD_FAILURE() << "below every float there is room";
  return {0, 0};
}

void RandomFloats(unsigned seed, bool wide) {
  std::mt19937 g(seed);
  auto in = [&g](int64_t lo, int64_t hi) {
    return std::uniform_int_distribution<int64_t>(lo, hi)(g);
  };
  auto size = [&in, wide](int64_t up_to) -> int64_t {
    int64_t k = in(0, 11);
    return k == 0 ? 0 : k == 1 ? -in(1, 10) : wide && k < 4 ? kMax - in(0, 200) : in(1, up_to);
  };
  // A float laid out is one more in its own list and in a mirrored one, where every side is the other.
  Floats f, m;
  m.mirrored = true;
  std::vector<Box> before;
  GLAY_ExclusionSpace * fork = nullptr;
  std::vector<Box> fork_before;
  for (int i = 0; i < 120; i++) {
    Asked a;
    a.side = in(0, 1) ? kStart : kEnd;
    a.w = size(in(0, 5) ? 40 : 160);
    a.h = size(30);
    a.top = in(0, 3) ? 0 : in(0, 400);
    a.from = in(0, 3) ? 0 : in(-20, 50);
    a.to = in(0, 3) ? std::max<int64_t>(a.from, 100) : a.from + in(0, 90);
    a.clear = in(0, 9) ? 0 : static_cast<unsigned>(in(1, 3));
    if (wide && i == 60) {
      a.top = kMax - 50;
    }
    if (i == 40) { // a trial from here on is dropped later, and another goes on from the same floats
      fork = glay_exclusions_ref(f.s);
      fork_before = before;
    }
    if (i == 80) {
      glay_exclusions_unref(f.s);
      f.s = fork;
      before = fork_before;
    }
    At want = ByTheRules(before, a);
    f.from = a.from;
    f.to = a.to;
    GLAY_Exclusion e = f.at(a.side, a.w, a.h, a.top, a.clear);
    ASSERT_EQ(At(Raw(e.rect.offset.inline_offset), Raw(e.rect.offset.block_offset)), want)
        << "seed " << seed << ", float " << i << ": side " << a.side << ", " << a.w << " by " << a.h << " from " << a.top
        << " between " << a.from << " and " << a.to << ", clear " << a.clear;
    f.add(e);
    before.push_back(Box{a.side, want.first, want.second, a.w, a.h});
    if (!wide && i < 80) {
      m.from = -a.to;
      m.to = -a.from;
      unsigned clear = (a.clear & 1u) << 1 | a.clear >> 1;
      ASSERT_EQ(m.put(a.side == kStart ? kEnd : kStart, a.w, a.h, a.top, clear), At(-(want.first + a.w), want.second))
          << "seed " << seed << ", float " << i << " mirrored";
    }
  }
}

TEST(Float, RandomFloatsFollowTheRulesAndMirror) {
  for (unsigned seed = 1; seed <= 150; seed++) {
    ASSERT_NO_FATAL_FAILURE(RandomFloats(seed, false));
  }
}

TEST(Float, RandomFloatsOfSaturatingSizesFollowTheRules) {
  for (unsigned seed = 1001; seed <= 1150; seed++) {
    ASSERT_NO_FATAL_FAILURE(RandomFloats(seed, true));
  }
}

// ---- sides ----

// The computed style of an element, kept.
struct Style {
  GMARK_CSS_Computed_Style * s = nullptr;
  Style(const Page & p, const char * selector) {
    uint64_t version = 0;
    EXPECT_EQ(p.t()->style(p.t()->user, p.el(selector), GLAY_PSEUDO_NONE, &s, &version, nullptr), GLAY_OK);
  }
  Style(const Style &) = delete;
  Style & operator=(const Style &) = delete;
  ~Style() {
    gmark_css_computed_free(s);
  }
};

const GLAY_FlowProps & Props() {
  static GLAY_FlowProps props;
  static const GLAY_Result r = glay__flow_props_init(&props, registry(), nullptr);
  EXPECT_EQ(r, GLAY_OK);
  return props;
}

GMARK_CSS_Property_Id Id(const char * name) {
  return gmark_css_registry_find_property(registry(), name, std::strlen(name));
}

const GMARK_CSS_Writing_Mode kModes[] = {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_WRITING_MODE_VERTICAL_RL,
    GMARK_CSS_WRITING_MODE_VERTICAL_LR, GMARK_CSS_WRITING_MODE_SIDEWAYS_RL, GMARK_CSS_WRITING_MODE_SIDEWAYS_LR};

GMARK_CSS_Flow FlowOf(GMARK_CSS_Writing_Mode mode, bool rtl, bool upright = false) {
  GMARK_CSS_Flow flow{};
  flow.writing_mode = mode;
  flow.direction = rtl ? GMARK_CSS_DIRECTION_RTL : GMARK_CSS_DIRECTION_LTR;
  flow.text_orientation = upright ? GMARK_CSS_TEXT_ORIENTATION_UPRIGHT : GMARK_CSS_TEXT_ORIENTATION_MIXED;
  return flow;
}

GLAY_LogicalRect Logical(int64_t x, int64_t y, int64_t w, int64_t h) {
  GLAY_LogicalRect r;
  r.offset.inline_offset = Units(x);
  r.offset.block_offset = Units(y);
  r.size.inline_size = Units(w);
  r.size.block_size = Units(h);
  return r;
}

GLAY_PhysicalRect Physical(const GMARK_CSS_Flow & flow, int64_t inline_size, int64_t block_size, const GLAY_LogicalRect & r) {
  bool across = flow.writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
  GLAY_PhysicalRect out{};
  EXPECT_EQ(glay_logical_to_physical(&flow, Units(across ? inline_size : block_size), Units(across ? block_size : inline_size),
                &r, &out, nullptr), GLAY_OK);
  return out;
}

// `left` and `right` are the line-left and line-right sides in every mode, and the logical values go by the containing
// block's direction; the same floats laid out in each direction are the same physical rectangles.
TEST(Float, SidesFollowTheContainingBlocksLines) {
  Page p("<div id=l></div><div id=r></div><div id=s></div><div id=e></div><div id=n></div>",
      "#l{float:left} #r{float:right} #s{float:inline-start} #e{float:inline-end}");
  GMARK_CSS_Property_Id float_ = Id("float");
  for (GMARK_CSS_Writing_Mode mode : kModes) {
    for (int upright = 0; upright < 2; upright++) {
      std::vector<GLAY_PhysicalRect> rects[2];
      for (int rtl = 0; rtl < 2; rtl++) {
        SCOPED_TRACE(testing::Message() << "mode " << mode << " rtl " << rtl << " upright " << upright);
        GMARK_CSS_Flow flow = FlowOf(mode, rtl, upright);
        bool vertical = mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR;
        GLAY_ExclusionSide start = rtl && !(upright && vertical) ? kEnd : kStart;
        struct {
          const char * id;
          GLAY_ExclusionSide side;
        } const sides[] = {{"#l", kStart}, {"#r", kEnd}, {"#s", start}, {"#e", start == kStart ? kEnd : kStart}};
        GLAY_ExclusionSide side[4];
        for (int i = 0; i < 4; i++) {
          Style s(p, sides[i].id);
          ASSERT_TRUE(glay__float_side(gmark_css_computed_root(s.s, float_), &flow, &side[i]));
          EXPECT_EQ(side[i], sides[i].side) << sides[i].id;
        }
        Style none(p, "#n");
        GLAY_ExclusionSide untouched = kEnd;
        EXPECT_FALSE(glay__float_side(gmark_css_computed_root(none.s, float_), &flow, &untouched));
        EXPECT_EQ(untouched, kEnd);
        // Placed in the context, read back in the block's own flow, and then on the page.
        GLAY_ContextFrame frame = glay__context_frame(&flow, GLAY_LogicalOffset{}, Units(100));
        Floats f;
        const int which[] = {0, 0, 1, 1, 0, 1, 0};
        const int64_t w[] = {30, 25, 20, 40, 60, 10, 110}, h[] = {10, 30, 15, 8, 20, 5, 4};
        for (int i = 0; i < 7; i++) {
          GLAY_Exclusion e = f.at(side[which[i]], w[i], h[i]);
          f.add(e);
          rects[rtl].push_back(Physical(flow, 100, 500, glay__context_to_box(&frame, e.rect, nullptr)));
        }
      }
      for (size_t i = 0; i < rects[0].size(); i++) {
        const GLAY_PhysicalRect & a = rects[0][i], & b = rects[1][i];
        EXPECT_EQ(Raw(a.x), Raw(b.x)) << "mode " << mode << ", float " << i;
        EXPECT_EQ(Raw(a.y), Raw(b.y)) << "mode " << mode << ", float " << i;
      }
    }
  }
}

// Every value of `clear` (CSS 2 9.5.2, CSS Logical 1, CSS Page Floats 3) by hand: the sides in the context, 1 line-left
// and 2 line-right. In vertical text `top` and `bottom` are inline sides, and line-left is the bottom in sideways-lr.
TEST(Float, ClearNamesTheSidesInEveryFlow) {
  const char * const values[] = {"none", "left", "right", "both", "both-inline", "both-block", "inline-start", "inline-end",
      "block-start", "block-end", "top", "bottom"};
  struct {
    GMARK_CSS_Writing_Mode mode;
    bool rtl, upright;
    unsigned sides[12];
  } const rows[] = {
      {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, false, false, {0, 1, 2, 3, 3, 3, 1, 2, 1, 2, 1, 2}},
      {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, true, false, {0, 1, 2, 3, 3, 3, 2, 1, 2, 1, 2, 1}},
      {GMARK_CSS_WRITING_MODE_VERTICAL_RL, false, false, {0, 1, 2, 3, 3, 3, 1, 2, 1, 2, 1, 2}},
      {GMARK_CSS_WRITING_MODE_VERTICAL_RL, true, false, {0, 1, 2, 3, 3, 3, 2, 1, 2, 1, 1, 2}},
      {GMARK_CSS_WRITING_MODE_VERTICAL_LR, true, true, {0, 1, 2, 3, 3, 3, 1, 2, 1, 2, 1, 2}},
      {GMARK_CSS_WRITING_MODE_SIDEWAYS_LR, false, false, {0, 1, 2, 3, 3, 3, 1, 2, 1, 2, 2, 1}},
      {GMARK_CSS_WRITING_MODE_SIDEWAYS_LR, true, false, {0, 1, 2, 3, 3, 3, 2, 1, 2, 1, 2, 1}},
  };
  GMARK_CSS_Property_Id clear = Id("clear");
  for (int i = 0; i < 12; i++) {
    Page p("<div id=c></div>", std::string("#c{clear:") + values[i] + "}");
    Style s(p, "#c");
    for (const auto & row : rows) {
      GMARK_CSS_Flow flow = FlowOf(row.mode, row.rtl, row.upright);
      unsigned set = 9;
      ASSERT_TRUE(glay__clear_sides(gmark_css_computed_root(s.s, clear), &flow, &set)) << values[i];
      EXPECT_EQ(set, row.sides[i]) << values[i] << ", mode " << row.mode << " rtl " << row.rtl;
    }
  }
  Page p("<div id=c></div>", "#c{float:left}"); // no value of `clear`
  Style s(p, "#c");
  GMARK_CSS_Flow flow = FlowOf(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, false);
  unsigned set = 9;
  EXPECT_FALSE(glay__clear_sides(gmark_css_computed_root(s.s, Id("display")), &flow, &set));
  EXPECT_EQ(set, 9u);
}

// A right-to-left block in a left-to-right formatting context: its floats and those round it are in one space.
TEST(Float, ABlockOfTheOtherDirectionSharesTheSpace) {
  GMARK_CSS_Flow rtl = FlowOf(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, true);
  Floats f; // the context: 100 wide, left to right
  EXPECT_EQ(f.put(kStart, 25, 50), At(0, 0));
  // Inside, a block over [10, 90) whose content box is 5 in from its (right) start edge and 15 from its end.
  GLAY_LogicalOffset at{};
  at.inline_offset = Units(10);
  at.block_offset = Units(20);
  GLAY_ContextFrame frame = glay__context_frame(&rtl, at, Units(80));
  GLAY_LogicalRect content = glay__context_from_box(&frame, Logical(5, 3, 60, 40), nullptr);
  EXPECT_EQ(Raw(content.offset.inline_offset), 25);
  EXPECT_EQ(Raw(content.offset.block_offset), 23);
  f.from = 25;
  f.to = 85;
  Page p("<div id=s></div>", "#s{float:inline-start}");
  Style s(p, "#s");
  GLAY_ExclusionSide side = kStart;
  ASSERT_TRUE(glay__float_side(gmark_css_computed_root(s.s, Id("float")), &rtl, &side));
  EXPECT_EQ(side, kEnd);
  GLAY_Exclusion e = f.at(side, 10, 10, 23);
  EXPECT_EQ(Raw(e.rect.offset.inline_offset), 75);
  f.add(e);
  GLAY_LogicalRect own = glay__context_to_box(&frame, e.rect, nullptr); // back in the block: at its content's start
  EXPECT_EQ(Raw(own.offset.inline_offset), 5);
  EXPECT_EQ(Raw(own.offset.block_offset), 3);
  // What follows in the context, left to right again, finds it on its right.
  f.from = 0;
  f.to = 100;
  EXPECT_EQ(f.put(kEnd, 20, 10, 23), At(55, 23));
}

// Blocks in blocks, each with a direction of its own: a rectangle of the innermost one is at the same place on the page
// through the context's coordinates as through each block's in turn.
TEST(Float, FramesComposeThroughNestedDirections) {
  std::mt19937 g(7);
  auto in = [&g](int64_t lo, int64_t hi) {
    return std::uniform_int_distribution<int64_t>(lo, hi)(g);
  };
  for (int round = 0; round < 2000; round++) {
    GMARK_CSS_Writing_Mode mode = kModes[in(0, 4)];
    int64_t w = 1000, h = 700;
    GMARK_CSS_Flow flow = FlowOf(mode, in(0, 1), in(0, 1)), context = FlowOf(mode, false);
    GLAY_ContextFrame frame = glay__context_frame(&flow, GLAY_LogicalOffset{}, Units(w));
    int64_t x = 0, y = 0;
    for (int64_t depth = in(1, 6);; depth--) {
      GLAY_LogicalRect r = Logical(in(-50, 50), in(-50, 50), in(0, 1100), in(0, 800));
      GLAY_PhysicalRect here = Physical(flow, w, h, r);
      GLAY_LogicalRect there = glay__context_from_box(&frame, r, nullptr);
      GLAY_LogicalRect back = glay__context_to_box(&frame, there, nullptr);
      ASSERT_EQ(Raw(back.offset.inline_offset), Raw(r.offset.inline_offset));
      ASSERT_EQ(Raw(back.offset.block_offset), Raw(r.offset.block_offset));
      GLAY_PhysicalRect page = Physical(context, 1000, 700, there);
      x += Raw(here.x);
      y += Raw(here.y);
      ASSERT_EQ(Raw(page.x), x) << "round " << round << ", mode " << mode;
      ASSERT_EQ(Raw(page.y), y) << "round " << round << ", mode " << mode;
      if (depth == 0) {
        break;
      }
      w = Raw(r.size.inline_size);
      h = Raw(r.size.block_size);
      flow = FlowOf(mode, in(0, 1), in(0, 1));
      frame = glay__context_frame(&flow, there.offset, r.size.inline_size);
    }
  }
}

// ---- sizes ----

// 10.3.5: min(max(preferred minimum width, available width), preferred width), the available width being the containing
// block's (200px) less the margins, borders and padding; `auto` margins are 0.
TEST(Float, ShrinkToFit) {
  struct {
    const char * css;
    double min, max;      // the content's, as border boxes
    double border_box;
    double start, end;    // the inline margins
  } const cases[] = {
      {"", 50, 120, 120, 0, 0},                                       // the preferred width fits
      {"", 50, 300, 200, 0, 0},                                       // held to the available width
      {"", 250, 300, 250, 0, 0},                                      // and not below the preferred minimum
      {"margin:0 10px 0 30px", 50, 300, 160, 30, 10},                 // less the margins
      {"margin:0 -10px 0 -30px", 50, 300, 240, -30, -10},             // negative ones give it more
      {"margin:0 auto", 50, 300, 200, 0, 0},                          // `auto` is 0
      {"margin:0 10%;padding:0 5px;border:solid 1px", 62, 312, 160, 20, 20}, // the border box takes what the margins leave
      {"width:80px", 50, 300, 80, 0, 0},
      {"width:25%;padding:0 5px", 50, 300, 60, 0, 0},                 // a percentage of the containing block
      {"max-width:90px", 50, 300, 90, 0, 0},
      {"min-width:220px", 50, 100, 220, 0, 0},
  };
  GMARK_CSS_Flow flow{};
  flow.writing_mode = GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
  flow.direction = GMARK_CSS_DIRECTION_LTR;
  flow.text_orientation = GMARK_CSS_TEXT_ORIENTATION_MIXED;
  for (const auto & c : cases) {
    SCOPED_TRACE(c.css);
    Page p("<div id=f></div>", std::string("#f{float:left;") + c.css + "}");
    Style s(p, "#f");
    GLAY_Intrinsic sizes;
    sizes.min_content = U(c.min);
    sizes.max_content = U(c.max);
    GLAY_Size none{};
    GLAY_Unit used{};
    bool needs = false, clamped = false;
    ASSERT_EQ(glay__float_inline_size(&Props(), nullptr, s.s, &flow, U(200), &none, &none, &sizes, &used, &needs, &clamped, nullptr),
        GLAY_OK);
    EXPECT_FALSE(needs);
    EXPECT_FALSE(clamped);
    EXPECT_EQ(Raw(used), px(c.border_box));
    GLAY_Edges margins;
    ASSERT_EQ(glay__float_margins(&Props(), nullptr, s.s, &flow, U(200), &margins, &clamped, nullptr), GLAY_OK);
    EXPECT_EQ(Raw(margins.inline_start), px(c.start));
    EXPECT_EQ(Raw(margins.inline_end), px(c.end));
  }
  // Without the content's sizes an automatic width asks for them, and a given one does not.
  Page p("<div id=a></div><div id=w></div>", "div{float:left} #w{width:10px}");
  Style a(p, "#a"), w(p, "#w");
  GLAY_Size none{};
  GLAY_Unit used{};
  bool needs = false, clamped = false;
  ASSERT_EQ(glay__float_inline_size(&Props(), nullptr, a.s, &flow, U(200), &none, &none, nullptr, &used, &needs, &clamped, nullptr),
      GLAY_OK);
  EXPECT_TRUE(needs);
  ASSERT_EQ(glay__float_inline_size(&Props(), nullptr, w.s, &flow, U(200), &none, &none, nullptr, &used, &needs, &clamped, nullptr),
      GLAY_OK);
  EXPECT_FALSE(needs);
  EXPECT_EQ(Raw(used), px(10));
}

TEST(Float, TheMarginBoxGoesRoundTheBorderBox) {
  GLAY_Edges m;
  m.inline_start = Units(3);
  m.inline_end = Units(-20);
  m.block_start = Units(-4);
  m.block_end = Units(9);
  GLAY_LogicalSize s;
  s.inline_size = Units(10);
  s.block_size = Units(30);
  bool clamped = false;
  s = glay__float_margin_box(s, &m, &clamped);
  EXPECT_EQ(Raw(s.inline_size), -7);
  EXPECT_EQ(Raw(s.block_size), 35);
  GLAY_LogicalOffset o;
  o.inline_offset = Units(100);
  o.block_offset = Units(200);
  o = glay__float_border_offset(o, &m, &clamped);
  EXPECT_EQ(Raw(o.inline_offset), 103);
  EXPECT_EQ(Raw(o.block_offset), 196);
  EXPECT_FALSE(clamped);
  s.inline_size = glay_unit_max();
  m.inline_end = glay_unit_max();
  EXPECT_EQ(Raw(glay__float_margin_box(s, &m, &clamped).inline_size), kMax);
  EXPECT_TRUE(clamped);
}

// ---- growth ----

struct Counted {
  size_t bytes = 0;
  GLAY_Allocator a;
  Counted() : a{this, m, z, r, f} {
  }
  static void * m(void * c, size_t n) {
    static_cast<Counted *>(c)->bytes += n;
    return std::malloc(n);
  }
  static void * z(void * c, size_t n, size_t size) {
    static_cast<Counted *>(c)->bytes += n * size;
    return std::calloc(n, size);
  }
  static void * r(void *, void * p, size_t n) {
    return std::realloc(p, n);
  }
  static void f(void *, void * p) {
    std::free(p);
  }
};

using Shape = std::function<void(Floats &, int)>;

// The work of placing n floats grows as n log n: the nodes looked at and the bytes asked for, which is also the most that
// keeping every space on the way could hold. Four times the floats may cost 4 (log 4n / log n) times as much, 4.7 here.
void Grows(const char * name, const Shape & shape) {
  double visits[3], bytes[3];
  const int n[3] = {4096, 16384, 65536};
  for (int k = 0; k < 3; k++) {
    Counted heap;
    Floats f(&heap.a);
    shape(f, n[k]);
    visits[k] = static_cast<double>(f.visits) / n[k];
    bytes[k] = static_cast<double>(heap.bytes) / n[k];
    testing::Test::RecordProperty(std::string(name) + "_visits_" + std::to_string(n[k]), std::to_string(visits[k]));
    testing::Test::RecordProperty(std::string(name) + "_bytes_" + std::to_string(n[k]), std::to_string(bytes[k]));
  }
  for (int k = 0; k < 3; k++) {
    EXPECT_LT(visits[k], 6 * std::log2(n[k])) << name << ", " << n[k] << " floats: nodes looked at for each";
    EXPECT_LT(bytes[k], 200 * std::log2(n[k])) << name << ", " << n[k] << " floats: bytes for each";
  }
  for (int k = 1; k < 3; k++) {
    EXPECT_LT(visits[k], visits[k - 1] * 1.3 + 2) << name << ", " << n[k] << " floats";
    EXPECT_LT(bytes[k], bytes[k - 1] * 1.3) << name << ", " << n[k] << " floats";
  }
}

// Each float a step lower than the one before, side by side; then as many that each have to go down one step.
TEST(FloatGrowth, Staircase) {
  Grows("staircase", [](Floats & f, int n) {
    int half = n / 2;
    f.to = half;
    for (int i = 0; i < half; i++) {
      ASSERT_EQ(f.put(kStart, 1, 2 * (half - i)), At(i, 0));
    }
    for (int i = 0; i < half; i++) {
      ASSERT_EQ(f.put(kEnd, i + 1, 1), At(half - i - 1, 2 * (i + 1)));
    }
  });
}

TEST(FloatGrowth, OneTallFloatBesideManyShortOnes) {
  Grows("one_tall", [](Floats & f, int n) {
    f.put(kStart, 10, 4 * n);
    for (int i = 1; i < n; i++) {
      ASSERT_EQ(f.put(kStart, 90, 3), At(10, 3 * (i - 1)));
    }
  });
}

TEST(FloatGrowth, AlternatingSides) {
  Grows("alternating", [](Floats & f, int n) {
    for (int i = 0; i < n; i++) {
      f.put(i % 2 ? kEnd : kStart, 30 + i % 40, 5 + i % 11);
    }
  });
}

TEST(FloatGrowth, AllEqual) {
  Grows("equal", [](Floats & f, int n) {
    for (int i = 0; i < n; i++) {
      ASSERT_EQ(f.put(kStart, 10, 10), At(i % 10 * 10, i / 10 * 10));
    }
  });
}

TEST(FloatGrowth, AllOnOneLine) {
  Grows("one_line", [](Floats & f, int n) {
    f.to = n;
    for (int i = 0; i < n; i++) {
      ASSERT_EQ(f.put(kStart, 1, 10), At(i, 0));
    }
  });
}

// A narrow float that goes on for ever between each two wide ones that end at once: any stretch of the list has both one
// that reaches down to the next float and one that is wider than those that do.
TEST(FloatGrowth, LongAndShortInterleaved) {
  Grows("interleaved", [](Floats & f, int n) {
    f.to = 2 * n;
    for (int i = 0; i < n / 2; i++) {
      ASSERT_EQ(f.put(kStart, 1, 4 * n), At(i, i));
      ASSERT_EQ(f.put(kStart, 2 * n - i - 1, 1), At(i + 1, i));
    }
  });
}

// Blocks after a negative margin come back to the top, however many floats there are by then, and each asks what room it has.
TEST(FloatGrowth, EachAsksForTheRoomAtTheTopAgain) {
  Grows("from_the_top", [](Floats & f, int n) {
    for (int i = 0; i < n; i++) {
      ASSERT_EQ(f.put(i % 2 ? kEnd : kStart, 10, 7, 0, 3), At(i % 2 ? 90 : 0, 7 * i));
      GLAY_ExclusionRoom room;
      glay__exclusions_room(f.s, Units(0), Units(7), &room, &f.visits);
      ASSERT_EQ(Raw(room.start), 10);
    }
  });
}

TEST(FloatGrowth, EachClearsTheLast) {
  Grows("clearing", [](Floats & f, int n) {
    for (int i = 0; i < n; i++) {
      ASSERT_EQ(f.put(i % 2 ? kEnd : kStart, 10, 7, 0, 3), At(i % 2 ? 90 : 0, 7 * i));
    }
  });
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
