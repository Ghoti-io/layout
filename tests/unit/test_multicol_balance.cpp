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

// How high balanced columns are (multicol_balance.h): the search alone, with pieces whose columns are filled here, against every height there
// is. What the columns of a page look like is in test_multicol.cpp and in the corpus.

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

#include "../../src/flow/multicol_balance.h"

namespace {

struct Piece {
  int64_t tall;
  bool whole;  // no break divides it
  bool forced; // a break is forced after it
};

struct Filled {
  uint64_t columns; // as many as were filled, at most one more than there are
  GLAY_BalanceLack lack;
};

// Fill columns of `height`, one after another.
Filled fill(const std::vector<Piece> & pieces, uint64_t columns, int64_t height) {
  Filled out{1, {0, false, 0, false}};
  int64_t at = 0;
  auto lacks = [&](int64_t more) {
    if (out.columns <= columns && (!out.lack.shortage || more < out.lack.shortage)) {
      out.lack.shortage = more;
    }
  };
  for (const Piece & p : pieces) {
    int64_t left = p.tall;
    out.lack.tallest = p.whole && p.tall > out.lack.tallest ? p.tall : out.lack.tallest;
    if (p.whole && at && at + left > height) {
      lacks(at + left - height);
      out.columns++;
      at = 0;
    }
    while (!p.whole && at + left > height) {
      lacks(at + left - height);
      out.lack.anywhere = out.lack.anywhere || out.columns <= columns;
      left -= height - at;
      out.columns++;
      at = 0;
    }
    at += left;
    if (p.forced) {
      out.columns++;
      at = 0;
    }
  }
  return out;
}

struct Found {
  int64_t height;
  int tries;
};

Found search(const std::vector<Piece> & pieces, uint64_t columns, bool told = true) {
  std::vector<int64_t> reach{0};
  int64_t unbreakable = 0;
  for (const Piece & p : pieces) {
    reach.back() += p.tall;
    if (p.forced) {
      reach.push_back(0);
    }
    unbreakable = told && p.whole && p.tall > unbreakable ? p.tall : unbreakable;
  }
  GLAY_Balance b;
  Found out{0, 0};
  bool known = !glay__balance_begin(&b, reach.data(), reach.size(), columns, unbreakable);
  while (!known && out.tries < 1000) {
    const Filled f = fill(pieces, columns, b.height);
    out.tries++;
    known = f.columns <= columns && f.lack.tallest <= b.height ? glay__balance_fits(&b, INT64_MAX) : glay__balance_fails(&b, &f.lack);
  }
  out.height = b.height;
  return out;
}

TEST(Multicol_balance, IsTheLeastHeightThatDoes) {
  std::mt19937 random(20261223);
  int searched = 0, grown = 0;
  for (int n = 0; n < 20000; n++) {
    std::vector<Piece> pieces;
    const uint64_t columns = 1 + random() % 6;
    const int count = 1 + static_cast<int>(random() % 9), kind = static_cast<int>(random() % 3);
    for (int i = 0; i < count; i++) {
      pieces.push_back({1 + static_cast<int64_t>(random() % 90), kind == 0 || (kind == 1 && random() % 2), i + 1 < count && random() % 8 == 0});
    }
    uint64_t groups = 1;
    int64_t least = 0;
    for (const Piece & p : pieces) {
      groups += p.forced;
      least = p.whole && p.tall > least ? p.tall : least;
    }
    const Found f = search(pieces, columns);
    int64_t want = least > 0 ? least : 1;
    if (groups > columns) {
      // No height leaves nothing over: the pieces between forced breaks are each in one column.
      while (fill(pieces, UINT64_MAX, want).columns > groups) {
        want++;
      }
    }
    else {
      while (fill(pieces, columns, want).columns > columns) {
        want++;
      }
      searched++;
    }
    grown += f.tries > 1;
    ASSERT_EQ(f.height, want) << n;
    ASSERT_LE(f.tries, 32) << n;
    if (groups < columns) { // the tallest is known only once the columns are laid out
      ASSERT_EQ(search(pieces, columns, false).height, want) << n;
    }
  }
  EXPECT_GT(searched, 10000);
  EXPECT_GT(grown, 2500);
}

// Columns that each lack a little more than those before: the least that is lacking says next to nothing.
TEST(Multicol_balance, SmallStepsAreBounded) {
  for (const int count : {100, 1000, 10000}) {
    std::vector<Piece> pieces;
    for (int i = 0; i < count; i++) {
      pieces.push_back({1000000 + i * 64, true, false});
    }
    const Found f = search(pieces, static_cast<uint64_t>(count) / 3);
    EXPECT_LE(fill(pieces, static_cast<uint64_t>(count) / 3, f.height).columns, static_cast<uint64_t>(count) / 3);
    EXPECT_GT(fill(pieces, static_cast<uint64_t>(count) / 3, f.height - 1).columns, static_cast<uint64_t>(count) / 3);
    EXPECT_LE(f.tries, 16 + 40);
  }
}

TEST(Multicol_balance, TheEdges) {
  GLAY_Balance b;
  const int64_t none = 0, one = 100, most = INT64_C(1) << 31;
  EXPECT_FALSE(glay__balance_begin(&b, &none, 1, 3, 0));
  EXPECT_EQ(b.height, 0);
  EXPECT_FALSE(glay__balance_begin(&b, &one, 1, 1, 0)); // one column has it all
  EXPECT_EQ(b.height, 100);
  EXPECT_TRUE(glay__balance_begin(&b, &one, 1, 3, 0)); // a third, and what is left of the division
  EXPECT_EQ(b.height, 34);
  EXPECT_TRUE(glay__balance_begin(&b, &one, 1, UINT64_MAX, 0));
  EXPECT_EQ(b.height, 1);
  EXPECT_TRUE(glay__balance_begin(&b, &one, 1, 3, 70)); // what no break divides
  EXPECT_EQ(b.height, 70);
  EXPECT_TRUE(glay__balance_begin(&b, &most, 1, 2, 0));
  EXPECT_EQ(b.height, most / 2);
  // Nothing says what is lacking: as high as can help, and that for good once it did not do either.
  const GLAY_BalanceLack nothing = {0, false, 0, false};
  EXPECT_FALSE(glay__balance_fails(&b, &nothing));
  EXPECT_EQ(b.height, most);
  EXPECT_TRUE(glay__balance_fails(&b, &nothing));
  EXPECT_EQ(b.height, most);
  // A break that something avoids: up by what is lacking though a box is cut anywhere, and the first height that does is it.
  const int64_t all = 150;
  EXPECT_TRUE(glay__balance_begin(&b, &all, 1, 2, 0));
  const GLAY_BalanceLack avoided = {25, true, 0, true}, cut = {25, true, 0, false};
  EXPECT_FALSE(glay__balance_fails(&b, &avoided));
  EXPECT_EQ(b.height, 100);
  EXPECT_TRUE(glay__balance_fits(&b, INT64_MAX));
  EXPECT_TRUE(glay__balance_begin(&b, &all, 1, 2, 0));
  EXPECT_FALSE(glay__balance_fails(&b, &avoided));
  EXPECT_FALSE(glay__balance_fails(&b, &cut));
  EXPECT_EQ(b.height, 125);
  EXPECT_TRUE(glay__balance_fits(&b, INT64_MAX));
  EXPECT_TRUE(glay__balance_begin(&b, &all, 1, 2, 0));
  EXPECT_FALSE(glay__balance_fails(&b, &cut));
  EXPECT_FALSE(glay__balance_fits(&b, INT64_MAX)); // else what is between is tried
  // Of forced breaks each has its columns: 20 and 90 in three are 45.
  const int64_t two[] = {20, 90};
  // Where breaks take something off, the first height is no floor: the least that may do is next, and what it lacks says how much more.
  const int64_t lines = 220;
  const GLAY_BalanceLack lack = {.shortage = 20, .anywhere = false, .tallest = 40, .avoided = false};
  EXPECT_TRUE(glay__balance_begin(&b, &lines, 1, 3, 40));
  EXPECT_EQ(b.height, 74);
  EXPECT_FALSE(glay__balance_fits(&b, 40));
  EXPECT_EQ(b.height, 40);
  EXPECT_FALSE(glay__balance_fails(&b, &lack));
  EXPECT_EQ(b.height, 60);
  EXPECT_TRUE(glay__balance_fits(&b, 40));
  EXPECT_TRUE(glay__balance_begin(&b, two, 2, 3, 0));
  EXPECT_EQ(b.height, 45);
  EXPECT_FALSE(glay__balance_begin(&b, two, 2, 2, 0));
  EXPECT_EQ(b.height, 90);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
