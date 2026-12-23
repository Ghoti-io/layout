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

// The graph of named flows (region_graph.h): cycles and the order of layout, against a search that asks every pair.

#include "../../src/flow/region_graph.h"
#include "../test_helpers.h"

#include <algorithm>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr size_t kDocument = GLAY_NO_FLOW;

struct Answer {
  std::vector<bool> region, shown;
  std::vector<size_t> order;
};

Answer graph(std::vector<GLAY_RegionCandidate> c, size_t flows) {
  Answer a;
  a.order.resize(flows);
  std::vector<char> shown(flows ? flows : 1); // std::vector<bool> has no array of bool
  static_assert(sizeof(bool) == sizeof(char));
  GLAY_Error error;
  EXPECT_EQ(glay__region_graph(glay_allocator_default(), c.data(), c.size(), flows, a.order.data(), reinterpret_cast<bool *>(shown.data()),
                &error),
      GLAY_OK);
  for (const GLAY_RegionCandidate & x : c) {
    a.region.push_back(x.region);
  }
  a.shown.assign(shown.begin(), shown.begin() + static_cast<ptrdiff_t>(flows));
  return a;
}

using Bools = std::vector<bool>;
using Order = std::vector<size_t>;

// `flow-into: x; flow-from: x` on one element.
TEST(RegionGraph, AnElementInTheFlowItNamesIsNoRegion) {
  const Answer a = graph({{0, 0, GLAY_NO_FLOW, false}}, 1);
  EXPECT_EQ(a.region, Bools({false}));
  EXPECT_EQ(a.shown, Bools({false}));
}

// With another region in the document the flow is shown there, the element in it as the block it is.
TEST(RegionGraph, ACycleTakesOnlyTheElementsInIt) {
  const Answer a = graph({{0, 0, GLAY_NO_FLOW, false}, {kDocument, 0, GLAY_NO_FLOW, false}}, 1);
  EXPECT_EQ(a.region, Bools({false, true}));
  EXPECT_EQ(a.shown, Bools({true}));
}

// 0 has a region of 1, 1 one of 2 and 2 one of 0; 2 also has one of 3, which is in no cycle.
TEST(RegionGraph, ACycleOfThreeFlows) {
  const Answer a = graph({{0, 1, GLAY_NO_FLOW, false}, {1, 2, GLAY_NO_FLOW, false}, {2, 0, GLAY_NO_FLOW, false}, {2, 3, GLAY_NO_FLOW, false}, {kDocument, 2, GLAY_NO_FLOW, false}}, 4);
  EXPECT_EQ(a.region, Bools({false, false, false, true, true}));
  EXPECT_EQ(a.shown, Bools({false, false, true, true}));
}

// 2 holds a region of 1 and 1 one of 0. Nothing shows 3, which has a region of 4, nor 4.
TEST(RegionGraph, AFlowComesBeforeThoseWithRegionsInIt) {
  const Answer a = graph({{1, 0, GLAY_NO_FLOW, false}, {2, 1, GLAY_NO_FLOW, false}, {kDocument, 2, GLAY_NO_FLOW, false}, {3, 4, GLAY_NO_FLOW, false}}, 5);
  EXPECT_EQ(a.region, Bools({true, true, true, true}));
  EXPECT_EQ(a.shown, Bools({true, true, true, false, false}));
  Order known;
  std::copy_if(a.order.begin(), a.order.end(), std::back_inserter(known), [](size_t f) { return f < 3; });
  EXPECT_EQ(known, Order({2, 1, 0}));
}

// What a region has for children makes no boxes, so a region there is none, and neither is one in that; what a cycle has undone hides nothing.
TEST(RegionGraph, NoRegionAmongTheChildrenOfOne) {
  Answer a = graph({{kDocument, 0, GLAY_NO_FLOW, false}, {kDocument, 1, 0, false}, {kDocument, 2, 1, false}}, 3);
  EXPECT_EQ(a.region, Bools({true, false, false}));
  EXPECT_EQ(a.shown, Bools({true, false, false}));
  a = graph({{0, 0, GLAY_NO_FLOW, false}, {0, 1, 0, false}, {kDocument, 0, GLAY_NO_FLOW, false}}, 2);
  EXPECT_EQ(a.region, Bools({false, true, true}));
  EXPECT_EQ(a.shown, Bools({true, true}));
}

TEST(RegionGraph, NothingAtAll) {
  EXPECT_TRUE(graph({}, 0).order.empty());
  EXPECT_EQ(graph({}, 2).shown, Bools({false, false}));
}

// A hundred thousand flows, each with a region of the next: as a chain, and closed to a ring. A recursion would not come back.
TEST(RegionGraph, AsDeepAsItIsLong) {
  const size_t n = 100000;
  std::vector<GLAY_RegionCandidate> c = {{kDocument, 0, GLAY_NO_FLOW, false}};
  for (size_t i = 0; i + 1 < n; i++) {
    c.push_back({i, i + 1, GLAY_NO_FLOW, false});
  }
  Answer a = graph(c, n);
  EXPECT_TRUE(std::is_sorted(a.order.begin(), a.order.end()));
  EXPECT_EQ(std::count(a.shown.begin(), a.shown.end(), true), static_cast<ptrdiff_t>(n));
  c.push_back({n - 1, 0, GLAY_NO_FLOW, false});
  a = graph(c, n);
  EXPECT_EQ(std::count(a.region.begin(), a.region.end(), true), 1);
  EXPECT_EQ(std::count(a.shown.begin(), a.shown.end(), true), 1);
}

TEST(RegionGraph, RandomGraphsAgainstEveryPair) {
  std::mt19937 rng(20261222);
  size_t cyclic = 0, kept = 0, hidden = 0;
  for (int round = 0; round < 4000; round++) {
    const size_t flows = 1 + rng() % 7, count = rng() % 12;
    std::vector<GLAY_RegionCandidate> c;
    for (size_t i = 0; i < count; i++) {
      const size_t in = rng() % (flows + 1);
      c.push_back({in == flows ? kDocument : in, rng() % flows, GLAY_NO_FLOW, false});
    }
    std::vector<Bools> reach(flows, Bools(flows, false)); // by one edge or more
    for (const auto & x : c) {
      if (x.in != kDocument) {
        reach[x.in][x.from] = true;
      }
    }
    for (size_t k = 0; k < flows; k++) {
      for (size_t i = 0; i < flows; i++) {
        for (size_t j = 0; j < flows; j++) {
          reach[i][j] = reach[i][j] || (reach[i][k] && reach[k][j]);
        }
      }
    }
    Bools region, shown(flows, false);
    for (const auto & x : c) {
      region.push_back(x.in == kDocument || (x.in != x.from && !reach[x.from][x.in]));
    }
    for (size_t pass = 0; pass <= flows; pass++) {
      for (size_t i = 0; i < count; i++) {
        if (region[i] && (c[i].in == kDocument || shown[c[i].in])) {
          shown[c[i].from] = true;
        }
      }
    }
    const Answer a = graph(c, flows);
    ASSERT_EQ(a.region, region) << round;
    ASSERT_EQ(a.shown, shown) << round;
    std::vector<size_t> at(flows, flows);
    for (size_t k = 0; k < flows; k++) {
      ASSERT_LT(a.order[k], flows);
      at[a.order[k]] = k;
    }
    for (size_t f = 0; f < flows; f++) {
      ASSERT_LT(at[f], flows) << round;
    }
    for (size_t i = 0; i < count; i++) {
      if (c[i].in != kDocument) {
        cyclic += !region[i];
        kept += region[i];
        if (region[i]) {
          ASSERT_LT(at[c[i].in], at[c[i].from]) << round;
        }
      }
    }
    hidden += static_cast<size_t>(std::count(shown.begin(), shown.end(), false));
  }
  EXPECT_GT(cyclic, 1000u);
  EXPECT_GT(kept, 1000u);
  EXPECT_GT(hidden, 1000u);
}

TEST(RegionGraph, NoMemory) {
  GLAY_Allocator none = *glay_allocator_default();
  none.calloc_fn = [](void *, size_t, size_t) -> void * { return nullptr; };
  GLAY_RegionCandidate c = {0, 0, GLAY_NO_FLOW, true};
  size_t order = 0;
  bool shown = false;
  GLAY_Error error;
  EXPECT_EQ(glay__region_graph(&none, &c, 1, 1, &order, &shown, &error), GLAY_ERR_OOM);
  EXPECT_EQ(error.result, GLAY_ERR_OOM);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
