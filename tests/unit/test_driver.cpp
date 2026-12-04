/**
 * @file
 *
 * The explicit-stack driver: answers routed between frames, the depth limit, the failure paths
 * (a step's error, every allocation refused in turn) freeing what the modes held, and a tree a
 * million deep run on a 256 KiB C stack, which a recursive mode cannot do.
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
#include <vector>

namespace {

// A node has children and a value; the toy mode returns value + the sum of its children's results,
// stepping through the children with `state`, and keeps a heap `local` (the running sum) that it
// must free on every path.
struct Node {
  int64_t value;
  std::vector<Node *> kids;
};

struct Counts {
  int64_t locals_live = 0;
  int64_t released = 0;
  int64_t fail_at_value = -1; // a step on the node with this value returns GLAY_ERR_CORRUPT
};

GLAY_Result Step(void * ctx, GLAY_Frame * f, GLAY_Step * out, GLAY_Error * error) {
  Counts * c = (Counts *)ctx;
  Node * n = (Node *)f->node;
  if (n->value == c->fail_at_value && f->state == 0) {
    if (error) {
      error->result = GLAY_ERR_CORRUPT;
      error->message = "planted";
      error->field = nullptr;
    }
    return GLAY_ERR_CORRUPT;
  }
  if (!f->local) {
    f->local = calloc(1, sizeof(int64_t));
    c->locals_live++;
  }
  int64_t * sum = (int64_t *)f->local;
  if (f->state > 0) {
    *sum += (int64_t)(intptr_t)f->answer;
  }
  if (f->state < n->kids.size()) {
    out->kind = GLAY_STEP_CALL;
    out->node = n->kids[f->state];
    out->op = GLAY_OP_LAYOUT;
    out->space = nullptr;
    f->state++;
    return GLAY_OK;
  }
  out->kind = GLAY_STEP_DONE;
  out->result = (void *)(intptr_t)(n->value + *sum);
  free(f->local);
  f->local = nullptr;
  c->locals_live--;
  return GLAY_OK;
}

void Release(void * ctx, GLAY_Frame * f) {
  Counts * c = (Counts *)ctx;
  c->released++;
  if (f->local) {
    free(f->local);
    f->local = nullptr;
    c->locals_live--;
  }
}

GLAY_DriverInterface Modes(Counts * c) {
  GLAY_DriverInterface m = {};
  m.step = Step;
  m.release = Release;
  m.ctx = c;
  return m;
}

// Chain of `depth` nodes, each with value 1, so the answer is `depth`.
std::vector<Node> Chain(size_t depth) {
  std::vector<Node> nodes(depth);
  for (size_t i = 0; i < depth; i++) {
    nodes[i].value = 1;
    if (i + 1 < depth) nodes[i].kids.push_back(&nodes[i + 1]);
  }
  return nodes;
}

int64_t RecursiveSum(Node * n) { // the shape a mode must not have
  int64_t s = n->value;
  for (Node * k : n->kids) s += RecursiveSum(k);
  return s;
}

// Counting allocator that refuses the nth request (counting from 0), or none when n < 0.
struct Counter {
  int64_t n;
  int64_t seen = 0;
  int64_t live = 0;
};
void * CMalloc(void * ctx, size_t s) { Counter * c = (Counter *)ctx; if (c->n >= 0 && c->seen++ == c->n) return nullptr; c->live++; return malloc(s ? s : 1); }
void * CCalloc(void * ctx, size_t a, size_t b) { Counter * c = (Counter *)ctx; if (c->n >= 0 && c->seen++ == c->n) return nullptr; c->live++; return calloc(a ? a : 1, b ? b : 1); }
void * CRealloc(void * ctx, void * p, size_t s) {
  Counter * c = (Counter *)ctx;
  if (c->n >= 0 && c->seen++ == c->n) return nullptr;
  if (!p) c->live++;
  return realloc(p, s ? s : 1);
}
void CFree(void * ctx, void * p) { Counter * c = (Counter *)ctx; if (p) c->live--; free(p); }
GLAY_Allocator Alloc(Counter * c) {
  GLAY_Allocator a = {};
  a.ctx = c;
  a.malloc_fn = CMalloc;
  a.calloc_fn = CCalloc;
  a.realloc_fn = CRealloc;
  a.free_fn = CFree;
  return a;
}

} // namespace

TEST(Driver, ARootThatFinishesAtOnceReturnsItsResult) {
  Counts c;
  Node n{7, {}};
  GLAY_DriverInterface m = Modes(&c);
  void * r = nullptr;
  ASSERT_EQ(glay_drive(&m, &n, GLAY_OP_LAYOUT, nullptr, nullptr, nullptr, &r, nullptr), GLAY_OK);
  EXPECT_EQ((int64_t)(intptr_t)r, 7);
  EXPECT_EQ(c.locals_live, 0);
}

TEST(Driver, AnswersReachTheParentThatAskedForThemInOrder) {
  Counts c;
  Node a{1, {}}, b{10, {}}, d{100, {}}, e{1000, {&d}};
  Node root{5, {&a, &b, &e}};
  GLAY_DriverInterface m = Modes(&c);
  void * r = nullptr;
  ASSERT_EQ(glay_drive(&m, &root, GLAY_OP_LAYOUT, nullptr, nullptr, nullptr, &r, nullptr), GLAY_OK);
  EXPECT_EQ((int64_t)(intptr_t)r, 1116);
  EXPECT_EQ(c.locals_live, 0);
  EXPECT_EQ(c.released, 0) << "release is for failures only";
}

TEST(Driver, TheDepthLimitIsExactAndReleasesEveryLiveFrame) {
  GLAY_Limits lim = {};
  lim.max_depth = 10;
  for (size_t depth : {9, 10}) {
    Counts c;
    auto nodes = Chain(depth);
    GLAY_DriverInterface m = Modes(&c);
    void * r = nullptr;
    EXPECT_EQ(glay_drive(&m, &nodes[0], GLAY_OP_LAYOUT, nullptr, &lim, nullptr, &r, nullptr), GLAY_OK) << depth;
    EXPECT_EQ((int64_t)(intptr_t)r, (int64_t)depth);
    EXPECT_EQ(c.locals_live, 0);
  }
  Counts c;
  auto nodes = Chain(11);
  GLAY_DriverInterface m = Modes(&c);
  void * r = nullptr;
  GLAY_Error err = {};
  EXPECT_EQ(glay_drive(&m, &nodes[0], GLAY_OP_LAYOUT, nullptr, &lim, nullptr, &r, &err), GLAY_ERR_LIMIT);
  EXPECT_STREQ(err.field, "max_depth");
  EXPECT_EQ(c.released, 10) << "every live frame is released";
  EXPECT_EQ(c.locals_live, 0) << "and what each held is freed";
}

TEST(Driver, AStepsErrorEndsTheRunWithTheFramesReleasedAndTheDetailKept) {
  Counts c;
  c.fail_at_value = 99;
  Node leaf{99, {}};
  Node mid{2, {&leaf}};
  Node root{1, {&mid}};
  GLAY_DriverInterface m = Modes(&c);
  void * r = nullptr;
  GLAY_Error err = {};
  EXPECT_EQ(glay_drive(&m, &root, GLAY_OP_LAYOUT, nullptr, nullptr, nullptr, &r, &err), GLAY_ERR_CORRUPT);
  EXPECT_STREQ(err.message, "planted");
  EXPECT_EQ(c.released, 3);
  EXPECT_EQ(c.locals_live, 0);
}

TEST(Driver, EveryAllocationRefusedInTurnEndsInOomWithNothingLeaked) {
  auto nodes = Chain(100); // 100 frames: the stack grows 16, 32, 64, 128
  int refused = 0;
  for (int64_t n = 0; n < 12; n++) {
    Counts c;
    Counter counter{n};
    GLAY_Allocator a = Alloc(&counter);
    GLAY_DriverInterface m = Modes(&c);
    void * r = nullptr;
    GLAY_Error err = {};
    GLAY_Result res = glay_drive(&m, &nodes[0], GLAY_OP_LAYOUT, nullptr, nullptr, &a, &r, &err);
    if (res == GLAY_ERR_OOM) {
      refused++;
      EXPECT_NE(err.message, nullptr) << n;
      if (n == 0) {
        EXPECT_EQ(c.released, 0) << "the first growth was refused: no frame was ever live";
      }
      else {
        EXPECT_GT(c.released, 0) << n;
      }
    }
    else {
      EXPECT_EQ(res, GLAY_OK) << n;
    }
    EXPECT_EQ(counter.live, 0) << "the driver leaked its stack, refused request " << n;
    EXPECT_EQ(c.locals_live, 0) << n;
  }
  EXPECT_EQ(refused, 4) << "the growth requests are the only allocations, and each was reached";
}

TEST(Driver, ABadCallIsInvalid) {
  Counts c;
  Node n{1, {}};
  GLAY_DriverInterface m = Modes(&c);
  void * r = nullptr;
  GLAY_Error err = {};
  EXPECT_EQ(glay_drive(nullptr, &n, GLAY_OP_LAYOUT, nullptr, nullptr, nullptr, &r, &err), GLAY_ERR_INVALID);
  GLAY_DriverInterface none = {};
  EXPECT_EQ(glay_drive(&none, &n, GLAY_OP_LAYOUT, nullptr, nullptr, nullptr, &r, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_drive(&m, &n, GLAY_OP_LAYOUT, nullptr, nullptr, nullptr, nullptr, nullptr), GLAY_ERR_INVALID);
  GLAY_Limits big = {};
  big.max_depth = UINT64_MAX;
  EXPECT_EQ(glay_drive(&m, &n, GLAY_OP_LAYOUT, nullptr, &big, nullptr, &r, &err), GLAY_ERR_INVALID);
  EXPECT_STREQ(err.field, "max_depth");
}

namespace {

// Run `body` in a child whose C stack is limited to `stack` bytes; true if it exited 0.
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

} // namespace

TEST(Driver, AMillionDeepTreeRunsOnA256KiBCStack) {
  const size_t depth = 1000000;
  GLAY_Limits lim = {};
  lim.max_depth = depth + 1;
  auto nodes = Chain(depth);
  bool ok = RunOnSmallStack(256 * 1024, [&] {
    Counts c;
    GLAY_DriverInterface m = Modes(&c);
    void * r = nullptr;
    if (glay_drive(&m, &nodes[0], GLAY_OP_LAYOUT, nullptr, &lim, nullptr, &r, nullptr) != GLAY_OK) return false;
    return (int64_t)(intptr_t)r == (int64_t)depth && c.locals_live == 0;
  });
  EXPECT_TRUE(ok);
}

TEST(Driver, TheSameTreeCrashesARecursiveModeOnTheSameStackSoTheGateMeasuresSomething) {
  const size_t depth = 1000000;
  auto nodes = Chain(depth);
  volatile int64_t sink = 0;
  bool ok = RunOnSmallStack(256 * 1024, [&] {
    sink = RecursiveSum(&nodes[0]);
    return sink == (int64_t)depth;
  });
  EXPECT_FALSE(ok) << "the control finished: the stack limit is not binding, so the test above proves nothing";
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
