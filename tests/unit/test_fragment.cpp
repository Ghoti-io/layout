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

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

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
    ASSERT_EQ(glay_break_token_create(&kCounting, Box(1), U(5), nullptr, 0, nullptr, 0, &kid, nullptr), GLAY_OK);
    uint32_t resume[2] = {1234, 7}; // a byte and a line count, say
    GLAY_BreakToken * t = nullptr;
    ASSERT_EQ(glay_break_token_create(&kCounting, Box(0), U(300), resume, sizeof(resume), &kid, 1, &t, nullptr), GLAY_OK);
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
  EXPECT_EQ(glay_break_token_create(nullptr, nullptr, U(0), nullptr, 0, nullptr, 0, &t, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_token_create(nullptr, Box(0), U(0), nullptr, 0, nullptr, 0, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_token_create(nullptr, Box(0), U(-1), nullptr, 0, nullptr, 0, &t, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_token_create(nullptr, Box(0), U(0), nullptr, 4, nullptr, 0, &t, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_break_token_create(nullptr, Box(0), U(0), &x, 4, nullptr, 1, &t, nullptr), GLAY_ERR_INVALID);
  GLAY_Error e{};
  EXPECT_EQ(glay_break_token_create(nullptr, Box(0), U(0), nullptr, 0, &null_kid, 1, &t, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "children");
  Counter & c = Fresh();
  c.fail_at = 0;
  EXPECT_EQ(glay_break_token_create(&kCounting, Box(0), U(0), &x, 4, nullptr, 0, &t, &e), GLAY_ERR_OOM);
  EXPECT_EQ(c.live, 0);
}

TEST(Fragment, KeepsWhatTheBuilderWasGiven) {
  Counter & c = Fresh();
  {
    GLAY_Fragment * kid = Leaf(&kCounting, 40, 10);
    ASSERT_NE(kid, nullptr);
    GLAY_BreakToken * t = nullptr;
    ASSERT_EQ(glay_break_token_create(&kCounting, Box(0), U(10), nullptr, 0, nullptr, 0, &t, nullptr), GLAY_OK);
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
    glay_break_token_create(&kCounting, Box(0), U(1), nullptr, 0, nullptr, 0, &t1, nullptr);
    glay_break_token_create(&kCounting, Box(0), U(2), nullptr, 0, nullptr, 0, &t2, nullptr);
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
    glay_break_token_create(&kCounting, Box(0), U(0), nullptr, 0, nullptr, 0, &t, nullptr);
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

template <class F> bool RunOnSmallStack(size_t stack, F body) {
  pid_t pid = fork();
  if (pid == 0) {
    struct rlimit rl;
    rl.rlim_cur = rl.rlim_max = stack;
    if (setrlimit(RLIMIT_STACK, &rl) != 0) _exit(3);
    _exit(body() ? 0 : 1);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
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
    if (glay_break_token_create(&kCounting, Box(0), U(0), nullptr, 0, nullptr, 0, &t, nullptr) != GLAY_OK) return false;
    for (size_t i = 1; i < kDepth; i++) {
      GLAY_BreakToken * p = nullptr;
      if (glay_break_token_create(&kCounting, Box(0), U(0), nullptr, 0, &t, 1, &p, nullptr) != GLAY_OK) return false;
      glay_break_token_unref(t);
      t = p;
    }
    glay_break_token_unref(t);
    return c.live == 0;
  });
  EXPECT_TRUE(ok);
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
    GLAY_Exclusion ex{{{U(0), U(0)}, {U(5), U(50)}}, GLAY_EXCLUSION_INLINE_START};
    GLAY_ExclusionSpace * floats = nullptr;
    GLAY_ExclusionSpace * incoming = nullptr;
    glay_exclusions_create(&kCounting, &ex, 1, &floats, nullptr);
    glay_exclusions_create(&kCounting, &ex, 1, &incoming, nullptr);
    GLAY_OutOfFlow oof[2] = {{Box(1), {U(3), U(4)}}, {Box(2), {U(5), U(6)}}};
    GLAY_LayoutOutputs out{};
    out.out_of_flow = oof;
    out.out_of_flow_count = 2;
    out.exclusions = floats;
    glay_margin_strut_append(&out.end_margin_strut, U(8));
    out.collapsed_through = true;
    GLAY_Environment env{1, U(800), U(600), U(0), U(0), 0, nullptr, 0};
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
    // Live now: the fragment, both exclusion spaces and the result, each held by the result alone.
    EXPECT_EQ(c.live, 4);
    oof[0].box = Box(3);
    env.viewport_width = U(1);
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(r);
    ASSERT_EQ(o->out_of_flow_count, 2u);
    EXPECT_EQ(o->out_of_flow[0].box, Box(1));
    EXPECT_EQ(Raw(o->out_of_flow[1].static_position.block_offset), Raw(U(6)));
    EXPECT_EQ(glay_exclusions_count(o->exclusions), 1u);
    EXPECT_EQ(Raw(glay_margin_strut_sum(&o->end_margin_strut)), Raw(U(8)));
    EXPECT_TRUE(o->collapsed_through);
    EXPECT_EQ(Raw(glay_fragment_size(glay_layout_result_fragment(r)).block_size), Raw(U(10)));
    EXPECT_TRUE(glay_deps_has(glay_layout_result_deps(r), GLAY_FIELD_ENVIRONMENT));
    const GLAY_ConstraintSpace * k = glay_layout_result_key(r);
    EXPECT_EQ(Raw(k->environment->viewport_width), Raw(U(800)));
    EXPECT_EQ(glay_exclusions_count(k->exclusions), 1u);
    // The key admits a space inside the interval with the same environment and floats.
    GLAY_Environment env2{1, U(800), U(600), U(0), U(0), 0, nullptr, 0};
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
  GLAY_OutOfFlow nobox{nullptr, {U(0), U(0)}};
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
  GLAY_OutOfFlow oof[3] = {{Box(1), {U(1), U(2)}}, {Box(2), {U(3), U(4)}}, {Box(3), {U(5), U(6)}}};
  GLAY_LayoutRefusal refusals[2] = {{Box(0), "feature a", "1b"}, {Box(1), "feature b", "7"}};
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
  EXPECT_STREQ(o->refusals[1].step, "7");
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
  for (int64_t n = 0; n < 2; n++) {
    Fresh();
    GLAY_Fragment * f = Leaf(&kCounting, 1, 1);
    c.calls = 0;
    c.fail_at = n;
    GLAY_ConstraintSpace key = Space(1);
    GLAY_Dependencies d;
    glay_deps_init(&d);
    GLAY_LayoutResult * r = nullptr;
    GLAY_Result st = glay_layout_result_create(&kCounting, f, nullptr, &d, &key, &r, nullptr);
    if (n == 0) {
      EXPECT_EQ(st, GLAY_ERR_OOM);
    }
    else {
      ASSERT_EQ(st, GLAY_OK);
      glay_layout_result_unref(r);
    }
    GLAY_MeasureResult * m = nullptr;
    c.calls = 0;
    st = glay_measure_result_create(&kCounting, U(1), U(2), false, &d, &key, &m, nullptr);
    if (n == 0) {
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
