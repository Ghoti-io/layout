/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 */

// Which unbuilt properties a style uses (refusal.h, design.md §9): every property the ledger gives layout or
// layout-inline and layout does not implement is asked of markup, and a value other than its initial one is refused.

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/markup/css/css_style.h>

#include <cstring>
#include <string>
#include <vector>

namespace {

class Styles {
public:
  Styles() {
    EXPECT_EQ(gmark_css_registry_new(nullptr, &registry_), GMARK_CSS_OK);
    env_ = gmark_css_environment_default();
    GMARK_CSS_Compute_Options options = gmark_css_compute_options_default();
    EXPECT_EQ(gmark_css_compute_context_new(registry_, &env_, &options, &context_, nullptr), GMARK_CSS_OK);
    EXPECT_EQ(glay_refusal_check_create(registry_, nullptr, &check_, nullptr), GLAY_OK);
  }
  ~Styles() {
    glay_refusal_check_destroy(check_);
    gmark_css_compute_context_free(context_);
    gmark_css_registry_free(registry_);
  }
  Styles(const Styles &) = delete;
  Styles & operator=(const Styles &) = delete;

  GMARK_CSS_Computed_Style * style(const std::string & decls) const {
    GMARK_CSS_Style_Entry entry;
    std::memset(&entry, 0, sizeof entry);
    entry.keys.origin = GMARK_CSS_ORIGIN_AUTHOR;
    entry.text.data = decls.c_str();
    entry.text.length = decls.size();
    GMARK_CSS_Style_Options options = gmark_css_style_options_default();
    options.sources = 0;
    GMARK_CSS_Computed_Style * out = nullptr;
    EXPECT_EQ(gmark_css_style_compute(context_, nullptr, nullptr, &entry, 1, &options, &out, nullptr), GMARK_CSS_OK) << decls;
    return out;
  }
  const GMARK_CSS_Registry * registry() const { return registry_; }
  const GLAY_RefusalCheck * check() const { return check_; }

private:
  GMARK_CSS_Registry * registry_ = nullptr;
  GMARK_CSS_Environment env_{};
  GMARK_CSS_Compute_Context * context_ = nullptr;
  GLAY_RefusalCheck * check_ = nullptr;
};

const Styles & styles() {
  static Styles s;
  return s;
}

// The properties markup computes no value for, among those the check asks: each is refused in every style as
// undecided. This list is markup's to shrink (computing them), and moves only with a reading of markup's change.
const std::vector<std::string> kUndecided = {
    "-webkit-box-align", "-webkit-box-flex", "-webkit-box-ordinal-group", "-webkit-box-orient", "-webkit-box-pack",
    "glyph-orientation-vertical"};

struct Collected {
  std::vector<std::string> not_initial;
  std::vector<std::string> undecided;
};

bool collect(void * user, const GLAY_PropertyEntry * property, GLAY_RefusalReason reason) {
  Collected * c = static_cast<Collected *>(user);
  (reason == GLAY_REFUSAL_UNDECIDED ? c->undecided : c->not_initial).push_back(property->name);
  return true;
}

Collected check_style(const std::string & decls) {
  GMARK_CSS_Computed_Style * s = styles().style(decls);
  Collected c;
  size_t count = 0;
  GLAY_Error e{};
  EXPECT_EQ(glay_refusal_check_style(styles().check(), s, collect, &c, &count, &e), GLAY_OK) << decls << ": " << (e.field ? e.field : "");
  EXPECT_EQ(count, c.not_initial.size() + c.undecided.size());
  EXPECT_EQ(c.undecided, kUndecided) << decls;
  gmark_css_computed_free(s);
  return c;
}

// The names refused as not initial in the style of `decls`, in the ledger's order.
std::vector<std::string> refused(const std::string & decls) {
  return check_style(decls).not_initial;
}

bool has(const std::vector<std::string> & v, const char * name) {
  for (const std::string & s : v) {
    if (s == name) return true;
  }
  return false;
}

} // namespace

// The check asks exactly the ledger's unimplemented layout and inline longhands: counted here from the ledger itself.
TEST(Refusal, AsksEveryUnimplementedLayoutAndInlineLonghand) {
  size_t want = 0;
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    if ((e->role == GLAY_PROPERTY_LAYOUT || e->role == GLAY_PROPERTY_INLINE) && !e->alias_of && !e->implemented) want++;
  }
  ASSERT_GT(want, 100u);
  EXPECT_EQ(glay_refusal_check_count(styles().check()), want);
  EXPECT_EQ(glay_refusal_check_count(nullptr), 0u);
}

// An unstyled element gives no property a value other than its initial one; the properties markup computes no value for
// are refused as undecided (check_style() holds them to kUndecided), never taken as initial.
TEST(Refusal, AnUnstyledElementRefusesOnlyWhatMarkupCannotAnswerFor) {
  EXPECT_TRUE(refused("").empty());
}

// Declaring one of the undecided properties changes nothing: markup still has no value to compare, so it stays undecided.
TEST(Refusal, AnUndecidedPropertyStaysUndecidedWhenDeclared) {
  Collected c = check_style("-webkit-box-orient: vertical");
  EXPECT_TRUE(c.not_initial.empty());
}

TEST(Refusal, ANonInitialLayoutValueIsRefusedByName) {
  std::vector<std::string> r = refused("width: 10px");
  EXPECT_TRUE(has(r, "width"));
  // A logical property and the physical one sharing its slot are both asked.
  EXPECT_TRUE(has(r, "inline-size"));
  EXPECT_FALSE(has(r, "height"));
  // A style with no parent is the root's, whose display is blockified, so `block` is its initial value here.
  EXPECT_FALSE(has(refused("display: block"), "display"));
  EXPECT_TRUE(has(refused("display: flex"), "display"));
  EXPECT_TRUE(has(refused("letter-spacing: 1px"), "letter-spacing")); // an inline property
}

TEST(Refusal, TheInitialValueHoweverWrittenIsNotRefused) {
  EXPECT_TRUE(refused("width: auto").empty());
  EXPECT_TRUE(refused("margin-top: 0px").empty());
  EXPECT_TRUE(refused("display: initial").empty());
  EXPECT_TRUE(refused("letter-spacing: normal").empty());
}

TEST(Refusal, PaintAndNoneAndShorthandEntriesAreNeverRefused) {
  // background-color and color are paint; a shorthand is asked through its longhands, which are what is refused.
  EXPECT_TRUE(refused("background-color: red; color: blue").empty());
  std::vector<std::string> r = refused("margin: 3px");
  EXPECT_FALSE(has(r, "margin"));
  EXPECT_TRUE(has(r, "margin-top"));
  EXPECT_TRUE(has(r, "margin-left"));
}

TEST(Refusal, RefusalsComeInTheLedgersOrder) {
  std::vector<std::string> r = refused("width: 10px; display: flex; height: 3px");
  ASSERT_GE(r.size(), 3u);
  for (size_t i = 1; i < r.size(); i++) {
    EXPECT_LT(r[i - 1], r[i]);
  }
}

namespace {
bool stop_first(void * user, const GLAY_PropertyEntry *, GLAY_RefusalReason) {
  ++*static_cast<int *>(user);
  return false;
}
} // namespace

TEST(Refusal, ACallbackThatReturnsFalseStopsTheCheck) {
  GMARK_CSS_Computed_Style * s = styles().style("width: 10px; display: flex; height: 3px");
  int calls = 0;
  size_t count = 99;
  EXPECT_EQ(glay_refusal_check_style(styles().check(), s, stop_first, &calls, &count, nullptr), GLAY_OK);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(count, 1u);
  // NULL counts them all.
  EXPECT_EQ(glay_refusal_check_style(styles().check(), s, nullptr, nullptr, &count, nullptr), GLAY_OK);
  EXPECT_EQ(count, refused("width: 10px; display: flex; height: 3px").size() + kUndecided.size());
  gmark_css_computed_free(s);
}

// Strict fails on the first refusal in the ledger's order, for either reason, and the message says which. While markup
// computes no value for the -webkit-box properties, the first of them sorts before `display`, so it is the one named;
// when kUndecided empties, `display` (before inline-size and width) is, with the not-initial message.
TEST(Refusal, StrictFailsNamingTheFirstRefusedProperty) {
  GMARK_CSS_Computed_Style * s = styles().style("width: 10px; display: flex");
  GLAY_Error e{};
  EXPECT_EQ(glay_refusal_check_strict(styles().check(), s, &e), GLAY_ERR_UNSUPPORTED);
  ASSERT_NE(e.field, nullptr);
  EXPECT_EQ(e.result, GLAY_ERR_UNSUPPORTED);
  if (kUndecided.empty()) {
    EXPECT_STREQ(e.field, "display");
    EXPECT_NE(std::string(e.message).find("other than its initial"), std::string::npos);
  } else {
    EXPECT_EQ(std::string(e.field), kUndecided.front());
    EXPECT_NE(std::string(e.message).find("cannot be told"), std::string::npos);
  }
  gmark_css_computed_free(s);
}

TEST(Refusal, MissingArgumentsAreRefusedByName) {
  GLAY_Error e{};
  GLAY_RefusalCheck * c = reinterpret_cast<GLAY_RefusalCheck *>(1);
  EXPECT_EQ(glay_refusal_check_create(nullptr, nullptr, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "registry");
  EXPECT_EQ(c, nullptr);
  EXPECT_EQ(glay_refusal_check_create(styles().registry(), nullptr, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "out");
  GMARK_CSS_Computed_Style * s = styles().style("");
  EXPECT_EQ(glay_refusal_check_style(nullptr, s, nullptr, nullptr, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "check");
  EXPECT_EQ(glay_refusal_check_style(styles().check(), nullptr, nullptr, nullptr, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "style");
  EXPECT_EQ(glay_refusal_check_strict(nullptr, s, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_refusal_check_tree(nullptr, nullptr, nullptr, nullptr, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "check");
  GLAY_StyledTree empty{};
  empty.size = sizeof empty;
  EXPECT_EQ(glay_refusal_check_tree(styles().check(), &empty, nullptr, nullptr, nullptr, &e), GLAY_ERR_UNSUPPORTED);
  gmark_css_computed_free(s);
  glay_refusal_check_destroy(nullptr);
}

namespace {
void * no_malloc(void *, size_t) { return nullptr; }
void * no_calloc(void *, size_t, size_t) { return nullptr; }
void * no_realloc(void *, void *, size_t) { return nullptr; }
void no_free(void *, void *) {}
} // namespace

TEST(Refusal, OutOfMemoryMakingTheCheck) {
  GLAY_Allocator none{};
  none.malloc_fn = no_malloc;
  none.calloc_fn = no_calloc;
  none.realloc_fn = no_realloc;
  none.free_fn = no_free;
  GLAY_RefusalCheck * c = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_refusal_check_create(styles().registry(), &none, &c, &e), GLAY_ERR_OOM);
  EXPECT_EQ(c, nullptr);
}

namespace {
// A tree made here: the root R and its child C, with nodes outside it that a table might still report (styled.h
// says only that the root has no parent). Shape 0: the root has a next sibling S. Shape 1: the root has a parent X,
// and X a next sibling S. The walk must never reach S.
struct Fake {
  int shape = 0;
  int r = 0, c = 0, s = 0, x = 0;
  std::string decls(const void * n) const { return n == &r ? "width: 1px" : n == &c ? "height: 1px" : "display: flex"; }
};
GLAY_Node fake_root(void * u) { return &static_cast<Fake *>(u)->r; }
GLAY_Node fake_parent(void * u, GLAY_Node n) {
  Fake * f = static_cast<Fake *>(u);
  if (n == &f->c) return &f->r;
  if (n == &f->r && f->shape == 1) return &f->x;
  return nullptr;
}
GLAY_Node fake_first(void * u, GLAY_Node n) { Fake * f = static_cast<Fake *>(u); return n == &f->r ? &f->c : nullptr; }
GLAY_Node fake_next(void * u, GLAY_Node n) {
  Fake * f = static_cast<Fake *>(u);
  if (n == (f->shape == 0 ? static_cast<const void *>(&f->r) : &f->x)) return &f->s;
  return nullptr;
}
GLAY_NodeKind fake_kind(void *, GLAY_Node) { return GLAY_NODE_ELEMENT; }
GLAY_Result fake_style(void * u, GLAY_Node n, GLAY_Pseudo p, GMARK_CSS_Computed_Style ** out, uint64_t * v, GLAY_Error *) {
  *out = p == GLAY_PSEUDO_NONE ? styles().style(static_cast<Fake *>(u)->decls(n)) : nullptr;
  *v = *out ? 1 : 0;
  return GLAY_OK;
}
GLAY_Result fake_text(void *, GLAY_Node, const char **, size_t *, uint64_t *, GLAY_Error *) { return GLAY_ERR_INTERNAL; }
bool fake_collect(void * user, GLAY_Node, GLAY_Pseudo, const GLAY_PropertyEntry * p, GLAY_RefusalReason r) {
  if (r == GLAY_REFUSAL_NOT_INITIAL) static_cast<std::vector<std::string> *>(user)->push_back(p->name);
  return true;
}
} // namespace

TEST(Refusal, TheWalkNeverLeavesTheRoot) {
  for (int shape = 0; shape < 2; shape++) {
    Fake f;
    f.shape = shape;
    GLAY_StyledTree t{};
    t.size = sizeof t;
    t.user = &f;
    t.root = fake_root;
    t.parent = fake_parent;
    t.first_child = fake_first;
    t.next_sibling = fake_next;
    t.kind = fake_kind;
    t.style = fake_style;
    t.text = fake_text;
    std::vector<std::string> got;
    ASSERT_EQ(glay_refusal_check_tree(styles().check(), &t, fake_collect, &got, nullptr, nullptr), GLAY_OK) << shape;
    // R, then C; never S's display.
    EXPECT_EQ(got, (std::vector<std::string>{"inline-size", "width", "block-size", "height"})) << shape;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
