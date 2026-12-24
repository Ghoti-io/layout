/**
 * @file
 *
 * Running modes on the explicit stack: a toy stacking mode and a toy leaf mode laid out,
 * measured and resumed across fragmentainers end to end, through the public contract only;
 * every clause of the contract broken by a mode written to break it, each seen to end the run
 * with GLAY_ERR_INTERNAL and nothing left allocated; a mode's refusal released cleanly from
 * deep in a tree; every allocation refused in turn; the box tree's rules and limit; and a
 * million-deep tree laid out on a 256 KiB C stack.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include "../small_stack.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

GLAY_Unit U(int px) { return glay_unit_from_px_int(px, nullptr); }
int32_t Raw(GLAY_Unit u) { return glay_unit_to_raw(u); }

struct Counter {
  int64_t live = 0;
  int64_t calls = 0;
  int64_t fail_at = -1;
};
Counter g_count;
Counter & Fresh() {
  g_count = Counter{};
  return g_count;
}
bool Refuse() { return g_count.fail_at >= 0 && g_count.calls++ == g_count.fail_at; }
void * CMalloc(void *, size_t n) {
  if (Refuse()) return nullptr;
  g_count.live++;
  return malloc(n);
}
void * CCalloc(void *, size_t a, size_t b) {
  if (Refuse()) return nullptr;
  g_count.live++;
  return calloc(a, b);
}
void * CRealloc(void *, void * p, size_t n) {
  if (Refuse()) return nullptr;
  if (!p) g_count.live++;
  return realloc(p, n);
}
void CFree(void *, void * p) {
  if (p) g_count.live--;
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

// ---- the toy modes ----

struct ToyStyle {
  int inline_px; // a leaf's size; a stack's is its children's
  int block_px;
  int min_px;    // a leaf's min-content (its max-content is inline_px)
};

// A leaf: a fixed size, an unbreakable box. It reads nothing from the space.
GLAY_Result LeafStep(const GLAY_Mode *, GLAY_ModeStep * s, GLAY_Error * error) {
  const ToyStyle * st = (const ToyStyle *)glay_box_style(glay_step_box(s));
  GLAY_Dependencies d;
  glay_deps_init(&d);
  const GLAY_Allocator * a = glay_step_allocator(s);
  if (glay_step_op(s) == GLAY_OP_MEASURE) {
    GLAY_MeasureResult * m = nullptr;
    GLAY_Result r = glay_measure_result_create(a, U(st->min_px), U(st->inline_px), false, &d, glay_step_space(s), &m, error);
    if (r != GLAY_OK) return r;
    glay_step_answer_measure(s, m);
    return GLAY_OK;
  }
  GLAY_FragmentBuilder * b = nullptr;
  GLAY_Result r = glay_fragment_builder_create(a, glay_step_box(s), &glay_step_space(s)->flow, &b, error);
  if (r != GLAY_OK) return r;
  glay_fragment_builder_set_size(b, {U(st->inline_px), U(st->block_px)}, nullptr);
  GLAY_Fragment * f = nullptr;
  r = glay_fragment_builder_finish(b, &f, error);
  if (r != GLAY_OK) return r;
  GLAY_LayoutResult * res = nullptr;
  r = glay_layout_result_create(a, f, nullptr, &d, glay_step_space(s), &res, error);
  glay_fragment_unref(f);
  if (r != GLAY_OK) return r;
  glay_step_answer_layout(s, res);
  return GLAY_OK;
}

// A stack: lays its children out one after another along the block axis, at the available inline
// size (which it requires definite); in a fragmentainer it breaks before the first child that does
// not fit, recording the child index; measures as the largest of its children.
struct StackLocal {
  const GLAY_Box * next;
  size_t index;
  GLAY_FragmentBuilder * builder;
  GLAY_Unit cursor;
  GLAY_Unit min;
  GLAY_Unit max;
  GLAY_Dependencies deps;
  GLAY_ConstraintSpace child_space;
};

void StackRelease(const GLAY_Mode *, void * local) {
  StackLocal * l = (StackLocal *)local;
  glay_fragment_builder_discard(l->builder);
  kCounting.free_fn(nullptr, l); // the tests run stacks with the counting allocator only
}

GLAY_Result StackStep(const GLAY_Mode * mode, GLAY_ModeStep * s, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(s);
  const GLAY_ConstraintSpace * space = glay_step_space(s);
  void ** local = glay_step_local(s);
  StackLocal * l = (StackLocal *)*local;
  uint32_t * state = glay_step_state(s);
  if (*state == 0) {
    l = (StackLocal *)a->calloc_fn(a->ctx, 1, sizeof(StackLocal));
    if (!l) return GLAY_ERR_OOM;
    *local = l;
    glay_deps_init(&l->deps);
    l->next = glay_box_first_child(glay_step_box(s));
    l->child_space = *space;
    if (glay_step_op(s) != GLAY_OP_MEASURE) {
      if (space->available_inline.kind != GLAY_SIZE_DEFINITE) {
        if (error) *error = {GLAY_ERR_UNSUPPORTED, "the toy stack needs a definite inline size", mode->name, nullptr, {}};
        return GLAY_ERR_UNSUPPORTED;
      }
      glay_deps_exact(&l->deps, GLAY_FIELD_AVAILABLE_INLINE, space->available_inline.value);
      glay_deps_exact(&l->deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero());
      GLAY_Result r = glay_fragment_builder_create(a, glay_step_box(s), &space->flow, &l->builder, error);
      if (r != GLAY_OK) return r;
      if (glay_step_op(s) == GLAY_OP_RESUME) {
        size_t n = 0;
        const size_t * at = (const size_t *)glay_break_token_data(glay_step_break_token(s), &n);
        for (size_t i = 0; i < *at; i++) l->next = glay_box_next_sibling(l->next);
        l->index = *at;
      }
      l->child_space.fragmentainer.kind = GLAY_FRAGMENTATION_NONE; // the toy's children never break
    }
    *state = 1;
  }
  else if (glay_step_op(s) == GLAY_OP_MEASURE) {
    const GLAY_MeasureResult * m = glay_step_child_measure(s);
    l->min = glay_unit_max_of(l->min, glay_measure_result_min_content(m));
    l->max = glay_unit_max_of(l->max, glay_measure_result_max_content(m));
    glay_deps_merge(&l->deps, glay_measure_result_deps(m));
    l->next = glay_box_next_sibling(l->next);
  }
  else {
    const GLAY_LayoutResult * c = glay_step_child_layout(s);
    GLAY_Fragment * f = (GLAY_Fragment *)glay_layout_result_fragment(c);
    GLAY_Unit h = glay_fragment_size(f).block_size;
    const GLAY_Fragmentainer & fr = space->fragmentainer;
    if (fr.kind != GLAY_FRAGMENTATION_NONE && glay_unit_cmp(l->cursor, glay_unit_zero()) != 0 &&
        glay_unit_cmp(glay_unit_add(glay_unit_add(fr.block_offset, l->cursor, nullptr), h, nullptr), fr.block_size) > 0) {
      // Break before this child: the answer is dropped and the next fragment starts with it.
      GLAY_BreakToken * t = nullptr;
      GLAY_Result r = MakeToken(a, glay_step_box(s), l->cursor, &l->index, sizeof(l->index), nullptr, 0, &t, error);
      if (r != GLAY_OK) return r;
      glay_fragment_builder_set_break_token(l->builder, t);
      glay_break_token_unref(t);
      l->next = nullptr;
    }
    else {
      GLAY_Result r = glay_fragment_builder_add_child(l->builder, f, {glay_unit_zero(), l->cursor}, error);
      if (r != GLAY_OK) return r;
      l->cursor = glay_unit_add(l->cursor, h, nullptr);
      l->next = glay_box_next_sibling(l->next);
      l->index++;
    }
  }
  if (l->next) {
    if (glay_step_op(s) == GLAY_OP_MEASURE) glay_step_measure(s, l->next, &l->child_space);
    else glay_step_layout(s, l->next, &l->child_space);
    return GLAY_OK;
  }
  // Finished: answer, and free the local first.
  GLAY_Result r;
  if (glay_step_op(s) == GLAY_OP_MEASURE) {
    GLAY_MeasureResult * m = nullptr;
    r = glay_measure_result_create(a, l->min, l->max, false, &l->deps, space, &m, error);
    if (r != GLAY_OK) return r;
    StackRelease(nullptr, l);
    *local = nullptr;
    glay_step_answer_measure(s, m);
    return GLAY_OK;
  }
  glay_fragment_builder_set_size(l->builder, {space->available_inline.value, l->cursor}, nullptr);
  GLAY_FragmentBuilder * b = l->builder;
  l->builder = nullptr;
  GLAY_Fragment * f = nullptr;
  r = glay_fragment_builder_finish(b, &f, error);
  if (r != GLAY_OK) return r;
  GLAY_LayoutResult * res = nullptr;
  r = glay_layout_result_create(a, f, nullptr, &l->deps, space, &res, error);
  glay_fragment_unref(f);
  if (r != GLAY_OK) return r;
  StackRelease(nullptr, l);
  *local = nullptr;
  glay_step_answer_layout(s, res);
  return GLAY_OK;
}

const GLAY_Mode kLeaf = {"leaf", LeafStep, nullptr, nullptr};
const GLAY_Mode kStack = {"stack", StackStep, StackRelease, nullptr};

GLAY_Box * Add(GLAY_BoxTree * t, GLAY_Box * parent, const GLAY_Mode * mode, const ToyStyle * st) {
  GLAY_BoxInit init{};
  init.node = st; // any distinct non-NULL handle
  init.mode = mode;
  init.style = st;
  GLAY_Box * b = nullptr;
  EXPECT_EQ(glay_box_tree_append(t, parent, &init, &b, nullptr), GLAY_OK);
  return b;
}

GLAY_ConstraintSpace Space(int inline_px) {
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  s.available_inline = {GLAY_SIZE_DEFINITE, U(inline_px)};
  return s;
}

const ToyStyle kRoot{0, 0, 0};
const ToyStyle kA{100, 30, 40};
const ToyStyle kB{250, 50, 10};
const ToyStyle kC{80, 40, 60};

// root(stack): A, B, C
struct Toy {
  GLAY_BoxTree * tree = nullptr;
  GLAY_Box * root = nullptr;
  GLAY_Box * kids[3] = {};
  explicit Toy(const GLAY_Allocator * a = &kCounting) {
    EXPECT_EQ(glay_box_tree_create(a, nullptr, &tree, nullptr), GLAY_OK);
    root = Add(tree, nullptr, &kStack, &kRoot);
    kids[0] = Add(tree, root, &kLeaf, &kA);
    kids[1] = Add(tree, root, &kLeaf, &kB);
    kids[2] = Add(tree, root, &kLeaf, &kC);
  }
  ~Toy() { glay_box_tree_destroy(tree); }
};

/* A fragmentainer of that kind and size, the box at `offset`, with nothing else of it set. */
static GLAY_Fragmentainer In(GLAY_FragmentationKind kind, int32_t block_size, int32_t offset) {
  GLAY_Fragmentainer f{};
  f.kind = kind;
  f.block_size = U(block_size);
  f.block_offset = U(offset);
  return f;
}

TEST(Run, LaysOutATreeThroughTheContract) {
  Counter & c = Fresh();
  {
    Toy toy;
    GLAY_ConstraintSpace s = Space(500);
    GLAY_LayoutResult * r = nullptr;
    ASSERT_EQ(glay_layout(toy.root, &s, nullptr, &kCounting, &r, nullptr), GLAY_OK);
    const GLAY_Fragment * f = glay_layout_result_fragment(r);
    EXPECT_EQ(glay_fragment_box(f), toy.root);
    EXPECT_EQ(Raw(glay_fragment_size(f).inline_size), Raw(U(500)));
    EXPECT_EQ(Raw(glay_fragment_size(f).block_size), Raw(U(120)));
    ASSERT_EQ(glay_fragment_child_count(f), 3u);
    EXPECT_EQ(glay_fragment_box(glay_fragment_child(f, 1)), toy.kids[1]);
    EXPECT_EQ(Raw(glay_fragment_child_offset(f, 1).block_offset), Raw(U(30)));
    EXPECT_EQ(Raw(glay_fragment_child_offset(f, 2).block_offset), Raw(U(80)));
    EXPECT_EQ(Raw(glay_fragment_size(glay_fragment_child(f, 2)).inline_size), Raw(U(80)));
    EXPECT_EQ(glay_fragment_break_token(f), nullptr);
    // The root read the inline size exactly; a different width is a miss, the same a hit.
    GLAY_ConstraintSpace same = Space(500);
    GLAY_ConstraintSpace wider = Space(501);
    EXPECT_TRUE(glay_layout_result_admits(r, &same));
    EXPECT_FALSE(glay_layout_result_admits(r, &wider));
    glay_layout_result_unref(r);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(Run, MeasuresATreeAndMergesTheChildrensReports) {
  Counter & c = Fresh();
  {
    Toy toy;
    GLAY_ConstraintSpace s;
    glay_space_init(&s);
    GLAY_MeasureResult * m = nullptr;
    ASSERT_EQ(glay_measure(toy.root, &s, nullptr, &kCounting, &m, nullptr), GLAY_OK);
    EXPECT_EQ(Raw(glay_measure_result_min_content(m)), Raw(U(60)));
    EXPECT_EQ(Raw(glay_measure_result_max_content(m)), Raw(U(250)));
    GLAY_ConstraintSpace other = Space(10); // nothing read the space
    EXPECT_TRUE(glay_measure_result_admits(m, &other));
    glay_measure_result_unref(m);
    // A leaf measured on its own.
    ASSERT_EQ(glay_measure(toy.kids[0], &s, nullptr, &kCounting, &m, nullptr), GLAY_OK);
    EXPECT_EQ(Raw(glay_measure_result_min_content(m)), Raw(U(40)));
    glay_measure_result_unref(m);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(Run, BreaksAcrossFragmentainersAndResumesFromTheToken) {
  Counter & c = Fresh();
  {
    Toy toy;
    GLAY_ConstraintSpace s = Space(300);
    s.fragmentainer = In(GLAY_FRAGMENTATION_PAGE, 90, 0);
    GLAY_LayoutResult * first = nullptr;
    ASSERT_EQ(glay_layout(toy.root, &s, nullptr, &kCounting, &first, nullptr), GLAY_OK);
    const GLAY_Fragment * f1 = glay_layout_result_fragment(first);
    ASSERT_EQ(glay_fragment_child_count(f1), 2u); // A (30) and B (50) fit in 90; C (40) does not
    EXPECT_EQ(Raw(glay_fragment_size(f1).block_size), Raw(U(80)));
    const GLAY_BreakToken * t = glay_fragment_break_token(f1);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(Raw(glay_break_token_consumed_block_size(t)), Raw(U(80)));
    GLAY_ConstraintSpace next = Space(200); // the next page may be narrower
    next.fragmentainer = In(GLAY_FRAGMENTATION_PAGE, 90, 0);
    GLAY_LayoutResult * second = nullptr;
    ASSERT_EQ(glay_resume(toy.root, &next, t, nullptr, &kCounting, &second, nullptr), GLAY_OK);
    const GLAY_Fragment * f2 = glay_layout_result_fragment(second);
    ASSERT_EQ(glay_fragment_child_count(f2), 1u);
    EXPECT_EQ(glay_fragment_box(glay_fragment_child(f2, 0)), toy.kids[2]);
    EXPECT_EQ(Raw(glay_fragment_size(f2).inline_size), Raw(U(200)));
    EXPECT_EQ(glay_fragment_break_token(f2), nullptr);
    // The fragmentainer is in the key.
    GLAY_ConstraintSpace taller = s;
    taller.fragmentainer.block_size = U(200);
    EXPECT_FALSE(glay_layout_result_admits(first, &taller));
    // Resuming needs the box's own token.
    GLAY_LayoutResult * bad = nullptr;
    EXPECT_EQ(glay_resume(toy.kids[0], &next, t, nullptr, &kCounting, &bad, nullptr), GLAY_ERR_INVALID);
    EXPECT_EQ(glay_resume(toy.root, &next, nullptr, nullptr, &kCounting, &bad, nullptr), GLAY_ERR_INVALID);
    glay_layout_result_unref(first);
    glay_layout_result_unref(second);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(Run, RefusesBadArguments) {
  Toy toy(nullptr);
  GLAY_ConstraintSpace s = Space(1);
  GLAY_LayoutResult * r = nullptr;
  GLAY_MeasureResult * m = nullptr;
  EXPECT_EQ(glay_layout(nullptr, &s, nullptr, nullptr, &r, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_layout(toy.root, &s, nullptr, nullptr, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_measure(toy.root, &s, nullptr, nullptr, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_layout(toy.root, nullptr, nullptr, nullptr, &r, nullptr), GLAY_ERR_INVALID);
  GLAY_ConstraintSpace bad = s;
  bad.available_inline.kind = (GLAY_SizeKind)9;
  GLAY_Error e{};
  EXPECT_EQ(glay_measure(toy.root, &bad, nullptr, nullptr, &m, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "available_inline");
  GLAY_Limits lim{};
  lim.max_depth = UINT64_MAX;
  EXPECT_EQ(glay_layout(toy.root, &s, &lim, nullptr, &r, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "max_depth");
}

TEST(Run, AModesRefusalEndsTheRunNamingItAndReleasesEveryFrame) {
  Counter & c = Fresh();
  {
    Toy toy;
    GLAY_ConstraintSpace s;
    glay_space_init(&s); // the toy stack refuses an indefinite inline size
    GLAY_LayoutResult * r = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_layout(toy.root, &s, nullptr, &kCounting, &r, &e), GLAY_ERR_UNSUPPORTED);
    EXPECT_STREQ(e.field, "stack");
  }
  EXPECT_EQ(c.live, 0);
}

// ---- modes that break the contract, one clause each ----

enum Breach { NO_ACTION, TWO_ANSWERS, WRONG_KIND, WRONG_BOX, KEEPS_LOCAL, BAD_SPACE, RESUME_NO_TOKEN,
  RESUME_WRONG_TOKEN, NULL_CHILD, ASK_AND_ANSWER, ANSWER_THEN_FAIL };
struct BreachCtx {
  Breach kind;
  const GLAY_Box * other;
};
int64_t g_breach_locals = 0;
GLAY_BreakToken * g_wrong_token = nullptr; // kept alive past the step, as a request's token must be

GLAY_LayoutResult * MakeLayout(GLAY_ModeStep * s, const GLAY_Box * box) {
  GLAY_FragmentBuilder * b = nullptr;
  glay_fragment_builder_create(glay_step_allocator(s), box, &glay_step_space(s)->flow, &b, nullptr);
  GLAY_Fragment * f = nullptr;
  glay_fragment_builder_finish(b, &f, nullptr);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  GLAY_LayoutResult * r = nullptr;
  glay_layout_result_create(glay_step_allocator(s), f, nullptr, &d, glay_step_space(s), &r, nullptr);
  glay_fragment_unref(f);
  return r;
}

void BreachRelease(const GLAY_Mode *, void * local) {
  g_breach_locals--;
  free(local);
}

GLAY_Result BreachStep(const GLAY_Mode * mode, GLAY_ModeStep * s, GLAY_Error * error) {
  const BreachCtx * ctx = (const BreachCtx *)mode->ctx;
  const GLAY_Box * box = glay_step_box(s);
  const GLAY_Box * kid = glay_box_first_child(box);
  static GLAY_ConstraintSpace bad;
  switch (ctx->kind) {
    case NO_ACTION: return GLAY_OK;
    case TWO_ANSWERS:
      glay_step_answer_layout(s, MakeLayout(s, box));
      glay_step_answer_layout(s, MakeLayout(s, box));
      return GLAY_OK;
    case WRONG_KIND: glay_step_answer_layout(s, MakeLayout(s, box)); return GLAY_OK; // run as a measure
    case WRONG_BOX: glay_step_answer_layout(s, MakeLayout(s, ctx->other)); return GLAY_OK;
    case KEEPS_LOCAL:
      *glay_step_local(s) = malloc(8);
      g_breach_locals++;
      glay_step_answer_layout(s, MakeLayout(s, box));
      return GLAY_OK;
    case BAD_SPACE:
      glay_space_init(&bad);
      bad.size = 0;
      glay_step_layout(s, kid, &bad);
      return GLAY_OK;
    case RESUME_NO_TOKEN: glay_step_resume(s, kid, glay_step_space(s), nullptr); return GLAY_OK;
    case RESUME_WRONG_TOKEN: {
      MakeToken(glay_step_allocator(s), box, U(0), nullptr, 0, nullptr, 0, &g_wrong_token, nullptr);
      glay_step_resume(s, kid, glay_step_space(s), g_wrong_token); // a token of the parent, not the child
      return GLAY_OK;
    }
    case NULL_CHILD: glay_step_layout(s, nullptr, glay_step_space(s)); return GLAY_OK;
    case ASK_AND_ANSWER:
      glay_step_layout(s, kid, glay_step_space(s));
      glay_step_answer_layout(s, MakeLayout(s, box));
      return GLAY_OK;
    case ANSWER_THEN_FAIL: // not a breach: the error ends the run, and the answer given is dropped
      glay_step_answer_layout(s, MakeLayout(s, box));
      if (error) *error = {GLAY_ERR_CORRUPT, "planted", "breaker", nullptr, {}};
      return GLAY_ERR_CORRUPT;
  }
  return GLAY_OK;
}

TEST(Run, EveryBreachOfTheContractEndsTheRunAsInternalAndLeaksNothing) {
  // The last case is a mode's own error after it answered: the error stands and the answer is dropped.
  const char * names[] = {"no action", "two answers", "wrong kind", "wrong box", "keeps local", "bad space",
    "resume without token", "resume with another's token", "null child", "ask and answer", "answer then fail"};
  for (int k = NO_ACTION; k <= ANSWER_THEN_FAIL; k++) {
    Counter & c = Fresh();
    g_breach_locals = 0;
    {
      GLAY_BoxTree * tree = nullptr;
      ASSERT_EQ(glay_box_tree_create(&kCounting, nullptr, &tree, nullptr), GLAY_OK);
      BreachCtx ctx{(Breach)k, nullptr};
      GLAY_Mode bm = {"breaker", BreachStep, BreachRelease, &ctx};
      // a stack over the breaker, so the breach happens with a parent frame live
      GLAY_Box * root = Add(tree, nullptr, &kStack, &kRoot);
      GLAY_Box * breaker = Add(tree, root, &bm, &kA);
      Add(tree, breaker, &kLeaf, &kB);
      ctx.other = root;
      GLAY_ConstraintSpace s = Space(100);
      GLAY_Error e{};
      if (k == WRONG_KIND) {
        GLAY_MeasureResult * m = nullptr;
        EXPECT_EQ(glay_measure(root, &s, nullptr, &kCounting, &m, &e), GLAY_ERR_INTERNAL) << names[k];
      }
      else {
        GLAY_LayoutResult * r = nullptr;
        EXPECT_EQ(glay_layout(root, &s, nullptr, &kCounting, &r, &e), k == ANSWER_THEN_FAIL ? GLAY_ERR_CORRUPT : GLAY_ERR_INTERNAL) << names[k];
      }
      EXPECT_STREQ(e.field, "breaker") << names[k];
      glay_break_token_unref(g_wrong_token);
      g_wrong_token = nullptr;
      glay_box_tree_destroy(tree);
    }
    EXPECT_EQ(c.live, 0) << names[k];
    EXPECT_EQ(g_breach_locals, 0) << names[k];
  }
}

TEST(Run, EveryAllocationRefusedInTurnLeaksNothing) {
  Counter & c = Fresh();
  Toy toy;
  int completed = 0;
  for (int64_t n = 0; n < 200 && !completed; n++) {
    int64_t base = c.live;
    c.calls = 0;
    c.fail_at = n;
    GLAY_ConstraintSpace s = Space(500);
    GLAY_LayoutResult * r = nullptr;
    GLAY_Result st = glay_layout(toy.root, &s, nullptr, &kCounting, &r, nullptr);
    c.fail_at = -1;
    if (st == GLAY_OK) {
      completed = 1;
      glay_layout_result_unref(r);
    }
    else {
      EXPECT_EQ(st, GLAY_ERR_OOM) << n;
    }
    EXPECT_EQ(c.live, base) << "refused allocation " << n;
  }
  EXPECT_TRUE(completed);
}

TEST(Run, TheDepthLimitIsExact) {
  Counter & c = Fresh();
  {
    GLAY_BoxTree * tree = nullptr;
    ASSERT_EQ(glay_box_tree_create(&kCounting, nullptr, &tree, nullptr), GLAY_OK);
    GLAY_Box * b = Add(tree, nullptr, &kStack, &kRoot);
    for (int i = 0; i < 9; i++) b = Add(tree, b, &kStack, &kRoot);
    Add(tree, b, &kLeaf, &kA); // 11 boxes deep
    GLAY_ConstraintSpace s = Space(100);
    GLAY_Limits lim{};
    lim.max_depth = 10;
    GLAY_LayoutResult * r = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_layout(glay_box_tree_root(tree), &s, &lim, &kCounting, &r, &e), GLAY_ERR_LIMIT);
    EXPECT_STREQ(e.field, "max_depth");
    lim.max_depth = 11;
    ASSERT_EQ(glay_layout(glay_box_tree_root(tree), &s, &lim, &kCounting, &r, nullptr), GLAY_OK);
    glay_layout_result_unref(r);
    glay_box_tree_destroy(tree);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(BoxTree, KeepsWhatEachBoxIsMadeFromInDocumentOrder) {
  Counter & c = Fresh();
  {
    GLAY_BoxTree * t = nullptr;
    ASSERT_EQ(glay_box_tree_create(&kCounting, nullptr, &t, nullptr), GLAY_OK);
    int node = 0;
    GLAY_BoxInit init{};
    init.node = &node;
    init.mode = &kLeaf;
    init.style = &kA;
    init.style_version = 7;
    init.content_version = 9;
    GLAY_Box * root = nullptr;
    ASSERT_EQ(glay_box_tree_append(t, nullptr, &init, &root, nullptr), GLAY_OK);
    GLAY_BoxInit before = init;
    before.pseudo = GLAY_PSEUDO_BEFORE;
    GLAY_BoxInit anon{};
    anon.anonymous = true;
    anon.mode = &kStack;
    GLAY_Box * b1 = nullptr;
    GLAY_Box * b2 = nullptr;
    ASSERT_EQ(glay_box_tree_append(t, root, &before, &b1, nullptr), GLAY_OK);
    ASSERT_EQ(glay_box_tree_append(t, root, &anon, &b2, nullptr), GLAY_OK);
    // More boxes than one chunk holds, so the second chunk's boxes and their links are exercised.
    GLAY_Box * last = b2;
    for (int i = 0; i < 600; i++) ASSERT_EQ(glay_box_tree_append(t, b2, &anon, &last, nullptr), GLAY_OK);
    EXPECT_EQ(glay_box_tree_count(t), 603u);
    EXPECT_EQ(glay_box_tree_root(t), root);
    EXPECT_EQ(glay_box_first_child(root), b1);
    EXPECT_EQ(glay_box_next_sibling(b1), b2);
    EXPECT_EQ(glay_box_next_sibling(b2), nullptr);
    EXPECT_EQ(glay_box_parent(b2), root);
    EXPECT_EQ(glay_box_parent(root), nullptr);
    EXPECT_EQ(glay_box_parent(last), b2);
    size_t n = 0;
    for (GLAY_Box * k = glay_box_first_child(b2); k; k = glay_box_next_sibling(k)) n++;
    EXPECT_EQ(n, 600u);
    EXPECT_EQ(glay_box_node(root), &node);
    EXPECT_EQ(glay_box_pseudo(b1), GLAY_PSEUDO_BEFORE);
    EXPECT_EQ(glay_box_node(b1), &node);
    EXPECT_TRUE(glay_box_anonymous(b2));
    EXPECT_FALSE(glay_box_anonymous(root));
    EXPECT_EQ(glay_box_mode(b2), &kStack);
    EXPECT_EQ(glay_box_style(root), &kA);
    EXPECT_EQ(glay_box_style_version(root), 7u);
    EXPECT_EQ(glay_box_content_version(root), 9u);
    glay_box_tree_destroy(t);
    glay_box_tree_destroy(nullptr);
  }
  EXPECT_EQ(c.live, 0);
}

TEST(BoxTree, RefusesWhatTheRulesForbidAndHoldsItsLimit) {
  Counter & c = Fresh();
  {
    GLAY_BoxTree * t = nullptr;
    GLAY_BoxTree * other = nullptr;
    GLAY_Limits lim{};
    lim.max_boxes = 3;
    ASSERT_EQ(glay_box_tree_create(&kCounting, &lim, &t, nullptr), GLAY_OK);
    ASSERT_EQ(glay_box_tree_create(&kCounting, nullptr, &other, nullptr), GLAY_OK);
    int node = 0;
    GLAY_BoxInit ok{};
    ok.node = &node;
    ok.mode = &kLeaf;
    GLAY_Box * root = nullptr;
    GLAY_Box * b = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_box_tree_append(nullptr, nullptr, &ok, &b, &e), GLAY_ERR_INVALID);
    EXPECT_EQ(glay_box_tree_append(t, nullptr, nullptr, &b, &e), GLAY_ERR_INVALID);
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &ok, nullptr, &e), GLAY_ERR_INVALID);
    GLAY_BoxInit nomode = ok;
    nomode.mode = nullptr;
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &nomode, &b, &e), GLAY_ERR_INVALID);
    EXPECT_STREQ(e.field, "mode");
    GLAY_BoxInit badpseudo = ok;
    badpseudo.pseudo = (GLAY_Pseudo)(GLAY_PSEUDO_LAST + 1);
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &badpseudo, &b, &e), GLAY_ERR_INVALID);
    EXPECT_STREQ(e.field, "pseudo");
    GLAY_BoxInit anon_with_node = ok;
    anon_with_node.anonymous = true;
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &anon_with_node, &b, &e), GLAY_ERR_INVALID);
    EXPECT_STREQ(e.field, "node");
    GLAY_BoxInit anon_pseudo{};
    anon_pseudo.anonymous = true;
    anon_pseudo.mode = &kLeaf;
    anon_pseudo.pseudo = GLAY_PSEUDO_AFTER;
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &anon_pseudo, &b, &e), GLAY_ERR_INVALID);
    GLAY_BoxInit pseudo_no_node{};
    pseudo_no_node.mode = &kLeaf;
    pseudo_no_node.pseudo = GLAY_PSEUDO_MARKER;
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &pseudo_no_node, &b, &e), GLAY_ERR_INVALID);
    ASSERT_EQ(glay_box_tree_append(t, nullptr, &ok, &root, nullptr), GLAY_OK);
    EXPECT_EQ(glay_box_tree_append(t, nullptr, &ok, &b, &e), GLAY_ERR_INVALID); // a second root
    EXPECT_STREQ(e.field, "parent");
    GLAY_Box * foreign = nullptr;
    ASSERT_EQ(glay_box_tree_append(other, nullptr, &ok, &foreign, nullptr), GLAY_OK);
    EXPECT_EQ(glay_box_tree_append(t, foreign, &ok, &b, &e), GLAY_ERR_INVALID);
    // The last two kinds of the enumeration are inside the bound: the bound moved with the enumeration.
    GLAY_BoxInit first_letter = ok;
    first_letter.pseudo = GLAY_PSEUDO_FIRST_LETTER;
    ASSERT_EQ(glay_box_tree_append(t, root, &first_letter, &b, nullptr), GLAY_OK);
    EXPECT_EQ(glay_box_pseudo(b), GLAY_PSEUDO_FIRST_LETTER);
    GLAY_BoxInit first_line = ok;
    first_line.pseudo = GLAY_PSEUDO_FIRST_LINE;
    ASSERT_EQ(glay_box_tree_append(t, root, &first_line, &b, nullptr), GLAY_OK);
    EXPECT_EQ(glay_box_pseudo(b), GLAY_PSEUDO_FIRST_LINE);
    EXPECT_EQ(glay_box_tree_append(t, root, &ok, &b, &e), GLAY_ERR_LIMIT);
    EXPECT_STREQ(e.field, "max_boxes");
    EXPECT_EQ(glay_box_tree_count(t), 3u);
    GLAY_Limits huge{};
    huge.max_boxes = UINT64_MAX;
    GLAY_BoxTree * t2 = nullptr;
    EXPECT_EQ(glay_box_tree_create(&kCounting, &huge, &t2, &e), GLAY_ERR_INVALID);
    EXPECT_EQ(glay_box_tree_create(&kCounting, nullptr, nullptr, &e), GLAY_ERR_INVALID);
    glay_box_tree_destroy(t);
    glay_box_tree_destroy(other);
  }
  EXPECT_EQ(c.live, 0);
  // Out of memory making the tree, and growing it.
  Fresh();
  g_count.fail_at = 0;
  GLAY_BoxTree * t = nullptr;
  EXPECT_EQ(glay_box_tree_create(&kCounting, nullptr, &t, nullptr), GLAY_ERR_OOM);
  Fresh();
  ASSERT_EQ(glay_box_tree_create(&kCounting, nullptr, &t, nullptr), GLAY_OK);
  g_count.calls = 0;
  g_count.fail_at = 0;
  GLAY_BoxInit ok{};
  ok.mode = &kLeaf;
  ok.anonymous = true;
  GLAY_Box * b = nullptr;
  EXPECT_EQ(glay_box_tree_append(t, nullptr, &ok, &b, nullptr), GLAY_ERR_OOM);
  EXPECT_EQ(glay_box_tree_count(t), 0u);
  g_count.fail_at = -1;
  glay_box_tree_destroy(t);
  EXPECT_EQ(g_count.live, 0);
}

// The driver's own test shows a recursive walk of a million-deep chain crashes on this stack, and
// this file's fragment test shows it for fragments; here the whole run (modes, results, fragments,
// the tree's destruction) is shown not to need one.
TEST(Run, AMillionDeepTreeIsLaidOutAndFreedOnA256KiBCStack) {
  const size_t depth = 1000000;
  bool ok = RunOnSmallStack(256 * 1024, [&] {
    Counter & c = Fresh();
    GLAY_Limits lim{};
    lim.max_depth = depth;
    lim.max_boxes = depth;
    GLAY_BoxTree * t = nullptr;
    if (glay_box_tree_create(&kCounting, &lim, &t, nullptr) != GLAY_OK) return false;
    GLAY_Box * b = nullptr;
    GLAY_BoxInit top{&kRoot, GLAY_PSEUDO_NONE, false, &kStack, &kRoot, 0, 0};
    if (glay_box_tree_append(t, nullptr, &top, &b, nullptr) != GLAY_OK) return false;
    for (size_t i = 2; i < depth; i++) {
      GLAY_BoxInit init{&kRoot, GLAY_PSEUDO_NONE, false, &kStack, &kRoot, 0, 0};
      if (glay_box_tree_append(t, b, &init, &b, nullptr) != GLAY_OK) return false;
    }
    GLAY_BoxInit leaf{&kA, GLAY_PSEUDO_NONE, false, &kLeaf, &kA, 0, 0};
    if (glay_box_tree_append(t, b, &leaf, &b, nullptr) != GLAY_OK) return false;
    GLAY_ConstraintSpace s = Space(100);
    GLAY_LayoutResult * r = nullptr;
    if (glay_layout(glay_box_tree_root(t), &s, &lim, &kCounting, &r, nullptr) != GLAY_OK) return false;
    bool right = Raw(glay_fragment_size(glay_layout_result_fragment(r)).block_size) == Raw(U(30));
    glay_layout_result_unref(r);
    glay_box_tree_destroy(t);
    return right && c.live == 0;
  });
  EXPECT_TRUE(ok);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
