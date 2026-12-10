/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 */

// glay_length_resolve(): computed lengths, percentages and kept calculations from markup, to the unit (design.md §2.1).

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/markup/css/css_style.h>

#include <cstring>
#include <string>

namespace {

// One registry and context for every case: a style computed from declaration text alone, no element.
class Styles {
public:
  Styles() {
    EXPECT_EQ(gmark_css_registry_new(nullptr, &registry_), GMARK_CSS_OK);
    env_ = gmark_css_environment_default();
    GMARK_CSS_Compute_Options options = gmark_css_compute_options_default();
    EXPECT_EQ(gmark_css_compute_context_new(registry_, &env_, &options, &context_, nullptr), GMARK_CSS_OK);
  }
  ~Styles() {
    gmark_css_compute_context_free(context_);
    gmark_css_registry_free(registry_);
  }
  Styles(const Styles &) = delete;
  Styles & operator=(const Styles &) = delete;

  // The computed style of `decls`; the caller frees it.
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

  GMARK_CSS_Property_Id id(const char * name) const {
    return gmark_css_registry_find_property(registry_, name, std::strlen(name));
  }

private:
  GMARK_CSS_Registry * registry_ = nullptr;
  GMARK_CSS_Environment env_{};
  GMARK_CSS_Compute_Context * context_ = nullptr;
};

const Styles & styles() {
  static Styles s;
  return s;
}

struct Read {
  GLAY_Result result;
  GLAY_LengthKind kind;
  GLAY_Unit length;
  bool clamped;
};

// Resolve `property: value` against `basis_px` (negative: no basis).
Read read(const char * property, const std::string & value, double basis_px) {
  GMARK_CSS_Computed_Style * style = styles().style(std::string(property) + ": " + value);
  Read r{GLAY_ERR_INTERNAL, GLAY_LENGTH_NOT_LENGTH, glay_unit_zero(), false};
  if (!style) return r;
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, styles().id(property));
  EXPECT_NE(v, nullptr) << property << ": " << value;
  if (v) {
    GLAY_Unit basis = glay_unit_zero();
    bool c = false;
    if (basis_px >= 0) {
      EXPECT_TRUE(glay_unit_from_px(basis_px, &basis, &c));
    }
    r.result = glay_length_resolve(v, basis_px >= 0 ? &basis : nullptr, 1.0, &r.length, &r.kind, &r.clamped, nullptr);
  }
  gmark_css_computed_free(style);
  return r;
}

GLAY_Unit px(double v) {
  GLAY_Unit u = glay_unit_zero();
  bool c = false;
  EXPECT_TRUE(glay_unit_from_px(v, &u, &c));
  return u;
}

void expect_length(const Read & r, GLAY_Unit want, const std::string & what) {
  ASSERT_EQ(r.result, GLAY_OK) << what;
  ASSERT_EQ(r.kind, GLAY_LENGTH_RESOLVED) << what;
  EXPECT_EQ(glay_unit_cmp(r.length, want), 0) << what << ": got " << glay_unit_to_px(r.length) << " px, want " << glay_unit_to_px(want);
}

} // namespace

TEST(Length, PxZeroAndRelativeUnitsComputedByMarkup) {
  expect_length(read("width", "10px", -1), px(10), "10px");
  expect_length(read("width", "0", -1), glay_unit_zero(), "0");
  expect_length(read("width", "2em", -1), px(32), "2em at the initial 16px font-size");
  expect_length(read("width", "1in", -1), px(96), "1in");
  // A computed length is truncated toward zero to 1/64 px: 1/128 px is below the grid.
  expect_length(read("width", "calc(1px / 128)", -1), glay_unit_zero(), "1/128 px");
  expect_length(read("margin-left", "-10.3px", -1), px(-10.3), "a negative length truncates toward zero");
}

TEST(Length, PercentageNeedsBasis) {
  expect_length(read("width", "50%", 200), px(100), "50% of 200");
  Read r = read("width", "50%", -1);
  ASSERT_EQ(r.result, GLAY_OK);
  EXPECT_EQ(r.kind, GLAY_LENGTH_NEEDS_BASIS);
  r = read("width", "calc(50% - 3px)", -1);
  ASSERT_EQ(r.result, GLAY_OK);
  EXPECT_EQ(r.kind, GLAY_LENGTH_NEEDS_BASIS);
}

TEST(Length, KeptCalculationResolvedAndRangeChecked) {
  expect_length(read("width", "calc(50% - 3px)", 200), px(97), "calc(50% - 3px) of 200");
  expect_length(read("width", "calc(2em + 25%)", 64), px(48), "the em resolved at compute time, the % here");
  // width takes no negative length: the calculation is range-checked to its slot when used (Values 4, 10.12).
  expect_length(read("width", "calc(10px - 50%)", 200), glay_unit_zero(), "clamped to the slot's lower bound");
  // margin takes negative lengths, so the same calculation stays negative there.
  expect_length(read("margin-left", "calc(10px - 50%)", 200), px(-90), "a margin keeps its sign");
  expect_length(read("width", "min(50%, 30px)", 200), px(30), "min()");
  expect_length(read("width", "max(50%, 30px)", 200), px(100), "max()");
}

TEST(Length, KeywordsAreNotLengths) {
  Read r = read("width", "auto", 200);
  ASSERT_EQ(r.result, GLAY_OK);
  EXPECT_EQ(r.kind, GLAY_LENGTH_NOT_LENGTH);
  r = read("max-width", "none", 200);
  ASSERT_EQ(r.result, GLAY_OK);
  EXPECT_EQ(r.kind, GLAY_LENGTH_NOT_LENGTH);
}

// The reason percentages go through markup (design.md §2). A length is snapped to 2^-20 px with ties away from zero and
// then truncated to 1/64, so a product that is exactly half a 2^-20 step below a 1/64 boundary must round up onto it; a product
// computed a ulp low lands below the tie and truncates a whole unit short. With a basis of 3/64 px the percentage
// 100 * (2^15 j - 1) / (3 * 2^15) % gives exactly j/64 - 2^-21 px, and that percentage is not a double, so markup folds it with a
// remainder. Every j must come out j units; the naive p / 100 * basis over the folded double must miss at least once over the same
// population, or the population cannot tell the two apart and this test proves nothing.
TEST(Length, FoldedPercentageExactAtTheGridTie) {
  int naive_misses = 0;
  for (int j = 1; j <= 256; ++j) {
    long long odd = 32768LL * j - 1;
    if (odd % 3 == 0) continue; // the percentage would be a double, with nothing to fold
    std::string decl = "width: calc(100% * " + std::to_string(odd) + " / 98304)";
    GMARK_CSS_Computed_Style * style = styles().style(decl);
    ASSERT_NE(style, nullptr) << decl;
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, styles().id("width"));
    ASSERT_NE(v, nullptr) << decl;
    bool c = false;
    GLAY_Unit basis = glay_unit_from_raw(3, &c);
    GLAY_Unit got = glay_unit_zero();
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    ASSERT_EQ(glay_length_resolve(v, &basis, 1.0, &got, &kind, &c, nullptr), GLAY_OK) << decl;
    ASSERT_EQ(kind, GLAY_LENGTH_RESOLVED) << decl;
    EXPECT_EQ(glay_unit_cmp(got, glay_unit_from_raw(j, &c)), 0) << decl << ": got " << glay_unit_to_px(got) * 64 << "/64";
    if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
      GLAY_Unit naive = glay_unit_zero();
      ASSERT_TRUE(glay_unit_from_px(v->number / 100.0 * glay_unit_to_px(basis), &naive, &c));
      if (glay_unit_cmp(naive, got) != 0) ++naive_misses;
    }
    gmark_css_computed_free(style);
  }
  EXPECT_GT(naive_misses, 0) << "the population no longer separates markup's resolution from p / 100 * basis";
}

TEST(Length, SaturatesAndSaysSo) {
  Read r = read("width", "1e9px", -1);
  ASSERT_EQ(r.result, GLAY_OK);
  ASSERT_EQ(r.kind, GLAY_LENGTH_RESOLVED);
  EXPECT_TRUE(r.clamped);
  EXPECT_EQ(glay_unit_cmp(r.length, glay_unit_max()), 0);
  r = read("width", "calc(200% + 1px)", 33000000.0);
  ASSERT_EQ(r.result, GLAY_OK);
  EXPECT_TRUE(r.clamped);
}

TEST(Length, RefusesWhatIsNotAComputedValue) {
  GLAY_Unit out = glay_unit_zero();
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Error error{};
  EXPECT_EQ(glay_length_resolve(nullptr, nullptr, 1.0, &out, &kind, nullptr, &error), GLAY_ERR_INVALID);
  EXPECT_EQ(error.result, GLAY_ERR_INVALID);
  GMARK_CSS_Value v;
  std::memset(&v, 0, sizeof v);
  v.kind = GMARK_CSS_VAL_DIMENSION;
  v.number = 2;
  v.unit = GMARK_CSS_UNIT_PX;
  EXPECT_EQ(glay_length_resolve(&v, nullptr, 1.0, nullptr, &kind, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_length_resolve(&v, nullptr, 1.0, &out, nullptr, nullptr, nullptr), GLAY_ERR_INVALID);
  // A length in em is a specified value, not a computed one.
  v.unit = GMARK_CSS_UNIT_EM;
  error = GLAY_Error{};
  EXPECT_EQ(glay_length_resolve(&v, nullptr, 1.0, &out, &kind, nullptr, &error), GLAY_ERR_INTERNAL);
  EXPECT_NE(error.message, nullptr);
  v.unit = GMARK_CSS_UNIT_PX;
  v.number = 0.0 / 0.0;
  EXPECT_EQ(glay_length_resolve(&v, nullptr, 1.0, &out, &kind, nullptr, nullptr), GLAY_ERR_INTERNAL);
  // A calculation with a term only the cascade resolves (an em, from the specified value), even with a basis.
  GMARK_CSS_Computed_Style * style = styles().style("width: calc(1em + 10%)");
  ASSERT_NE(style, nullptr);
  GMARK_CSS_Cascade_Entry entry;
  ASSERT_TRUE(gmark_css_computed_specified(style, styles().id("width"), &entry));
  const GMARK_CSS_Value * specified = gmark_css_value_set_root(entry.set);
  ASSERT_NE(specified, nullptr);
  ASSERT_NE(specified->math, nullptr);
  GLAY_Unit basis = px(100);
  EXPECT_EQ(glay_length_resolve(specified, &basis, 1.0, &out, &kind, nullptr, nullptr), GLAY_ERR_INTERNAL);
  gmark_css_computed_free(style);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
