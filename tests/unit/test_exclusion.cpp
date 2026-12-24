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

// The exclusion space (exclusion.h) against a plain list searched in full: the room beside the floats, where a box fits,
// what a band meets and the order, over random spaces that branch from shared beginnings; equality and hashes; an
// allocation that fails; and what an addition costs.

#include <gtest/gtest.h>

#include "../../src/flow/exclusion.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

namespace {

constexpr int64_t kMax = GLAY_UNIT_MAX_RAW;

GLAY_Unit R(int64_t raw) {
  return glay_unit_from_raw(raw, nullptr);
}
int64_t Raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}
int64_t Held(int64_t v) {
  return std::clamp(v, -kMax, kMax);
}

GLAY_Exclusion Ex(int64_t inline_offset, int64_t block_offset, int64_t inline_size, int64_t block_size, GLAY_ExclusionSide side) {
  GLAY_Exclusion e{};
  e.rect.offset.inline_offset = R(inline_offset);
  e.rect.offset.block_offset = R(block_offset);
  e.rect.size.inline_size = R(inline_size);
  e.rect.size.block_size = R(block_size);
  e.side = side;
  return e;
}
constexpr GLAY_ExclusionSide kStart = GLAY_EXCLUSION_INLINE_START, kEnd = GLAY_EXCLUSION_INLINE_END;

// What a tree allocates, and a way to have one allocation fail.
struct Heap {
  long calls = 0, live = 0, fail_at = -1;
  size_t bytes = 0; // asked for in all
  GLAY_Allocator a;
  Heap() : a{this, m, z, r, f} {
  }
  static void * m(void * c, size_t n) {
    Heap * h = static_cast<Heap *>(c);
    if (h->calls++ == h->fail_at) {
      return nullptr;
    }
    h->live++;
    h->bytes += n;
    return std::malloc(n);
  }
  static void * z(void * c, size_t n, size_t size) {
    void * p = m(c, n * size);
    return p ? std::memset(p, 0, n * size) : nullptr;
  }
  static void * r(void *, void *, size_t) {
    ADD_FAILURE() << "an exclusion space reallocates nothing";
    return nullptr;
  }
  static void f(void * c, void * p) {
    static_cast<Heap *>(c)->live -= p != nullptr;
    std::free(p);
  }
};

struct Space {
  GLAY_ExclusionSpace * s = nullptr;
  Space() = default;
  Space(const Space & o) : s(glay_exclusions_ref(o.s)) {
  }
  Space(Space && o) noexcept : s(o.s) {
    o.s = nullptr;
  }
  Space & operator=(Space o) {
    std::swap(s, o.s);
    return *this;
  }
  ~Space() {
    glay_exclusions_unref(s);
  }
  Space plus(const GLAY_Exclusion & e, const GLAY_Allocator * a = nullptr) const {
    Space n;
    EXPECT_EQ(glay__exclusions_add(a, s, &e, &n.s, nullptr), GLAY_OK);
    return n;
  }
};

using List = std::vector<GLAY_Exclusion>;

// ---- the model: every question answered from the whole list, in 64-bit integers ----

int64_t Top(const GLAY_Exclusion & e) {
  return Raw(e.rect.offset.block_offset);
}
int64_t Bottom(const GLAY_Exclusion & e) {
  return Held(Top(e) + Raw(e.rect.size.block_size));
}
// The edge that faces the room.
int64_t Edge(const GLAY_Exclusion & e) {
  int64_t at = Raw(e.rect.offset.inline_offset);
  return e.side == kStart ? Held(at + Raw(e.rect.size.inline_size)) : at;
}
bool Beside(const GLAY_Exclusion & e, int64_t top, int64_t block_size) {
  int64_t end = Held(top + std::max<int64_t>(block_size, 1));
  return Raw(e.rect.size.inline_size) > 0 && Top(e) < Bottom(e) && Top(e) < end && Bottom(e) > top;
}

struct Rooms {
  int64_t start = -kMax, end = kMax;
  bool operator==(const Rooms & o) const {
    return start == o.start && end == o.end;
  }
};

Rooms ModelRoom(const List & l, int64_t top, int64_t block_size) {
  Rooms r;
  for (const GLAY_Exclusion & e : l) {
    if (Beside(e, top, block_size)) {
      (e.side == kStart ? r.start : r.end) = e.side == kStart ? std::max(r.start, Edge(e)) : std::min(r.end, Edge(e));
    }
  }
  return r;
}

struct Fit {
  GLAY_ExclusionSide side;
  int64_t top, from, to, inline_size, block_size;
};

bool ModelFits(const List & l, const Fit & f, int64_t top) {
  Rooms r = ModelRoom(l, top, f.block_size);
  int64_t start, end;
  if (f.side == kStart) {
    start = std::max(f.from, r.start);
    end = start + f.inline_size;
    if (start != f.from && end > f.to) {
      return false;
    }
    return r.end == kMax || end <= r.end;
  }
  end = std::min(f.to, r.end);
  start = end - f.inline_size;
  if (end != f.to && start < f.from) {
    return false;
  }
  return r.start == -kMax || start >= r.start;
}

// A box gets more room only where a float ends.
int64_t ModelFit(const List & l, const Fit & f) {
  std::vector<int64_t> tops{f.top};
  for (const GLAY_Exclusion & e : l) {
    if (Bottom(e) > f.top) {
      tops.push_back(Bottom(e));
    }
  }
  std::sort(tops.begin(), tops.end());
  for (int64_t t : tops) {
    if (ModelFits(l, f, t)) {
      return t;
    }
  }
  ADD_FAILURE() << "below every float a box fits";
  return 0;
}

Rooms RoomOf(const Space & s, int64_t top, int64_t block_size, GLAY_ExclusionRoom * all = nullptr) {
  GLAY_ExclusionRoom r;
  glay__exclusions_room(s.s, R(top), R(block_size), &r, nullptr);
  if (all) {
    *all = r;
  }
  Rooms out;
  out.start = Raw(r.start);
  out.end = Raw(r.end);
  return out;
}

int64_t FitOf(const Space & s, const Fit & f, size_t * visits = nullptr) {
  GLAY_ExclusionFit q;
  q.side = f.side;
  q.top = R(f.top);
  q.inline_start = R(f.from);
  q.inline_end = R(f.to);
  q.size.inline_size = R(f.inline_size);
  q.size.block_size = R(f.block_size);
  return Raw(glay__exclusions_fit(s.s, &q, visits));
}

// Random numbers of one kind: small ones, which meet often, or ones at the ends of the range, which saturate.
struct Dice {
  std::mt19937 g;
  bool wide;
  Dice(unsigned seed, bool w) : g(seed), wide(w) {
  }
  int64_t in(int64_t lo, int64_t hi) {
    return std::uniform_int_distribution<int64_t>(lo, hi)(g);
  }
  int64_t offset() {
    if (!wide) {
      return in(-10, 60);
    }
    switch (in(0, 4)) {
    case 0: return kMax - in(0, 20);
    case 1: return -kMax + in(0, 20);
    case 2: return in(-kMax, kMax);
    default: return in(-10, 60);
    }
  }
  int64_t size(bool negative) {
    int64_t k = in(0, 9);
    if (k == 0) {
      return 0;
    }
    if (k == 1 && negative) {
      return -in(1, 15);
    }
    return wide && k < 5 ? kMax - in(0, 100) : in(1, 25);
  }
  GLAY_Exclusion exclusion(bool negative) {
    int64_t i = offset(), b = offset(), is = size(negative), bs = size(negative);
    return Ex(i, b, is, bs, in(0, 1) ? kStart : kEnd);
  }
};

void Compare(const Space & s, const List & l, Dice & d, int questions) {
  ASSERT_EQ(glay_exclusions_count(s.s), l.size());
  int64_t last = -kMax, bottom[2] = {-kMax, -kMax};
  for (size_t i = 0; i < l.size(); i++) {
    const GLAY_Exclusion * e = glay_exclusions_at(s.s, i);
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(e->side, l[i].side);
    ASSERT_EQ(Top(*e), Top(l[i]));
    ASSERT_EQ(Bottom(*e), Bottom(l[i]));
    ASSERT_EQ(Edge(*e), Edge(l[i]));
    last = std::max(last, Top(l[i]));
    bottom[l[i].side] = std::max(bottom[l[i].side], Bottom(l[i]));
  }
  ASSERT_EQ(glay_exclusions_at(s.s, l.size()), nullptr);
  ASSERT_EQ(Raw(glay__exclusions_last_top(s.s)), last);
  ASSERT_EQ(Raw(glay__exclusions_end(s.s, 0)), -kMax);
  ASSERT_EQ(Raw(glay__exclusions_end(s.s, GLAY_EXCLUSION_SIDE_START)), bottom[kStart]);
  ASSERT_EQ(Raw(glay__exclusions_end(s.s, GLAY_EXCLUSION_SIDE_END)), bottom[kEnd]);
  ASSERT_EQ(Raw(glay__exclusions_end(s.s, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END)),
      std::max(bottom[0], bottom[1]));
  for (int q = 0; q < questions; q++) {
    int64_t top = d.offset(), size = d.size(true);
    SCOPED_TRACE(testing::Message() << l.size() << " floats, a band of " << size << " at " << top);
    GLAY_ExclusionRoom all;
    Rooms want = ModelRoom(l, top, size), got = RoomOf(s, top, size, &all);
    ASSERT_EQ(got.start, want.start);
    ASSERT_EQ(got.end, want.end);
    int64_t from = Raw(all.same_from), to = Raw(all.same_to);
    ASSERT_LE(from, top);
    ASSERT_GE(to, top);
    for (int64_t t : {from, to, d.in(from, to)}) {
      ASSERT_TRUE(ModelRoom(l, t, size) == want) << "the same room was promised at " << t;
    }
    size_t next = static_cast<size_t>(d.in(0, static_cast<int64_t>(l.size()) + 1));
    size_t first = next;
    while (first < l.size() && !Beside(l[first], top, size)) {
      first++;
    }
    ASSERT_EQ(glay__exclusions_in_band(s.s, next, R(top), R(size), nullptr), std::min(first, l.size()));
    Fit f;
    f.side = d.in(0, 1) ? kStart : kEnd;
    f.top = top;
    f.from = d.offset();
    f.to = Held(f.from + std::max<int64_t>(d.size(false), 0));
    f.inline_size = d.size(true);
    f.block_size = size;
    ASSERT_EQ(FitOf(s, f), ModelFit(l, f)) << "side " << f.side << ", " << f.inline_size << " wide between " << f.from << " and " << f.to;
  }
}

// Spaces that branch from one another at random, each compared when it is made and again when all the others are.
void RandomSpaces(unsigned seed, bool wide, bool in_order) {
  Dice d(seed, wide);
  std::vector<std::pair<Space, List>> made(1);
  for (int i = 0; i < 90; i++) {
    size_t from = d.in(0, 3) ? made.size() - 1 : static_cast<size_t>(d.in(0, static_cast<int64_t>(made.size()) - 1));
    GLAY_Exclusion e = d.exclusion(true);
    List l = made[from].second;
    if (in_order && !l.empty()) {
      // As floats are: each no higher than the one before.
      e.rect.offset.block_offset = R(Held(Top(l.back()) + d.in(0, 6)));
    }
    l.push_back(e);
    Space s = made[from].first.plus(e);
    ASSERT_NO_FATAL_FAILURE(Compare(s, l, d, 12)) << "seed " << seed << ", space " << i;
    made.emplace_back(std::move(s), std::move(l));
  }
  for (const auto & [s, l] : made) {
    ASSERT_NO_FATAL_FAILURE(Compare(s, l, d, 3)) << "seed " << seed << ", afterwards";
  }
  // Equal exactly where the lists are, whichever way each was made.
  auto equal = [](const List & a, const List & b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const GLAY_Exclusion & x, const GLAY_Exclusion & y) {
      return x.side == y.side && Top(x) == Top(y) && Raw(x.rect.size.block_size) == Raw(y.rect.size.block_size) &&
          Raw(x.rect.offset.inline_offset) == Raw(y.rect.offset.inline_offset) &&
          Raw(x.rect.size.inline_size) == Raw(y.rect.size.inline_size);
    });
  };
  for (size_t i = 0; i < made.size(); i++) {
    Space again;
    for (const GLAY_Exclusion & e : made[i].second) {
      again = again.plus(e);
    }
    ASSERT_TRUE(glay_exclusions_equal(again.s, made[i].first.s)) << i;
    ASSERT_EQ(glay__exclusions_hash(again.s), glay__exclusions_hash(made[i].first.s)) << i;
    for (size_t j = 0; j < i; j++) {
      ASSERT_EQ(glay_exclusions_equal(made[i].first.s, made[j].first.s), equal(made[i].second, made[j].second)) << i << " " << j;
    }
  }
}

TEST(Exclusion, RandomSpacesMatchAPlainList) {
  for (unsigned seed = 1; seed <= 40; seed++) {
    ASSERT_NO_FATAL_FAILURE(RandomSpaces(seed, false, seed % 2 == 0));
  }
}

TEST(Exclusion, RandomSpacesAtTheEndsOfTheRangeMatchAPlainList) {
  for (unsigned seed = 101; seed <= 140; seed++) {
    ASSERT_NO_FATAL_FAILURE(RandomSpaces(seed, true, seed % 2 == 0));
  }
}

// A list long enough for four levels, and a profile the balance of which matters.
TEST(Exclusion, ALongListMatchesAPlainList) {
  Dice d(7, false);
  List l;
  Space s;
  for (int i = 0; i < 1200; i++) {
    GLAY_Exclusion e = d.exclusion(false);
    e.rect.offset.block_offset = R(i % 3 ? i * 2 : d.in(0, 2400));
    l.push_back(e);
    s = s.plus(e);
  }
  GLAY_ExclusionSpace * at_once = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, l.data(), l.size(), &at_once, nullptr), GLAY_OK);
  Space whole;
  whole.s = at_once;
  EXPECT_TRUE(glay_exclusions_equal(whole.s, s.s));
  for (int i = 0; i < 1500; i++) {
    int64_t top = d.in(-10, 2500), size = d.in(-5, 200);
    ASSERT_TRUE(RoomOf(s, top, size) == ModelRoom(l, top, size)) << top << " " << size;
    ASSERT_TRUE(RoomOf(whole, top, size) == ModelRoom(l, top, size)) << top << " " << size;
    Fit f{d.in(0, 1) ? kStart : kEnd, top, 0, 50, d.in(0, 60), size};
    ASSERT_EQ(FitOf(s, f), ModelFit(l, f)) << top << " " << size;
  }
}

// How long an answer stays: a float over [100, 200) and one over [300, 400).
TEST(Exclusion, ARoomSaysHowFarItStaysTheSame) {
  Space s = Space().plus(Ex(0, 100, 50, 100, kStart)).plus(Ex(80, 300, 20, 100, kEnd));
  struct {
    int64_t top, size, start, end, from, to;
  } const cases[] = {
      {0, 0, -kMax, kMax, -kMax, 99},      // above both: until the float's top
      {0, 40, -kMax, kMax, -kMax, 60},     // a band: until its end meets the top
      {70, 40, 50, kMax, 61, 99},          // its first position above the float, its last beside it
      {100, 0, 50, kMax, 100, 199},        // the top is beside it, the bottom is not
      {200, 0, -kMax, kMax, 200, 299},
      {150, 200, 50, 80, 101, 199},        // beside both
      {400, 10, -kMax, kMax, 400, kMax},   // below both, for good
  };
  for (const auto & c : cases) {
    SCOPED_TRACE(testing::Message() << c.size << " at " << c.top);
    GLAY_ExclusionRoom r;
    Rooms room = RoomOf(s, c.top, c.size, &r);
    EXPECT_EQ(room.start, c.start);
    EXPECT_EQ(room.end, c.end);
    EXPECT_EQ(Raw(r.same_from), c.from);
    EXPECT_EQ(Raw(r.same_to), c.to);
  }
}

// A box has to fit beside all the floats of its band at once, and not only beside each: the two leave 50 and 60 of 100.
TEST(Exclusion, ABoxFitsOverItsWholeBlockSize) {
  Space s = Space().plus(Ex(0, 0, 50, 10, kStart)).plus(Ex(60, 10, 40, 10, kEnd));
  EXPECT_EQ(FitOf(s, Fit{kStart, 0, 0, 100, 50, 10}), 0);
  EXPECT_EQ(FitOf(s, Fit{kStart, 0, 0, 100, 50, 11}), 10); // past the first: 60 are left there
  EXPECT_EQ(FitOf(s, Fit{kStart, 0, 0, 100, 70, 1}), 20);
  EXPECT_EQ(FitOf(s, Fit{kStart, 0, 0, 100, 500, 1}), 20); // wider than its containing block: beside no float
}

// Where a side has no float nothing bounds a box there, however wide it is: no edge at the end of the range is made up.
TEST(Exclusion, NoFloatOnASideIsNoBound) {
  Space s = Space().plus(Ex(0, 0, 10, 10, kStart));
  EXPECT_EQ(FitOf(s, Fit{kStart, 0, 20, 100, kMax, 1}), 0);
}

// An initial letter takes room as a float does and is no float: `clear` between floats does not see it, nor does the rule that no
// float is above an earlier one, and two spaces that differ by that alone are not the same.
TEST(Exclusion, AnInitialLetterIsNoFloat) {
  GLAY_Exclusion letter = Ex(0, 20, 30, 40, kStart);
  letter.letter = true;
  const Space floats = Space().plus(Ex(0, 0, 10, 10, kStart)), with = floats.plus(letter);
  EXPECT_EQ(FitOf(with, Fit{kStart, 25, 0, 100, 80, 1}), 60);
  EXPECT_EQ(Raw(glay__exclusions_last_top(with.s)), 0);
  EXPECT_EQ(Raw(glay__exclusions_end(with.s, GLAY_EXCLUSION_SIDE_START)), 10);
  EXPECT_EQ(Raw(glay__exclusions_letters_end(with.s, GLAY_EXCLUSION_SIDE_START)), 60);
  EXPECT_EQ(Raw(glay__exclusions_letters_end(with.s, GLAY_EXCLUSION_SIDE_END)), -kMax);
  EXPECT_EQ(Raw(glay__exclusions_letters_end(floats.s, 3)), -kMax);
  EXPECT_EQ(Raw(glay__exclusions_letters_end(nullptr, 3)), -kMax);
  EXPECT_EQ(Raw(glay__exclusions_letters_end(with.plus(Ex(0, 70, 5, 5, kStart)).s, 3)), 60);
  letter.letter = false;
  const Space same = floats.plus(letter);
  EXPECT_FALSE(glay_exclusions_equal(with.s, same.s));
  EXPECT_NE(glay__exclusions_hash(with.s), glay__exclusions_hash(same.s));
}

// The marks of floats that go on in the next fragmentainer: they add up, are kept by the floats after them, are no room taken, and
// spaces that differ by them alone are not the same.
TEST(Exclusion, FloatsThatGoOnAreMarked) {
  const Space s = Space().plus(Ex(0, 0, 10, 10, kStart));
  GLAY_ExclusionSpace * one = nullptr, * two = nullptr, * none = nullptr, * after = nullptr;
  ASSERT_EQ(glay__exclusions_mark(nullptr, s.s, GLAY_EXCLUSION_SIDE_START, false, &one, nullptr), GLAY_OK);
  ASSERT_EQ(glay__exclusions_mark(nullptr, one, GLAY_EXCLUSION_SIDE_END, true, &two, nullptr), GLAY_OK);
  ASSERT_EQ(glay__exclusions_mark(nullptr, nullptr, GLAY_EXCLUSION_SIDE_END, true, &none, nullptr), GLAY_OK);
  const GLAY_Exclusion next = Ex(0, 20, 10, 10, kStart);
  ASSERT_EQ(glay__exclusions_add(nullptr, one, &next, &after, nullptr), GLAY_OK);
  EXPECT_EQ(glay__exclusions_go_on(nullptr), 0u);
  EXPECT_FALSE(glay__exclusions_barred(nullptr));
  EXPECT_EQ(glay__exclusions_go_on(s.s), 0u);
  EXPECT_EQ(glay__exclusions_go_on(one), unsigned(GLAY_EXCLUSION_SIDE_START));
  EXPECT_FALSE(glay__exclusions_barred(one));
  EXPECT_EQ(glay__exclusions_go_on(two), unsigned(GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END));
  EXPECT_TRUE(glay__exclusions_barred(two));
  EXPECT_EQ(glay__exclusions_go_on(none), unsigned(GLAY_EXCLUSION_SIDE_END));
  EXPECT_TRUE(glay__exclusions_barred(none));
  EXPECT_EQ(glay__exclusions_go_on(after), unsigned(GLAY_EXCLUSION_SIDE_START));
  EXPECT_EQ(glay_exclusions_count(one), glay_exclusions_count(s.s));
  EXPECT_EQ(Raw(glay__exclusions_end(two, 3)), 10);
  EXPECT_FALSE(glay_exclusions_equal(s.s, one));
  EXPECT_FALSE(glay_exclusions_equal(one, two));
  EXPECT_NE(glay__exclusions_hash(s.s), glay__exclusions_hash(one));
  EXPECT_NE(glay__exclusions_hash(one), glay__exclusions_hash(two));
  for (GLAY_ExclusionSpace * x : {one, two, none, after}) {
    glay_exclusions_unref(x);
  }
}

// What is still to come of them is no room here either, but in the next fragmentainer it is, beside the highest and as far as the widest.
TEST(Exclusion, WhatGoesOnIsBesideLinesInTheNextFragmentainer) {
  const Space s = Space().plus(Ex(0, 0, 10, 10, kStart));
  const GLAY_ExclusionRest a = {R(30), R(10)}, b = {R(20), R(25)}, c = {R(5), R(70)};
  GLAY_ExclusionSpace * one = nullptr, * two = nullptr, * all = nullptr;
  ASSERT_EQ(glay__exclusions_rest(nullptr, s.s, kStart, a, &one, nullptr), GLAY_OK);
  ASSERT_EQ(glay__exclusions_rest(nullptr, one, kStart, b, &two, nullptr), GLAY_OK);
  ASSERT_EQ(glay__exclusions_rest(nullptr, two, kEnd, c, &all, nullptr), GLAY_OK);
  EXPECT_EQ(glay__exclusions_go_on(two), unsigned(GLAY_EXCLUSION_SIDE_START));
  EXPECT_EQ(glay__exclusions_go_on(all), unsigned(GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END));
  EXPECT_EQ(Raw(glay__exclusions_end(all, 3)), 10);
  const struct {
    int at;
    std::int64_t start, end, same;
  } want[] = {{0, 25, 70, 4}, {5, 25, kMax, 29}, {29, 25, kMax, 29}, {30, -kMax, kMax, kMax}};
  for (const auto & k : want) {
    GLAY_ExclusionRoom room;
    glay__exclusions_next_room(all, R(k.at), &room);
    EXPECT_EQ(Raw(room.start), k.start) << k.at;
    EXPECT_EQ(Raw(room.end), k.end) << k.at;
    EXPECT_EQ(Raw(room.same_to), k.same) << k.at;
  }
  // Spaces that differ by it alone are not the same.
  EXPECT_FALSE(glay_exclusions_equal(one, two));
  EXPECT_NE(glay__exclusions_hash(one), glay__exclusions_hash(two));
  EXPECT_TRUE(glay_exclusions_equal(two, two));
  for (GLAY_ExclusionSpace * x : {one, two, all}) {
    glay_exclusions_unref(x);
  }
}

TEST(Exclusion, AnEmptySpaceAnswers) {
  Rooms none;
  GLAY_ExclusionRoom r;
  EXPECT_TRUE(RoomOf(Space(), 5, 10, &r) == none);
  EXPECT_EQ(Raw(r.same_from), -kMax);
  EXPECT_EQ(Raw(r.same_to), kMax);
  EXPECT_EQ(FitOf(Space(), Fit{kEnd, 7, 0, 100, 5000, 10}), 7);
  EXPECT_EQ(glay__exclusions_in_band(nullptr, 0, R(0), R(10), nullptr), 0u);
  EXPECT_EQ(Raw(glay__exclusions_last_top(nullptr)), -kMax);
  EXPECT_EQ(Raw(glay__exclusions_end(nullptr, 3)), -kMax);
  EXPECT_EQ(glay__exclusions_hash(nullptr), 0u);
}

TEST(Exclusion, RefusesASideOutsideTheEnumeration) {
  GLAY_Exclusion e = Ex(0, 0, 1, 1, static_cast<GLAY_ExclusionSide>(6));
  GLAY_ExclusionSpace * out = nullptr;
  GLAY_Error error{};
  EXPECT_EQ(glay__exclusions_add(nullptr, nullptr, &e, &out, &error), GLAY_ERR_INVALID);
  EXPECT_STREQ(error.field, "side");
  EXPECT_EQ(out, nullptr);
  // The sides of wrap-flow are no float's.
  for (GLAY_ExclusionSide side : {GLAY_EXCLUSION_BOTH, GLAY_EXCLUSION_MINIMUM, GLAY_EXCLUSION_MAXIMUM, GLAY_EXCLUSION_NEITHER}) {
    e.side = side;
    EXPECT_EQ(glay__exclusions_add(nullptr, nullptr, &e, &out, &error), GLAY_ERR_INVALID);
    EXPECT_STREQ(error.field, "side");
    EXPECT_EQ(glay_exclusions_create(nullptr, &e, 1, &out, &error), GLAY_ERR_INVALID);
    EXPECT_EQ(out, nullptr);
  }
}

// Every allocation of an addition fails in turn: the space it was made from is what it was, and nothing leaks.
TEST(Exclusion, AFailedAdditionLeavesEveryEarlierSpaceAsItWas) {
  Heap heap;
  {
    Dice d(3, false);
    std::vector<std::pair<Space, List>> made(1);
    long failures = 0;
    for (int i = 0; i < 80; i++) {
      GLAY_Exclusion e = d.exclusion(true);
      const Space & from = made.back().first;
      for (long k = 0;; k++) {
        GLAY_ExclusionSpace * out = nullptr;
        GLAY_Error error{};
        long live = heap.live;
        heap.calls = 0;
        heap.fail_at = k;
        GLAY_Result r = glay__exclusions_add(&heap.a, from.s, &e, &out, &error);
        heap.fail_at = -1;
        if (r == GLAY_OK) {
          ASSERT_GT(k, 0);
          Space s;
          s.s = out;
          List l = made.back().second;
          l.push_back(e);
          made.emplace_back(std::move(s), std::move(l));
          break;
        }
        failures++;
        ASSERT_EQ(r, GLAY_ERR_OOM);
        ASSERT_EQ(error.result, GLAY_ERR_OOM);
        ASSERT_EQ(out, nullptr);
        ASSERT_EQ(heap.live, live) << "allocation " << k << " of addition " << i;
      }
      ASSERT_NO_FATAL_FAILURE(Compare(made[made.size() - 2].first, made[made.size() - 2].second, d, 4));
    }
    EXPECT_GT(failures, 500);
    for (const auto & [s, l] : made) {
      ASSERT_NO_FATAL_FAILURE(Compare(s, l, d, 4));
    }
    // The same for a space made at once.
    const List & l = made.back().second;
    List plain;
    std::copy_if(l.begin(), l.end(), std::back_inserter(plain), [](const GLAY_Exclusion & e) {
      return Raw(e.rect.size.inline_size) >= 0 && Raw(e.rect.size.block_size) >= 0;
    });
    long live = heap.live;
    for (long k = 0;; k++) {
      GLAY_ExclusionSpace * out = nullptr;
      heap.calls = 0;
      heap.fail_at = k;
      GLAY_Result r = glay_exclusions_create(&heap.a, plain.data(), plain.size(), &out, nullptr);
      heap.fail_at = -1;
      if (r == GLAY_OK) {
        glay_exclusions_unref(out);
        ASSERT_GT(k, static_cast<long>(plain.size()));
        break;
      }
      ASSERT_EQ(r, GLAY_ERR_OOM);
      ASSERT_EQ(out, nullptr);
      ASSERT_EQ(heap.live, live);
    }
  }
  EXPECT_EQ(heap.live, 0);
}

// Two trials from one long space share it: each costs a path, and comparing them skips what they share.
TEST(Exclusion, ATrialCostsAPathAndLeavesTheOthersAlone) {
  Heap heap;
  size_t bytes[2], visits[2], questions[2];
  for (int k = 0; k < 2; k++) {
    int n = k ? 65536 : 1024;
    List l;
    for (int i = 0; i < n; i++) {
      l.push_back(Ex(i % 2 ? 900 : 0, i * 4, 100, i % 7 ? 4 : 400, i % 2 ? kEnd : kStart));
    }
    Space base;
    ASSERT_EQ(glay_exclusions_create(&heap.a, l.data(), l.size(), &base.s, nullptr), GLAY_OK);
    heap.bytes = 0;
    Space a = base.plus(Ex(100, n * 4, 50, 9, kStart)), b = base.plus(Ex(100, n * 4, 51, 9, kStart));
    Space c = base.plus(Ex(100, n * 4, 50, 9, kStart));
    bytes[k] = heap.bytes / 3;
    visits[k] = 0;
    EXPECT_FALSE(glay__exclusions_same(a.s, b.s, nullptr));
    EXPECT_TRUE(glay__exclusions_same(a.s, c.s, &visits[k]));
    EXPECT_EQ(RoomOf(a, n * 4, 1).start, 150);
    EXPECT_EQ(RoomOf(b, n * 4, 1).start, 151);
    EXPECT_EQ(RoomOf(base, n * 4 + 400, 1).start, -kMax);
    questions[k] = 0;
    GLAY_ExclusionRoom r;
    glay__exclusions_room(base.s, R(n * 2), R(n), &r, &questions[k]);
  }
  RecordProperty("bytes_1024", static_cast<int>(bytes[0]));
  RecordProperty("bytes_65536", static_cast<int>(bytes[1]));
  RecordProperty("compared_1024", static_cast<int>(visits[0]));
  RecordProperty("compared_65536", static_cast<int>(visits[1]));
  RecordProperty("room_1024", static_cast<int>(questions[0]));
  RecordProperty("room_65536", static_cast<int>(questions[1]));
  // 64 times the floats, 16 doublings against 10.
  EXPECT_LT(bytes[1], bytes[0] * 2);
  EXPECT_LT(visits[1], 60u);
  EXPECT_LT(questions[1], 200u);
  EXPECT_EQ(heap.live, 0);
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
