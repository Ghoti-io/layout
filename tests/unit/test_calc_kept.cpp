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

// Every length a layout reads keeps markup's unresolved calculation (design.md §2.1): a percentage resolved at layout
// time is resolved once, there, from the expression the author wrote, so markup must not fold it at compute time. The
// check runs over every length-reading layout and inline longhand of the ledger, so a pin that adds one is checked too.

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_math.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/markup/css/css_style.h>

#include <cstdio>
#include <cstring>
#include <set>
#include <string>

namespace {

// Every form through which a grammar of the pin reaches a layout-time <length-percentage>. The first is the plain one.
const char * const kForms[] = {
    "calc(50% - 3px)",
    "inset(calc(50% - 3px))",                     // a basic shape (shape-outside, clip-path, offset-path, object-view-box)
    "translate(calc(50% - 3px))",                 // a transform function
    "linear-gradient(red calc(50% - 3px), blue)", // a gradient's stop, in an image
    "calc(50% - 3px) calc(50% - 3px)",            // a pair (position-like grammars)
    "xywh(0 0 calc(50% - 3px) 1px)",
    "circle(calc(50% - 3px))",
    "path('M 0 0') calc(50% - 3px)",
    "fade(calc(50% - 3px))", // text-overflow
};

// Properties whose percentage CSS resolves at computed-value time, so markup folds it: font-size (CSS Fonts 4: a
// percentage is of the parent's font size, and the computed value is an absolute length) and line-height (CSS Inline 3:
// a <length-percentage> computes to an absolute length).
const std::set<std::string> kComputeTime = {"font-size", "line-height"};

// Length-reading properties whose grammar admits no layout-time <length-percentage> in any form: a <length> only
// (the border widths, border-spacing, block-step-size, column-height, column-width (Multicol 2: `auto | <length>`),
// clip's edges, contain-intrinsic-*, line-height-step,
// line-padding, overflow-clip-margin-*, perspective, tab-size, float's snap functions, the leader in string-set's
// content list), a <percentage> that is a
// number's and not a length's (font-width, opacity, scale, zoom, text-fit), or no length a layout resolves
// (copy-into, filter, list-style-type). The ledger's flag over-includes on purpose (design.md §9); this is what that
// leaves. A pin that gives one of them a percentage moves it out of this list, and the test says so.
const std::set<std::string> kNoLayoutPercentage = {"block-step-size", "border-block-end-width",
    "border-block-start-width", "border-bottom-width", "border-inline-end-width", "border-inline-start-width",
    "border-left-width", "border-right-width", "border-spacing", "border-top-width", "clip", "column-height",
    "column-width", "contain-intrinsic-block-size", "contain-intrinsic-height", "contain-intrinsic-inline-size",
    "contain-intrinsic-width", "copy-into", "filter", "float", "font-width", "line-height-step",
    "line-padding", "list-style-type", "opacity", "overflow-clip-margin-block-end", "overflow-clip-margin-block-start",
    "overflow-clip-margin-bottom", "overflow-clip-margin-inline-end", "overflow-clip-margin-inline-start",
    "overflow-clip-margin-left", "overflow-clip-margin-right", "overflow-clip-margin-top", "perspective", "scale",
    "scroll-margin-block-end", "scroll-margin-block-start", "scroll-margin-bottom", "scroll-margin-inline-end",
    "scroll-margin-inline-start", "scroll-margin-left", "scroll-margin-right", "scroll-margin-top", "string-set",
    "tab-size", "text-fit", "zoom"};

struct Found {
  size_t math = 0;    // calculations
  size_t kept = 0;    // of them, those that kept a percentage
  size_t percent = 0; // bare percentages
};

void walk(const GMARK_CSS_Value * v, Found & f) {
  if (!v) return;
  if (v->math) {
    f.math++;
    if (v->math->has_percent) f.kept++;
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE) f.percent++;
  for (size_t i = 0; i < v->child_count; i++) walk(&v->children[i], f);
}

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

// The properties checked: the ledger's length-reading layout and inline longhands.
bool asked(const GLAY_PropertyEntry * e) {
  return !e->alias_of && e->reads_length && (e->role == GLAY_PROPERTY_LAYOUT || e->role == GLAY_PROPERTY_INLINE);
}

} // namespace

TEST(CalcKept, EveryLayoutTimePercentageKeepsItsCalculation) {
  Styles styles;
  std::set<std::string> none;
  size_t properties = 0, plain = 0;
  bool c = false;
  GLAY_Unit basis{};
  ASSERT_TRUE(glay_unit_from_px(200, &basis, &c));
  GLAY_Unit want{};
  ASSERT_TRUE(glay_unit_from_px(97, &want, &c)); // 50% of 200 px, less 3 px
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    if (!asked(e)) continue;
    properties++;
    GMARK_CSS_Property_Id id = styles.id(e->name);
    ASSERT_NE(id, 0u) << e->name;
    size_t accepted = 0;
    for (size_t f = 0; f < sizeof kForms / sizeof kForms[0]; f++) {
      std::string decls = std::string(e->name) + ": " + kForms[f];
      GMARK_CSS_Computed_Style * s = styles.style(decls);
      ASSERT_NE(s, nullptr) << decls;
      bool initial = false;
      ASSERT_EQ(gmark_css_computed_is_initial_status(s, id, &initial), GMARK_CSS_OK) << decls;
      // A calculation with a percentage in it is never an initial value: initial means markup dropped the declaration.
      if (!initial) {
        accepted++;
        const GMARK_CSS_Value * v = gmark_css_computed_root(s, id);
        Found found;
        walk(v, found);
        if (kComputeTime.count(e->name)) {
          EXPECT_EQ(found.math + found.percent, 0u) << decls << ": a compute-time percentage is folded to a length";
        } else {
          EXPECT_GT(found.kept, 0u) << decls << ": the calculation's percentage is not kept";
          if (f == 0 && v && v->math) {
            // The plain form, where it is the whole value (not an item of a list such as translate's), goes through
            // layout's reader once, at layout time, to what the author wrote.
            plain++;
            GLAY_Unit got{};
            GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
            bool clamped = false;
            ASSERT_EQ(glay_length_resolve(v, nullptr, 1.0, &got, &kind, &clamped, nullptr), GLAY_OK) << decls;
            EXPECT_EQ(kind, GLAY_LENGTH_NEEDS_BASIS) << decls;
            ASSERT_EQ(glay_length_resolve(v, &basis, 1.0, &got, &kind, &clamped, nullptr), GLAY_OK) << decls;
            EXPECT_EQ(kind, GLAY_LENGTH_RESOLVED) << decls;
            EXPECT_EQ(glay_unit_cmp(got, want), 0) << decls << ": " << glay_unit_to_px(got) << " px";
          }
        }
      }
      gmark_css_computed_free(s);
    }
    if (!accepted) none.insert(e->name);
  }
  // A property no form reaches either takes no layout-time percentage (listed above, with why) or needs a form added.
  EXPECT_EQ(none, kNoLayoutPercentage);
  EXPECT_GT(properties, 100u);
  EXPECT_GE(plain, 49u); // 49 at markup de5dfd47 (50 before column-width lost its percentage); a drop means the plain
                         // form stopped reaching the reader
  std::printf("calc-kept: %zu properties, %zu read whole through the length reader\n", properties, plain);
}

// Neither list names a property the check does not ask, so neither can excuse one.
TEST(CalcKept, TheListsNameOnlyAskedProperties) {
  for (const std::set<std::string> * list : {&kComputeTime, &kNoLayoutPercentage}) {
    for (const std::string & name : *list) {
      const GLAY_PropertyEntry * e = glay_property_ledger_find(name.c_str(), name.size());
      ASSERT_NE(e, nullptr) << name;
      EXPECT_TRUE(asked(e)) << name;
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
