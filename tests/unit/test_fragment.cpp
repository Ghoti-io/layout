/**
 * @file
 *
 * Break tokens, fragments and results: what each keeps and copies, the references each takes
 * and drops (counted by an allocator that tracks live blocks, and by the sanitizers), every
 * allocation refused in turn, a million-deep fragment chain freed on a 256 KiB C stack (with a
 * recursive walk of the same chain crashing there, so the limit is seen to bind), a result's
 * own cache key, and fit-content as the pinned CSS Sizing 4 defines it.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <functional>
#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

extern "C" { // read as C elsewhere
#include "../../src/core/fragment_internal.h"

extern "C" { // (box_internal.h has a flexible array member, which C++ has none of)
void glay__box_cache_store(const GLAY_Box * box, GLAY_LayoutResult * result);
void glay__box_measure_store(const GLAY_Box * box, GLAY_MeasureResult * result);
void glay__box_tree_set_caching(GLAY_BoxTree * tree, bool caching);
}
}
#include "../small_stack.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

GLAY_Unit U(int px) { return glay_unit_from_px_int(px, nullptr); }
int32_t Raw(GLAY_Unit u) { return glay_unit_to_raw(u); }

// Counts live blocks; refuses the allocation numbered `fail_at` (0-based) when it is not negative.
struct Counter {
  int64_t live = 0;
  int64_t calls = 0;
  int64_t fail_at = -1;
};
Counter g_count;
Counter * const g_counter = &g_count;
// Reset the one counter and hand it out (a local counter would leave a dangling global).
Counter & Fresh() {
  g_count = Counter{};
  return g_count;
}
bool Refuse() { return g_counter->fail_at >= 0 && g_counter->calls++ == g_counter->fail_at; }
void * CMalloc(void *, size_t n) {
  if (Refuse()) return nullptr;
  g_counter->live++;
  return malloc(n);
}
void * CCalloc(void *, size_t a, size_t b) {
  if (Refuse()) return nullptr;
  g_counter->live++;
  return calloc(a, b);
}
void * CRealloc(void *, void * p, size_t n) {
  if (Refuse()) return nullptr;
  if (!p) g_counter->live++;
  return realloc(p, n);
}
void CFree(void *, void * p) {
  if (p) g_counter->live--;
  free(p);
}
const GLAY_Allocator kCounting = {nullptr, CMalloc, CCalloc, CRealloc, CFree};

// A token with a consumed size, data and children, and nothing else said.
GLAY_Result MakeToken(const GLAY_Allocator * a, const GLAY_Box * box, GLAY_Unit consumed, const void * data, size_t size,
    GLAY_BreakToken * const * children, size_t count, GLAY_BreakToken ** out, GLAY_Error * error) {
  GLAY_BreakTokenInit init{};
  init.box = box;
  init.consumed_block_size = consumed;
  init.data = data;
  init.data_size = size;
  init.children = children;
  init.child_count = count;
  return glay_break_token_create(a, &init, out, error);
}

// Boxes are opaque here and belong to no tree. The builder asks a box what kind it is, so each is zeroed room for a
// whole one (more than a box takes; a read past it is one AddressSanitizer reports): a named box with no node.
struct FakeBox {
  alignas(16) unsigned char bytes[4096];
};
FakeBox g_boxes[4];
const GLAY_Box * Box(int i) { return (const GLAY_Box *)&g_boxes[i]; }

GMARK_CSS_Flow Horizontal() {
  GMARK_CSS_Flow f{};
  return f;
}
GMARK_CSS_Flow VerticalRl() {
  GMARK_CSS_Flow f{};
  f.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  return f;
}

GLAY_Fragment * Leaf(const GLAY_Allocator * a, int inline_px, int block_px, GMARK_CSS_Flow flow = Horizontal()) {
  GLAY_FragmentBuilder * b = nullptr;
  if (glay_fragment_builder_create(a, Box(0), &flow, &b, nullptr) != GLAY_OK) return nullptr;
  glay_fragment_builder_set_size(b, {U(inline_px), U(block_px)}, nullptr);
  GLAY_Fragment * f = nullptr;
  if (glay_fragment_builder_finish(b, &f, nullptr) != GLAY_OK) return nullptr;
  return f;
}

TEST(BreakToken, KeepsItsBoxConsumedSizeDataAndChildren) {
  Counter & c = Fresh();
  {
    GLAY_BreakToken * kid = nullptr;
    ASSERT_EQ(MakeToken(&kCounting, Box(1), U(5), nullptr, 0, nullptr, 0, &kid, nullptr), GLAY_OK);
    uint32_t resume[2] = {1234, 7}; // a byte and a line count, say
    GLAY_BreakToken * t = nullptr;
    ASSERT_EQ(MakeToken(&kCounting, Box(0), U(300), resume, sizeof(resume), &kid, 1, &t, nullptr), GLAY_OK);
    resume[0] = 0; // the token copied it
    glay_break_token_unref(kid); // the token holds its own reference
    EXPECT_EQ(glay_break_token_box(t), Box(0));
    EXPECT_EQ(Raw(glay_break_token_consumed_block_size(t)), Raw(U(300)));
    size_t n = 0;
    const uint32_t * d = (const uint32_t *)glay_break_token_data(t, &n);
    ASSERT_EQ(n, sizeof(resume));
    EXPECT_EQ(d[0], 1234u);
    EXPECT_EQ(d[1], 7u);
    ASSERT_EQ(glay_break_token_child_count(t), 1u);
    EXPECT_EQ(glay_break_token_box(glay_break_token_child(t, 0)), Box(1));
    EXPECT_EQ(glay_break_token_child(t, 1), nullptr);
    EXPECT_EQ(glay_break_token_data(glay_break_token_child(t, 0), &n), nullptr);
    EXPECT_EQ(n, 0u);
    EXPECT_EQ(glay_break_token_ref(t), t);
    glay_break_token_unref(t);
    glay_break_token_unref(t);
    glay_break_token_unref(nullptr);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(BreakToken, RefusesBadArgumentsAndEveryAllocationFailure) {
  GLAY_BreakToken * t = nullptr;
  GLAY_BreakToken * null_kid = nullptr;
  int x = 0;
  EXPECT_EQ(MakeToken(nullptr, nullptr, U(0), nullptr, 0, nullptr, 0, &t, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(MakeToken(nullptr, Box(0), U(0), nullptr, 0, nullptr, 0, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(MakeToken(nullptr, Box(0), U(-1), nullptr, 0, nullptr, 0, &t, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(MakeToken(nullptr, Box(0), U(0), nullptr, 4, nullptr, 0, &t, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(MakeToken(nullptr, Box(0), U(0), &x, 4, nullptr, 1, &t, nullptr), GLAY_ERR_INVALID);
  GLAY_Error e{};
  EXPECT_EQ(MakeToken(nullptr, Box(0), U(0), nullptr, 0, &null_kid, 1, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "children");
  Counter & c = Fresh();
  c.fail_at = 0;
  EXPECT_EQ(MakeToken(&kCounting, Box(0), U(0), &x, 4, nullptr, 0, &t, &e), GLAY_ERR_OOM);
  EXPECT_EQ(c.live, 0);
}

// A zeroed init is today's token: an unforced break, its box started and not finished.
TEST(BreakToken, SaysHowItsBoxBroke) {
  GLAY_BreakTokenInit init{};
  init.box = Box(0);
  GLAY_BreakToken * t = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_break_token_create(nullptr, nullptr, &t, nullptr), GLAY_ERR_INVALID);
  init.wish.force = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE);
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_FALSE(glay_break_token_before(t));
  EXPECT_FALSE(glay_break_token_finished(t));
  EXPECT_FALSE(glay_break_token_ended(t));
  EXPECT_EQ(glay_break_token_cause(t), GLAY_BREAK_CAUSE_ROOM);
  EXPECT_EQ(glay_break_token_wish(t).force, 0); // a wish belongs to a forced break
  EXPECT_EQ(glay_break_token_record(t), nullptr);
  glay_break_token_unref(t);
  init.cause = GLAY_BREAK_CAUSE_FORCED;
  init.wish.side = GLAY_BREAK_SIDE_RECTO;
  init.before = true;
  init.finished = true;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_break_token_before(t));
  EXPECT_TRUE(glay_break_token_finished(t));
  EXPECT_EQ(glay_break_token_cause(t), GLAY_BREAK_CAUSE_FORCED);
  EXPECT_EQ(glay_break_token_wish(t).force, GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE));
  EXPECT_EQ(glay_break_token_wish(t).side, GLAY_BREAK_SIDE_RECTO);
  glay_break_token_unref(t);
  init.consumed_block_size = U(1);
  EXPECT_EQ(glay_break_token_create(nullptr, &init, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "before");
  init.consumed_block_size = glay_unit_zero();
  // Floats that wait together are not one that waits.
  GLAY_BreakToken * one = nullptr;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &one, nullptr), GLAY_OK);
  init.rest = true;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_break_token_rest(t));
  EXPECT_FALSE(glay_break_token_rest(one));
  EXPECT_FALSE(glay_break_token_equal(t, one));
  glay_break_token_unref(one);
  glay_break_token_unref(t);
  init.before = false;
  EXPECT_EQ(glay_break_token_create(nullptr, &init, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "rest");
  init.before = true;
  init.rest = false;
  init.ended = true;
  EXPECT_EQ(glay_break_token_create(nullptr, &init, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "ended");
  init.before = false;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_break_token_ended(t));
  glay_break_token_unref(t);
  init.cause = (GLAY_BreakCause)(GLAY_BREAK_CAUSE_SLICE_END + 1);
  EXPECT_EQ(glay_break_token_create(nullptr, &init, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "cause");
  init.cause = GLAY_BREAK_CAUSE_SPANNER;
  int record = 0;
  init.record = &record;
  EXPECT_EQ(glay_break_token_create(nullptr, &init, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "record");
}

int g_records = 0;
void RecordRef(void * record) { ++*(int *)record; }
void RecordUnref(void * record) { --*(int *)record; }

TEST(BreakToken, SharesARecordItsModeCounts) {
  g_records = 0;
  GLAY_BreakTokenInit init{};
  init.box = Box(0);
  init.record = &g_records;
  init.record_ref = RecordRef;
  init.record_unref = RecordUnref;
  GLAY_BreakToken * t[2] = {};
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t[0], nullptr), GLAY_OK);
  init.children = t;
  init.child_count = 1;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t[1], nullptr), GLAY_OK);
  EXPECT_EQ(g_records, 2);
  EXPECT_EQ(glay_break_token_record(t[1]), &g_records);
  glay_break_token_unref(t[0]);
  EXPECT_EQ(g_records, 2); // the parent holds it
  glay_break_token_unref(t[1]);
  EXPECT_EQ(g_records, 0);
}

TEST(BreakToken, HoldsThePositionedBoxesThatGoOnAndSaysWhereNothingElseDoes) {
  g_records = 0;
  GLAY_BreakTokenInit init{};
  init.box = Box(0);
  init.held = &g_records;
  init.held_ref = RecordRef;
  init.held_unref = RecordUnref;
  GLAY_BreakToken * t = nullptr;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_EQ(g_records, 1);
  EXPECT_EQ(glay_break_token_held(t), &g_records);
  EXPECT_FALSE(glay_break_token_positioned(t)); // the box itself goes on
  glay_break_token_unref(t);
  EXPECT_EQ(g_records, 0);
  // It has ended, all of its children were begun, and only these are left.
  init.finished = init.ended = true;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_break_token_positioned(t));
  // So of a box they are deeper in, but not beside a child that goes on for its own sake.
  GLAY_BreakTokenInit leaf{};
  leaf.box = Box(1);
  GLAY_BreakToken * flow = nullptr, * outer = nullptr;
  ASSERT_EQ(glay_break_token_create(nullptr, &leaf, &flow, nullptr), GLAY_OK);
  GLAY_BreakToken * kids[2] = {t, flow};
  GLAY_BreakTokenInit around{};
  around.box = Box(2);
  around.finished = around.ended = true;
  around.children = kids;
  for (size_t count = 0; count <= 2; count++) {
    around.child_count = count;
    ASSERT_EQ(glay_break_token_create(nullptr, &around, &outer, nullptr), GLAY_OK);
    EXPECT_EQ(glay_break_token_held(outer), nullptr);
    EXPECT_EQ(glay_break_token_positioned(outer), count == 1) << count;
    glay_break_token_unref(outer);
  }
  glay_break_token_unref(flow);
  glay_break_token_unref(t);
  EXPECT_EQ(g_records, 0);
  // A token just made can be given them.
  init.held = nullptr;
  init.held_ref = init.held_unref = nullptr;
  ASSERT_EQ(glay_break_token_create(nullptr, &init, &t, nullptr), GLAY_OK);
  EXPECT_FALSE(glay_break_token_positioned(t));
  glay__break_token_hold(t, &g_records, RecordRef, RecordUnref);
  EXPECT_EQ(g_records, 1);
  EXPECT_TRUE(glay_break_token_positioned(t));
  glay_break_token_unref(t);
  EXPECT_EQ(g_records, 0);
  // Without what counts them, or for a box that has not started, they are refused.
  for (int k = 0; k < 3; k++) {
    GLAY_BreakTokenInit bad{};
    GLAY_Error e{};
    bad.box = Box(0);
    bad.held = &g_records;
    bad.held_ref = k == 0 ? nullptr : RecordRef;
    bad.held_unref = k == 1 ? nullptr : RecordUnref;
    bad.before = k == 2;
    EXPECT_EQ(glay_break_token_create(nullptr, &bad, &t, &e), GLAY_ERR_INVALID) << k;
    EXPECT_STREQ(e.field, "held") << k;
  }
  EXPECT_EQ(g_records, 0);
}

TEST(BreakToken, EqualTokensResumeAlikeAndEveryMemberCounts) {
  auto make = [](const GLAY_BreakTokenInit & init) {
    GLAY_BreakToken * t = nullptr;
    EXPECT_EQ(glay_break_token_create(&kCounting, &init, &t, nullptr), GLAY_OK);
    return t;
  };
  Counter & c = Fresh();
  int record = 0, other = 0;
  uint32_t data[2] = {3, 4}, changed[2] = {3, 5};
  GLAY_BreakTokenInit leaf{};
  leaf.box = Box(1);
  leaf.consumed_block_size = U(7);
  GLAY_BreakToken * kid = make(leaf);
  GLAY_BreakToken * twin = make(leaf);
  leaf.consumed_block_size = U(8);
  GLAY_BreakToken * odd = make(leaf);
  GLAY_BreakToken * kids[3] = {kid, kid, kid};
  GLAY_BreakToken * twins[3] = {twin, kid, twin};
  GLAY_BreakToken * first[3] = {odd, kid, kid};
  GLAY_BreakToken * last[3] = {kid, kid, odd};
  GLAY_BreakTokenInit base{};
  base.box = Box(0);
  base.data = data;
  base.data_size = sizeof data;
  base.children = kids;
  base.child_count = 3;
  base.cause = GLAY_BREAK_CAUSE_FORCED;
  base.wish.force = 1;
  base.record = &record;
  base.record_ref = RecordRef;
  base.record_unref = RecordUnref;
  GLAY_BreakToken * t = make(base);
  GLAY_BreakTokenInit same = base;
  same.children = twins;
  GLAY_BreakToken * u = make(same);
  EXPECT_TRUE(glay_break_token_equal(t, t));
  EXPECT_TRUE(glay_break_token_equal(t, u));
  EXPECT_TRUE(glay_break_token_equal(nullptr, nullptr));
  EXPECT_FALSE(glay_break_token_equal(t, nullptr));
  EXPECT_FALSE(glay_break_token_equal(nullptr, t));
  // With no memory for what waits it says no, and holds nothing.
  c.calls = 0;
  c.fail_at = 0;
  EXPECT_FALSE(glay_break_token_equal(t, u));
  c.fail_at = -1;
  glay_break_token_unref(u);
  const std::function<void(GLAY_BreakTokenInit &)> changes[] = {
      [](GLAY_BreakTokenInit & i) { i.box = Box(2); },
      [](GLAY_BreakTokenInit & i) { i.consumed_block_size = U(1); },
      [&](GLAY_BreakTokenInit & i) { i.data = changed; },
      [](GLAY_BreakTokenInit & i) { i.data_size = 4; },
      [&](GLAY_BreakTokenInit & i) { i.children = first; },
      [&](GLAY_BreakTokenInit & i) { i.children = last; },
      [](GLAY_BreakTokenInit & i) { i.child_count = 2; },
      [](GLAY_BreakTokenInit & i) { i.before = true; },
      [](GLAY_BreakTokenInit & i) { i.finished = true; },
      [](GLAY_BreakTokenInit & i) { i.ended = true; },
      [](GLAY_BreakTokenInit & i) { i.cause = GLAY_BREAK_CAUSE_SPANNER; },
      [](GLAY_BreakTokenInit & i) { i.wish.force = 2; },
      [](GLAY_BreakTokenInit & i) { i.wish.avoid = 2; },
      [](GLAY_BreakTokenInit & i) { i.wish.side = GLAY_BREAK_SIDE_LEFT; },
      [&](GLAY_BreakTokenInit & i) { i.record = &other; },
      [&](GLAY_BreakTokenInit & i) { i.held = &other, i.held_ref = RecordRef, i.held_unref = RecordUnref; },
  };
  size_t at = 0;
  for (const auto & change : changes) {
    GLAY_BreakTokenInit init = base;
    change(init);
    u = make(init);
    EXPECT_FALSE(glay_break_token_equal(t, u)) << "change " << at++;
    glay_break_token_unref(u);
  }
  for (GLAY_BreakToken * k : {t, kid, twin, odd}) glay_break_token_unref(k);
  EXPECT_EQ(c.live, 0);
}

TEST(BreakPoint, IsAChainOfPlacesFreedWithItsLastReference) {
  Counter & c = Fresh();
  GLAY_BreakPoint * p = nullptr;
  GLAY_Error e{};
  auto make = [&](const GLAY_Box * box, GLAY_BreakPlace place, size_t index, GLAY_BreakAppeal appeal, GLAY_BreakPoint * inner) {
    GLAY_BreakPoint * out = nullptr;
    EXPECT_EQ(glay_break_point_create(&kCounting, box, place, index, appeal, inner, &out, nullptr), GLAY_OK);
    return out;
  };
  EXPECT_EQ(glay_break_point_create(nullptr, nullptr, GLAY_BREAK_BEFORE_CHILD, 0, GLAY_BREAK_APPEAL_PERFECT, nullptr, &p, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_point_create(nullptr, Box(0), (GLAY_BreakPlace)5, 0, GLAY_BREAK_APPEAL_PERFECT, nullptr, &p, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_point_create(nullptr, Box(0), GLAY_BREAK_BEFORE_ROW, 0, (GLAY_BreakAppeal)5, nullptr, &p, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_point_create(nullptr, Box(0), GLAY_BREAK_INSIDE_CHILD, 0, GLAY_BREAK_APPEAL_PERFECT, nullptr, &p, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "inner");
  EXPECT_EQ(glay_break_point_create(nullptr, Box(0), GLAY_BREAK_AFTER_LINES, 0, GLAY_BREAK_APPEAL_PERFECT, nullptr, &p, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "index");
  GLAY_BreakPoint * line = make(Box(1), GLAY_BREAK_AFTER_LINES, 2, GLAY_BREAK_APPEAL_ORPHANS, nullptr);
  EXPECT_EQ(glay_break_point_create(nullptr, Box(0), GLAY_BREAK_BEFORE_CHILD, 0, GLAY_BREAK_APPEAL_PERFECT, line, &p, &e), GLAY_ERR_INVALID);
  GLAY_BreakPoint * outer = make(Box(0), GLAY_BREAK_INSIDE_CHILD, 3, GLAY_BREAK_APPEAL_AVOIDED, line);
  glay_break_point_unref(line);
  EXPECT_EQ(glay_break_point_box(outer), Box(0));
  EXPECT_EQ(glay_break_point_place(outer), GLAY_BREAK_INSIDE_CHILD);
  EXPECT_EQ(glay_break_point_index(outer), 3u);
  EXPECT_EQ(glay_break_point_appeal(outer), GLAY_BREAK_APPEAL_AVOIDED);
  EXPECT_EQ(glay_break_point_index(glay_break_point_inner(outer)), 2u);
  EXPECT_GT(GLAY_BREAK_APPEAL_ORPHANS, GLAY_BREAK_APPEAL_AVOIDED); // rule 3 is dropped before the others
  // The same place, whatever its appeal; not one a line further.
  GLAY_BreakPoint * line2 = make(Box(1), GLAY_BREAK_AFTER_LINES, 2, GLAY_BREAK_APPEAL_PERFECT, nullptr);
  GLAY_BreakPoint * line3 = make(Box(1), GLAY_BREAK_AFTER_LINES, 3, GLAY_BREAK_APPEAL_ORPHANS, nullptr);
  GLAY_BreakPoint * same = make(Box(0), GLAY_BREAK_INSIDE_CHILD, 3, GLAY_BREAK_APPEAL_PERFECT, line2);
  GLAY_BreakPoint * off = make(Box(0), GLAY_BREAK_INSIDE_CHILD, 3, GLAY_BREAK_APPEAL_AVOIDED, line3);
  EXPECT_TRUE(glay_break_point_equal(outer, same));
  EXPECT_FALSE(glay_break_point_equal(outer, off));
  EXPECT_FALSE(glay_break_point_equal(outer, nullptr));
  EXPECT_TRUE(glay_break_point_equal(nullptr, nullptr));
  for (GLAY_BreakPoint * k : {line2, line3, same, off, outer}) glay_break_point_unref(k);
  c.calls = 0;
  c.fail_at = 0;
  EXPECT_EQ(glay_break_point_create(&kCounting, Box(0), GLAY_BREAK_BEFORE_CHILD, 0, GLAY_BREAK_APPEAL_PERFECT, nullptr, &p, &e), GLAY_ERR_OOM);
  EXPECT_EQ(c.live, 0);
}

TEST(Fragment, SaysWhichOfItsBoxsFragmentsItIs) {
  GMARK_CSS_Flow flow = Horizontal();
  GLAY_FragmentBuilder * b = nullptr;
  GLAY_Fragment * f = Leaf(nullptr, 1, 1);
  GLAY_Error e{};
  EXPECT_EQ(glay_fragment_part(f), GLAY_FRAGMENT_FIRST);
  EXPECT_EQ(Raw(glay_fragment_consumed_block_size(f)), 0);
  glay_fragment_unref(f);
  ASSERT_EQ(glay_fragment_builder_create(nullptr, Box(0), &flow, &b, nullptr), GLAY_OK);
  EXPECT_EQ(glay_fragment_builder_set_part(b, (GLAY_FragmentPart)4, U(0), &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_builder_set_part(b, GLAY_FRAGMENT_REPEATED, U(1), &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_builder_set_part(b, GLAY_FRAGMENT_CONTINUED, U(-1), &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "part");
  EXPECT_EQ(glay_fragment_builder_set_part(b, GLAY_FRAGMENT_REPEATED, U(0), &e), GLAY_OK);
  EXPECT_EQ(glay_fragment_builder_set_part(b, GLAY_FRAGMENT_CONTINUED, U(40), &e), GLAY_OK);
  ASSERT_EQ(glay_fragment_builder_finish(b, &f, nullptr), GLAY_OK);
  EXPECT_EQ(glay_fragment_part(f), GLAY_FRAGMENT_CONTINUED);
  EXPECT_EQ(Raw(glay_fragment_consumed_block_size(f)), Raw(U(40)));
  glay_fragment_unref(f);
}

// A table record is the builder's until it finishes, and then the fragment's; a second one replaces the first.
TEST(Fragment, KeepsATablesRecord) {
  const GLAY_Allocator * a = glay_allocator_default();
  GMARK_CSS_Flow flow = Horizontal();
  GLAY_Fragment * f = Leaf(nullptr, 1, 1);
  EXPECT_EQ(glay_fragment_table(f), nullptr);
  EXPECT_EQ(glay_fragment_table(nullptr), nullptr);
  glay_fragment_unref(f);
  auto record = [&](bool collapsed) {
    struct Block {
      GLAY_FragmentTable table;
      GLAY_TableBorderPiece piece;
    };
    Block * b = static_cast<Block *>(a->malloc_fn(a->ctx, sizeof(Block)));
    std::memset(b, 0, sizeof *b);
    b->table.collapsed = collapsed;
    b->table.borders = &b->piece;
    b->table.border_count = 1;
    b->piece.box = Box(1);
    b->piece.side = GMARK_CSS_SIDE_LEFT;
    return &b->table;
  };
  for (bool finish : {true, false}) {
    GLAY_FragmentBuilder * b = nullptr;
    ASSERT_EQ(glay_fragment_builder_create(a, Box(0), &flow, &b, nullptr), GLAY_OK);
    glay__fragment_builder_set_table(b, record(false));
    glay__fragment_builder_set_table(b, record(true));
    if (!finish) {
      glay_fragment_builder_discard(b);
      continue;
    }
    ASSERT_EQ(glay_fragment_builder_finish(b, &f, nullptr), GLAY_OK);
    const GLAY_FragmentTable * t = glay_fragment_table(f);
    ASSERT_NE(t, nullptr);
    EXPECT_TRUE(t->collapsed);
    ASSERT_EQ(t->border_count, 1u);
    EXPECT_EQ(t->borders[0].box, Box(1));
    EXPECT_EQ(t->borders[0].side, GMARK_CSS_SIDE_LEFT);
    EXPECT_EQ(t->cell_count, 0u);
    glay_fragment_unref(f);
  }
}

// A math box's ink and italic correction reach its parent through its layout, and the correction through its measure too.
TEST(LayoutResult, KeepsWhatAMathBoxSaysOfItself) {
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  GLAY_Dependencies deps;
  glay_deps_init(&deps);
  GLAY_Fragment * f = Leaf(nullptr, 1, 1);
  GLAY_LayoutOutputs out{};
  GLAY_LayoutResult * r = nullptr;
  ASSERT_EQ(glay_layout_result_create(nullptr, f, &out, &deps, &key, &r, nullptr), GLAY_OK);
  EXPECT_FALSE(glay_layout_result_outputs(r)->math.has_ink);
  EXPECT_FALSE(glay_layout_result_outputs(r)->math.resized);
  EXPECT_EQ(glay_unit_to_raw(glay_layout_result_outputs(r)->math.italic_correction), 0);
  glay_layout_result_unref(r);
  out.math = {true, U(7), U(-2), U(3), true};
  ASSERT_EQ(glay_layout_result_create(nullptr, f, &out, &deps, &key, &r, nullptr), GLAY_OK);
  const GLAY_MathMetrics & m = glay_layout_result_outputs(r)->math;
  EXPECT_TRUE(m.has_ink);
  EXPECT_EQ(glay_unit_to_raw(m.ink_ascent), 7 * 64);
  EXPECT_EQ(glay_unit_to_raw(m.ink_descent), -2 * 64);
  EXPECT_EQ(glay_unit_to_raw(m.italic_correction), 3 * 64);
  EXPECT_TRUE(m.resized);
  glay_layout_result_unref(r);
  glay_fragment_unref(f);
}

// Results the tree keeps that were made for one space hold one copy of it: a long document has many boxes asked alike. A
// space that differs, in the space or in its environment, keeps its own.
TEST(LayoutResult, ResultsForOneSpaceHoldOneCopyOfIt) {
  Counter & c = Fresh();
  static const GLAY_Mode mode = {"none", nullptr, nullptr, nullptr};
  GLAY_BoxTree * tree = nullptr;
  ASSERT_EQ(glay_box_tree_create(&kCounting, nullptr, &tree, nullptr), GLAY_OK);
  glay__box_tree_set_caching(tree, true);
  GLAY_Box * box[6] = {};
  for (int i = 0; i < 6; i++) {
    GLAY_BoxInit init{};
    static const int styles[6] = {};
    init.node = &styles[i];
    init.style = &styles[i];
    init.mode = &mode;
    ASSERT_EQ(glay_box_tree_append(tree, i ? box[0] : nullptr, &init, &box[i], nullptr), GLAY_OK);
  }
  GLAY_Environment env{};
  env.viewport_width = U(800);
  GLAY_Environment other = env;
  other.viewport_width = U(600);
  GLAY_ConstraintSpace space;
  glay_space_init(&space);
  space.available_inline = {GLAY_SIZE_DEFINITE, U(100)};
  space.environment = &env;
  GLAY_ConstraintSpace wider = space, elsewhere = space;
  wider.available_inline = {GLAY_SIZE_DEFINITE, U(101)};
  elsewhere.environment = &other;
  const GLAY_ConstraintSpace * spaces[4] = {&space, &space, &wider, &elsewhere};
  GLAY_Dependencies deps;
  glay_deps_init(&deps);
  GLAY_Fragment * f = Leaf(&kCounting, 1, 1);
  GLAY_LayoutResult * r[4] = {};
  GLAY_MeasureResult * m[4] = {};
  for (int i = 0; i < 4; i++) {
    ASSERT_EQ(glay_layout_result_create(&kCounting, f, nullptr, &deps, spaces[i], &r[i], nullptr), GLAY_OK);
    ASSERT_EQ(glay_measure_result_create(&kCounting, U(1), U(2), false, &deps, spaces[i], &m[i], nullptr), GLAY_OK);
    glay__box_cache_store(box[1 + i], r[i]);
    glay__box_measure_store(box[1 + i], m[i]);
  }
  EXPECT_EQ(glay_layout_result_key(r[0]), glay_layout_result_key(r[1]));
  EXPECT_EQ(glay_measure_result_key(m[0]), glay_measure_result_key(m[1]));
  EXPECT_EQ(glay_layout_result_key(r[0]), glay_measure_result_key(m[0]));
  EXPECT_NE(glay_layout_result_key(r[0]), glay_layout_result_key(r[2]));
  EXPECT_NE(glay_layout_result_key(r[0]), glay_layout_result_key(r[3]));
  EXPECT_EQ(Raw(glay_layout_result_key(r[2])->available_inline.value), Raw(U(101)));
  EXPECT_EQ(Raw(glay_layout_result_key(r[3])->environment->viewport_width), Raw(U(600)));
  for (int i = 0; i < 4; i++) {
    glay_layout_result_unref(r[i]);
    glay_measure_result_unref(m[i]);
  }
  glay_fragment_unref(f);
  glay_box_tree_destroy(tree);
  EXPECT_EQ(c.live, 0);
}

// A result keeps the best break it was given, and refuses a shortage of nothing.
TEST(LayoutResult, KeepsWhatItSaysOfBreaks) {
  Counter & c = Fresh();
  GLAY_Fragment * f = Leaf(&kCounting, 1, 1);
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  GLAY_LayoutOutputs out{};
  GLAY_LayoutResult * r = nullptr;
  GLAY_Error e{};
  out.has_shortage = true;
  EXPECT_EQ(glay_layout_result_create(&kCounting, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "shortage");
  out.shortage = U(2);
  out.tallest_unbreakable = U(-1);
  EXPECT_EQ(glay_layout_result_create(&kCounting, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  out.tallest_unbreakable = U(9);
  ASSERT_EQ(glay_break_point_create(&kCounting, Box(0), GLAY_BREAK_BEFORE_CHILD, 1, GLAY_BREAK_APPEAL_PERFECT, nullptr, &out.best_break, nullptr), GLAY_OK);
  ASSERT_EQ(glay_layout_result_create(&kCounting, f, &out, &d, &key, &r, &e), GLAY_OK);
  glay_break_point_unref(out.best_break);
  glay_fragment_unref(f);
  EXPECT_EQ(glay_break_point_index(glay_layout_result_outputs(r)->best_break), 1u);
  EXPECT_EQ(Raw(glay_layout_result_outputs(r)->shortage), Raw(U(2)));
  glay_layout_result_unref(r);
  EXPECT_EQ(c.live, 0);
}

TEST(Fragment, KeepsWhatTheBuilderWasGiven) {
  Counter & c = Fresh();
  {
    GLAY_Fragment * kid = Leaf(&kCounting, 40, 10);
    ASSERT_NE(kid, nullptr);
    GLAY_BreakToken * t = nullptr;
    ASSERT_EQ(MakeToken(&kCounting, Box(0), U(10), nullptr, 0, nullptr, 0, &t, nullptr), GLAY_OK);
    GMARK_CSS_Flow flow = Horizontal();
    GLAY_FragmentBuilder * b = nullptr;
    ASSERT_EQ(glay_fragment_builder_create(&kCounting, Box(2), &flow, &b, nullptr), GLAY_OK);
    ASSERT_EQ(glay_fragment_builder_set_size(b, {U(200), U(30)}, nullptr), GLAY_OK);
    for (int i = 0; i < 9; i++) { // past the first growth of the child array
      ASSERT_EQ(glay_fragment_builder_add_child(b, kid, {U(i), U(2 * i)}, nullptr), GLAY_OK);
    }
    glay_fragment_builder_set_baselines(b, {true, false, U(12), U(0)});
    glay_fragment_builder_set_clamped(b, true);
    glay_fragment_builder_set_break_token(b, t);
    glay_break_token_unref(t); // the builder holds its own reference
    glay_fragment_unref(kid);  // and the builder holds the child
    GLAY_Fragment * f = nullptr;
    ASSERT_EQ(glay_fragment_builder_finish(b, &f, nullptr), GLAY_OK);
    EXPECT_EQ(glay_fragment_box(f), Box(2));
    EXPECT_EQ(Raw(glay_fragment_size(f).inline_size), Raw(U(200)));
    ASSERT_EQ(glay_fragment_child_count(f), 9u);
    EXPECT_EQ(Raw(glay_fragment_child_offset(f, 8).block_offset), Raw(U(16)));
    EXPECT_EQ(Raw(glay_fragment_child_offset(f, 9).inline_offset), 0);
    EXPECT_EQ(glay_fragment_child(f, 9), nullptr);
    EXPECT_EQ(Raw(glay_fragment_size(glay_fragment_child(f, 3)).inline_size), Raw(U(40)));
    EXPECT_TRUE(glay_fragment_baselines(f).has_first);
    EXPECT_FALSE(glay_fragment_baselines(f).has_last);
    EXPECT_EQ(Raw(glay_fragment_baselines(f).first), Raw(U(12)));
    EXPECT_TRUE(glay_fragment_clamped(f));
    EXPECT_EQ(glay_break_token_box(glay_fragment_break_token(f)), Box(0));
    // No overflow given: the fragment's own rectangle.
    GLAY_LogicalRect o = glay_fragment_overflow(f);
    EXPECT_EQ(Raw(o.size.inline_size), Raw(U(200)));
    EXPECT_EQ(Raw(o.size.block_size), Raw(U(30)));
    EXPECT_EQ(Raw(o.offset.inline_offset), 0);
    EXPECT_EQ(glay_fragment_flow(f)->writing_mode, GMARK_CSS_WRITING_MODE_HORIZONTAL_TB);
    EXPECT_EQ(glay_fragment_ref(f), f);
    glay_fragment_unref(f);
    glay_fragment_unref(f);
    glay_fragment_unref(nullptr);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(Fragment, OverflowIsKeptAndABreakTokenCanBeReplacedOrCleared) {
  Counter & c = Fresh();
  {
    GMARK_CSS_Flow flow = Horizontal();
    GLAY_FragmentBuilder * b = nullptr;
    ASSERT_EQ(glay_fragment_builder_create(&kCounting, nullptr, &flow, &b, nullptr), GLAY_OK);
    GLAY_LogicalRect o{{U(-5), U(-6)}, {U(300), U(400)}};
    ASSERT_EQ(glay_fragment_builder_set_overflow(b, o, nullptr), GLAY_OK);
    GLAY_LogicalRect bad{{U(0), U(0)}, {U(-1), U(0)}};
    EXPECT_EQ(glay_fragment_builder_set_overflow(b, bad, nullptr), GLAY_ERR_INVALID);
    GLAY_BreakToken * t1 = nullptr;
    GLAY_BreakToken * t2 = nullptr;
    MakeToken(&kCounting, Box(0), U(1), nullptr, 0, nullptr, 0, &t1, nullptr);
    MakeToken(&kCounting, Box(0), U(2), nullptr, 0, nullptr, 0, &t2, nullptr);
    glay_fragment_builder_set_break_token(b, t1);
    glay_fragment_builder_set_break_token(b, t2); // t1's reference is dropped
    glay_fragment_builder_set_break_token(b, nullptr);
    glay_break_token_unref(t1);
    glay_break_token_unref(t2);
    GLAY_Fragment * f = nullptr;
    ASSERT_EQ(glay_fragment_builder_finish(b, &f, nullptr), GLAY_OK);
    EXPECT_EQ(glay_fragment_box(f), nullptr);
    EXPECT_EQ(glay_fragment_break_token(f), nullptr);
    EXPECT_EQ(Raw(glay_fragment_overflow(f).offset.block_offset), Raw(U(-6)));
    EXPECT_EQ(Raw(glay_fragment_overflow(f).size.block_size), Raw(U(400)));
    glay_fragment_unref(f);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(Fragment, SizeInAnOrthogonalFlowSwapsTheAxes) {
  GLAY_Fragment * f = Leaf(nullptr, 100, 20, VerticalRl());
  ASSERT_NE(f, nullptr);
  GMARK_CSS_Flow h = Horizontal();
  GMARK_CSS_Flow v = VerticalRl();
  GMARK_CSS_Flow lr = v;
  lr.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_LR;
  EXPECT_EQ(Raw(glay_fragment_size_in(f, &h).inline_size), Raw(U(20)));
  EXPECT_EQ(Raw(glay_fragment_size_in(f, &h).block_size), Raw(U(100)));
  EXPECT_EQ(Raw(glay_fragment_size_in(f, &v).inline_size), Raw(U(100)));
  EXPECT_EQ(Raw(glay_fragment_size_in(f, &lr).inline_size), Raw(U(100))); // both vertical: not orthogonal
  glay_fragment_unref(f);
}

TEST(Fragment, BuilderRefusesBadInputAndDiscardReleasesEverything) {
  GMARK_CSS_Flow flow = Horizontal();
  GLAY_FragmentBuilder * b = nullptr;
  EXPECT_EQ(glay_fragment_builder_create(nullptr, nullptr, &flow, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_builder_create(nullptr, nullptr, nullptr, &b, nullptr), GLAY_ERR_INVALID);
  GMARK_CSS_Flow bad = flow;
  bad.direction = (GMARK_CSS_Direction)7;
  EXPECT_EQ(glay_fragment_builder_create(nullptr, nullptr, &bad, &b, nullptr), GLAY_ERR_INVALID);
  Counter & c = Fresh();
  {
    GLAY_Fragment * kid = Leaf(&kCounting, 1, 1);
    GLAY_BreakToken * t = nullptr;
    MakeToken(&kCounting, Box(0), U(0), nullptr, 0, nullptr, 0, &t, nullptr);
    ASSERT_EQ(glay_fragment_builder_create(&kCounting, nullptr, &flow, &b, nullptr), GLAY_OK);
    EXPECT_EQ(glay_fragment_builder_set_size(b, {U(-1), U(0)}, nullptr), GLAY_ERR_INVALID);
    EXPECT_EQ(glay_fragment_builder_set_size(b, {U(0), U(-1)}, nullptr), GLAY_ERR_INVALID);
    EXPECT_EQ(glay_fragment_builder_add_child(b, nullptr, {U(0), U(0)}, nullptr), GLAY_ERR_INVALID);
    glay_fragment_builder_add_child(b, kid, {U(0), U(0)}, nullptr);
    glay_fragment_builder_set_break_token(b, t);
    glay_fragment_unref(kid);
    glay_break_token_unref(t);
    glay_fragment_builder_discard(b);
    glay_fragment_builder_discard(nullptr);
    // finish with nowhere to put the fragment still frees the builder
    ASSERT_EQ(glay_fragment_builder_create(&kCounting, nullptr, &flow, &b, nullptr), GLAY_OK);
    EXPECT_EQ(glay_fragment_builder_finish(b, nullptr, nullptr), GLAY_ERR_INVALID);
    GLAY_Fragment * f = nullptr;
    EXPECT_EQ(glay_fragment_builder_finish(nullptr, &f, nullptr), GLAY_ERR_INVALID);
  }
  EXPECT_EQ(c.live, 0);
}

// Every allocation of building a parent with children and sealing it, refused in turn: each
// failure is reported, and nothing is left allocated.
TEST(Fragment, EveryAllocationRefusedInTurnLeaksNothing) {
  Counter & c = Fresh();
  int completed = 0;
  for (int64_t n = 0; n < 64 && !completed; n++) {
    Fresh();
    GLAY_Fragment * kid = Leaf(&kCounting, 3, 3);
    ASSERT_NE(kid, nullptr);
    c.calls = 0;
    c.fail_at = n;
    GMARK_CSS_Flow flow = Horizontal();
    GLAY_FragmentBuilder * b = nullptr;
    GLAY_Result r = glay_fragment_builder_create(&kCounting, nullptr, &flow, &b, nullptr);
    for (int i = 0; r == GLAY_OK && i < 6; i++) {
      r = glay_fragment_builder_add_child(b, kid, {U(i), U(0)}, nullptr);
    }
    GLAY_Fragment * f = nullptr;
    if (r == GLAY_OK) {
      r = glay_fragment_builder_finish(b, &f, nullptr);
    }
    else if (b) {
      glay_fragment_builder_discard(b);
    }
    if (r == GLAY_OK) {
      completed = 1;
      glay_fragment_unref(f);
    }
    else {
      EXPECT_EQ(r, GLAY_ERR_OOM) << n;
    }
    glay_fragment_unref(kid);
    EXPECT_EQ(c.live, 0) << "refused allocation " << n;
  }
  EXPECT_TRUE(completed) << "no refusal count let the build finish";
}

const size_t kDepth = 1000000;

GLAY_Fragment * Chain(size_t depth) {
  GLAY_Fragment * f = Leaf(&kCounting, 1, 1);
  GMARK_CSS_Flow flow = Horizontal();
  for (size_t i = 1; f && i < depth; i++) {
    GLAY_FragmentBuilder * b = nullptr;
    if (glay_fragment_builder_create(&kCounting, nullptr, &flow, &b, nullptr) != GLAY_OK) return nullptr;
    glay_fragment_builder_add_child(b, f, {U(0), U(0)}, nullptr);
    glay_fragment_unref(f);
    f = nullptr;
    if (glay_fragment_builder_finish(b, &f, nullptr) != GLAY_OK) return nullptr;
  }
  return f;
}

size_t RecursiveDepth(const GLAY_Fragment * f) {
  return glay_fragment_child_count(f) ? 1 + RecursiveDepth(glay_fragment_child(f, 0)) : 1;
}

TEST(Fragment, AMillionDeepChainIsFreedOnA256KiBCStack) {
  bool ok = RunOnSmallStack(256 * 1024, [] {
    Counter & c = Fresh();
    GLAY_Fragment * f = Chain(kDepth);
    if (!f) return false;
    glay_fragment_unref(f);
    return c.live == 0;
  });
  EXPECT_TRUE(ok);
}

TEST(Fragment, ARecursiveWalkOfTheSameChainCrashesThereSoTheLimitBinds) {
  volatile size_t sink = 0;
  bool ok = RunOnSmallStack(256 * 1024, [&] {
    Fresh();
    GLAY_Fragment * f = Chain(kDepth);
    if (!f) return false;
    sink = RecursiveDepth(f);
    return sink == kDepth;
  });
  EXPECT_FALSE(ok) << "the control finished: the stack limit is not binding, so the test above proves nothing";
}

TEST(BreakToken, AMillionDeepChainIsFreedOnA256KiBCStack) {
  bool ok = RunOnSmallStack(256 * 1024, [] {
    Counter & c = Fresh();
    GLAY_BreakToken * t = nullptr;
    if (MakeToken(&kCounting, Box(0), U(0), nullptr, 0, nullptr, 0, &t, nullptr) != GLAY_OK) return false;
    for (size_t i = 1; i < kDepth; i++) {
      GLAY_BreakToken * p = nullptr;
      if (MakeToken(&kCounting, Box(0), U(0), nullptr, 0, &t, 1, &p, nullptr) != GLAY_OK) return false;
      glay_break_token_unref(t);
      t = p;
    }
    glay_break_token_unref(t);
    return c.live == 0;
  });
  EXPECT_TRUE(ok);
}

GLAY_OutOfFlow Oof(const GLAY_Box * box, GLAY_Unit inline_offset, GLAY_Unit block_offset) {
  GLAY_OutOfFlow o{};
  o.box = box;
  o.static_rect.offset = {inline_offset, block_offset};
  return o;
}

GLAY_ConstraintSpace Space(int inline_px) {
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  s.available_inline = {GLAY_SIZE_DEFINITE, U(inline_px)};
  return s;
}

TEST(LayoutResult, KeepsTheOutputsAndOwnsItsKey) {
  Counter & c = Fresh();
  {
    GLAY_Fragment * f = Leaf(&kCounting, 10, 10);
    GLAY_Exclusion ex{{{U(0), U(0)}, {U(5), U(50)}}, GLAY_EXCLUSION_INLINE_START, nullptr, false};
    GLAY_ExclusionSpace * floats = nullptr;
    GLAY_ExclusionSpace * incoming = nullptr;
    const auto before = c.live;
    glay_exclusions_create(&kCounting, &ex, 1, &floats, nullptr);
    const auto one_space = c.live - before; // a space is a tree: several allocations
    glay_exclusions_create(&kCounting, &ex, 1, &incoming, nullptr);
    GLAY_OutOfFlow oof[2] = {Oof(Box(1), U(3), U(4)), Oof(Box(2), U(5), U(6))};
    GLAY_LayoutOutputs out{};
    out.out_of_flow = oof;
    out.out_of_flow_count = 2;
    out.exclusions = floats;
    glay_margin_strut_append(&out.end_margin_strut, U(8));
    out.collapsed_through = true;
    GLAY_Environment env{1, U(800), U(600), U(0), U(0), 0, nullptr, 0, U(0), U(0), false, false};
    GLAY_ConstraintSpace key = Space(500);
    key.exclusions = incoming;
    key.environment = &env;
    GLAY_Dependencies d;
    glay_deps_init(&d);
    glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(400), U(600));
    glay_deps_exact(&d, GLAY_FIELD_ENVIRONMENT, U(0));
    glay_deps_exact(&d, GLAY_FIELD_EXCLUSIONS, U(0));
    GLAY_LayoutResult * r = nullptr;
    ASSERT_EQ(glay_layout_result_create(&kCounting, f, &out, &d, &key, &r, nullptr), GLAY_OK);
    // The caller's copies may go: the result holds what it needs.
    glay_fragment_unref(f);
    glay_exclusions_unref(floats);
    glay_exclusions_unref(incoming);
    // Live now: the fragment, both exclusion spaces, the result and its key, each held by the result alone.
    EXPECT_EQ(c.live, 3 + 2 * one_space);
    oof[0].box = Box(3);
    env.viewport_width = U(1);
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(r);
    ASSERT_EQ(o->out_of_flow_count, 2u);
    EXPECT_EQ(o->out_of_flow[0].box, Box(1));
    EXPECT_EQ(Raw(o->out_of_flow[1].static_rect.offset.block_offset), Raw(U(6)));
    EXPECT_EQ(glay_exclusions_count(o->exclusions), 1u);
    EXPECT_EQ(Raw(glay_margin_strut_sum(&o->end_margin_strut)), Raw(U(8)));
    EXPECT_TRUE(o->collapsed_through);
    EXPECT_EQ(Raw(glay_fragment_size(glay_layout_result_fragment(r)).block_size), Raw(U(10)));
    EXPECT_TRUE(glay_deps_has(glay_layout_result_deps(r), GLAY_FIELD_ENVIRONMENT));
    const GLAY_ConstraintSpace * k = glay_layout_result_key(r);
    EXPECT_EQ(Raw(k->environment->viewport_width), Raw(U(800)));
    EXPECT_EQ(glay_exclusions_count(k->exclusions), 1u);
    // The key admits a space inside the interval with the same environment and floats.
    GLAY_Environment env2{1, U(800), U(600), U(0), U(0), 0, nullptr, 0, U(0), U(0), false, false};
    GLAY_ExclusionSpace * same = nullptr;
    glay_exclusions_create(&kCounting, &ex, 1, &same, nullptr);
    GLAY_ConstraintSpace s = Space(450);
    s.environment = &env2;
    s.exclusions = same;
    EXPECT_TRUE(glay_layout_result_admits(r, &s));
    s.available_inline.value = U(601);
    EXPECT_FALSE(glay_layout_result_admits(r, &s));
    s.available_inline.value = U(450);
    env2.viewport_height = U(601);
    EXPECT_FALSE(glay_layout_result_admits(r, &s));
    glay_exclusions_unref(same);
    EXPECT_EQ(glay_layout_result_ref(r), r);
    glay_layout_result_unref(r);
    glay_layout_result_unref(r);
    glay_layout_result_unref(nullptr);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(LayoutResult, RefusesAnUnderReportAndBadOutputs) {
  GLAY_Fragment * f = Leaf(nullptr, 1, 1);
  GLAY_ConstraintSpace key = Space(500);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(0), U(100)); // does not hold 500
  GLAY_LayoutResult * r = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_layout_result_create(nullptr, f, nullptr, &d, &key, &r, &e), GLAY_ERR_INTERNAL);
  EXPECT_STREQ(e.field, "available_inline");
  glay_deps_init(&d);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, nullptr, nullptr, &key, &r, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, nullptr, &d, nullptr, &r, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_layout_result_create(nullptr, nullptr, nullptr, &d, &key, &r, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, nullptr, &d, &key, nullptr, nullptr), GLAY_ERR_INVALID);
  GLAY_ConstraintSpace badkey = key;
  badkey.size = 0;
  EXPECT_EQ(glay_layout_result_create(nullptr, f, nullptr, &d, &badkey, &r, nullptr), GLAY_ERR_INVALID);
  GLAY_LayoutOutputs out{};
  out.out_of_flow_count = 1;
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "out_of_flow");
  GLAY_OutOfFlow nobox = Oof(nullptr, U(0), U(0));
  out.out_of_flow = &nobox;
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  out = GLAY_LayoutOutputs{};
  out.end_margin_strut.negative = U(3);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "end_margin_strut");
  out.end_margin_strut = GLAY_MarginStrut{};
  out.end_margin_strut.positive = U(-3);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "end_margin_strut");
  out = GLAY_LayoutOutputs{};
  out.start_margin_strut.negative = U(3);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "start_margin_strut");
  out.start_margin_strut = GLAY_MarginStrut{};
  out.start_margin_strut.positive = U(-3);
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "start_margin_strut");
  // The control: the same outputs with both struts in range are accepted.
  out.start_margin_strut.positive = U(3);
  out.start_margin_strut.negative = U(-2);
  out.end_margin_strut.positive = U(4);
  out.end_margin_strut.negative = U(-1);
  ASSERT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_OK);
  EXPECT_EQ(Raw(glay_margin_strut_sum(&glay_layout_result_outputs(r)->start_margin_strut)), Raw(U(1)));
  glay_layout_result_unref(r);
  // No outputs is no outputs.
  ASSERT_EQ(glay_layout_result_create(nullptr, f, nullptr, &d, &key, &r, nullptr), GLAY_OK);
  EXPECT_EQ(glay_layout_result_outputs(r)->out_of_flow, nullptr);
  EXPECT_EQ(glay_layout_result_outputs(r)->exclusions, nullptr);
  glay_layout_result_unref(r);
  glay_fragment_unref(f);
}

// What a layout refused once geometry was known (GLAY_LayoutRefusal) is copied into the result, after its out-of-flow
// list, and a list without a box, a feature or a step is refused.
TEST(LayoutResult, KeepsItsRefusalsAndRefusesBadOnes) {
  GLAY_Fragment * f = Leaf(nullptr, 1, 1);
  GLAY_ConstraintSpace key = Space(500);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  GLAY_LayoutResult * r = nullptr;
  GLAY_Error e{};
  GLAY_OutOfFlow oof[3] = {Oof(Box(1), U(1), U(2)), Oof(Box(2), U(3), U(4)), Oof(Box(3), U(5), U(6))};
  GLAY_LayoutRefusal refusals[2] = {{Box(0), "feature a", "1b"}, {Box(1), "feature b", "7.B1"}};
  GLAY_LayoutOutputs out{};
  out.out_of_flow = oof;
  out.out_of_flow_count = 3;
  out.refusals = refusals;
  out.refusal_count = 2;
  ASSERT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_OK);
  refusals[0].box = Box(2);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(r);
  ASSERT_EQ(o->refusal_count, 2u);
  ASSERT_NE(o->refusals, refusals);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(o->refusals) % alignof(GLAY_LayoutRefusal), 0u);
  EXPECT_EQ(o->refusals[0].box, Box(0));
  EXPECT_STREQ(o->refusals[1].feature, "feature b");
  EXPECT_STREQ(o->refusals[1].step, "7.B1");
  EXPECT_EQ(o->out_of_flow[2].box, Box(3));
  glay_layout_result_unref(r);
  // None is none.
  out.refusal_count = 0;
  ASSERT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_OK);
  EXPECT_EQ(glay_layout_result_outputs(r)->refusals, nullptr);
  glay_layout_result_unref(r);
  // A count with no list, and a refusal missing each of its parts.
  out.refusals = nullptr;
  out.refusal_count = 1;
  EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "refusals");
  GLAY_LayoutRefusal bad[3] = {{nullptr, "f", "1b"}, {Box(1), nullptr, "1b"}, {Box(1), "f", nullptr}};
  for (GLAY_LayoutRefusal & b : bad) {
    out.refusals = &b;
    e = GLAY_Error{};
    EXPECT_EQ(glay_layout_result_create(nullptr, f, &out, &d, &key, &r, &e), GLAY_ERR_INVALID);
    EXPECT_STREQ(e.field, "refusals");
  }
  glay_fragment_unref(f);
}

TEST(LayoutResult, EveryAllocationRefusedInTurnLeaksNothing) {
  Counter & c = Fresh();
  for (int64_t n = 0; n < 3; n++) { // the result, then its key, then neither refused
    Fresh();
    GLAY_Fragment * f = Leaf(&kCounting, 1, 1);
    c.calls = 0;
    c.fail_at = n;
    GLAY_ConstraintSpace key = Space(1);
    GLAY_Dependencies d;
    glay_deps_init(&d);
    GLAY_LayoutResult * r = nullptr;
    GLAY_Result st = glay_layout_result_create(&kCounting, f, nullptr, &d, &key, &r, nullptr);
    if (n < 2) {
      EXPECT_EQ(st, GLAY_ERR_OOM);
    }
    else {
      ASSERT_EQ(st, GLAY_OK);
      glay_layout_result_unref(r);
    }
    GLAY_MeasureResult * m = nullptr;
    c.calls = 0;
    st = glay_measure_result_create(&kCounting, U(1), U(2), false, &d, &key, &m, nullptr);
    if (n < 2) {
      EXPECT_EQ(st, GLAY_ERR_OOM);
    }
    else {
      ASSERT_EQ(st, GLAY_OK);
      glay_measure_result_unref(m);
    }
    glay_fragment_unref(f);
    EXPECT_EQ(c.live, 0) << n;
  }
}

TEST(MeasureResult, KeepsItsSizesAndKeyAndRefusesCrossedSizes) {
  GLAY_ConstraintSpace key = Space(300);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_PERCENT_INLINE, U(0));
  GLAY_MeasureResult * m = nullptr;
  ASSERT_EQ(glay_measure_result_create(nullptr, U(20), U(90), true, &d, &key, &m, nullptr), GLAY_OK);
  EXPECT_EQ(Raw(glay_measure_result_min_content(m)), Raw(U(20)));
  EXPECT_EQ(Raw(glay_measure_result_max_content(m)), Raw(U(90)));
  EXPECT_TRUE(glay_measure_result_clamped(m));
  EXPECT_TRUE(glay_deps_has(glay_measure_result_deps(m), GLAY_FIELD_PERCENT_INLINE));
  EXPECT_EQ(Raw(glay_measure_result_key(m)->available_inline.value), Raw(U(300)));
  GLAY_ConstraintSpace s = Space(301); // the measure never read the available size
  EXPECT_TRUE(glay_measure_result_admits(m, &s));
  s.percent_inline = {GLAY_SIZE_DEFINITE, U(10)};
  EXPECT_FALSE(glay_measure_result_admits(m, &s));
  EXPECT_EQ(glay_measure_result_ref(m), m);
  glay_measure_result_unref(m);
  glay_measure_result_unref(m);
  glay_measure_result_unref(nullptr);
  EXPECT_EQ(glay_measure_result_create(nullptr, U(20), U(19), false, &d, &key, &m, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_measure_result_create(nullptr, U(-1), U(0), false, &d, &key, &m, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_measure_result_create(nullptr, U(0), U(0), false, &d, &key, nullptr, nullptr), GLAY_ERR_INVALID);
  ASSERT_EQ(glay_measure_result_create(nullptr, U(5), U(5), false, &d, &key, &m, nullptr), GLAY_OK);
  glay_measure_result_unref(m);
  glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(0), U(1));
  EXPECT_EQ(glay_measure_result_create(nullptr, U(0), U(0), false, &d, &key, &m, nullptr), GLAY_ERR_INTERNAL);
}

// The pinned CSS Sizing 4: min(max-content, max(min-content, stretch-fit)).
TEST(FitContent, FollowsThePinnedFormula) {
  GLAY_Unit mn = U(50);
  GLAY_Unit mx = U(200);
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_DEFINITE, U(120)})), Raw(U(120)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_DEFINITE, U(30)})), Raw(U(50)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_DEFINITE, U(500)})), Raw(U(200)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_DEFINITE, U(50)})), Raw(U(50)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_DEFINITE, U(200)})), Raw(U(200)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_MIN_CONTENT, U(999)})), Raw(U(50)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_MAX_CONTENT, U(0)})), Raw(U(200)));
  EXPECT_EQ(Raw(glay_fit_content(mn, mx, {GLAY_SIZE_INDEFINITE, U(0)})), Raw(U(200)));
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
