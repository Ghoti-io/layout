/**
 * @file
 *
 * The property ledger's interface: it holds exactly the properties of the markup pin this build links
 * (read through markup's own registry, not through the generator's input), in byte order, each found by
 * name; and every entry keeps the ledger's invariants (a step for each layout and inline entry, none for
 * the rest, saturation and rounding classes set exactly when implemented, an alias naming a real entry).
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css/css_registry.h>

#include <cstring>
#include <map>
#include <string>

namespace {

const GLAY_PropertyEntry * Find(const std::string & name) {
  // Copied into a buffer with no terminator after the name, so a lookup that reads past `length` is seen.
  std::string padded = name + "zzzz";
  return glay_property_ledger_find(padded.data(), name.size());
}

TEST(Ledger, HoldsExactlyThePropertiesOfThePinThisBuildLinks) {
  GMARK_CSS_Registry * registry = nullptr;
  ASSERT_EQ(gmark_css_registry_new(nullptr, &registry), GMARK_CSS_OK);
  size_t count = gmark_css_registry_generated_property_count();
  EXPECT_EQ(glay_property_ledger_count(), count);
  for (GMARK_CSS_Property_Id id = 1; id <= count; id++) {
    GMARK_CSS_Property_Info info;
    ASSERT_TRUE(gmark_css_registry_property_info(registry, id, &info));
    const GLAY_PropertyEntry * e = Find(std::string(info.name, info.name_length));
    ASSERT_NE(e, nullptr) << info.name;
    EXPECT_STREQ(e->module, info.source ? info.source : "") << info.name;
    EXPECT_EQ(e->role == GLAY_PROPERTY_SHORTHAND, info.longhand_count > 0 ||
        (info.alias_of && glay_property_ledger_find(e->alias_of, strlen(e->alias_of))->role == GLAY_PROPERTY_SHORTHAND))
        << info.name;
    EXPECT_EQ(e->alias_of != nullptr, info.alias_of != 0) << info.name;
  }
  gmark_css_registry_free(registry);
}

TEST(Ledger, IsInByteOrderAndEveryEntryIsFoundByItsName) {
  size_t n = glay_property_ledger_count();
  ASSERT_GT(n, 0u);
  for (size_t i = 0; i < n; i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    ASSERT_NE(e, nullptr);
    if (i > 0) {
      EXPECT_LT(strcmp(glay_property_ledger_at(i - 1)->name, e->name), 0) << e->name;
    }
    EXPECT_EQ(Find(e->name), e);
  }
  EXPECT_EQ(glay_property_ledger_at(n), nullptr);
  EXPECT_EQ(glay_property_ledger_find(nullptr, 0), nullptr);
  EXPECT_EQ(glay_property_ledger_find("width", 0), nullptr);
  EXPECT_EQ(Find("widt"), nullptr);
  EXPECT_EQ(Find("widthx"), nullptr);
  EXPECT_EQ(Find("WIDTH"), nullptr);
  EXPECT_EQ(Find("--"), nullptr);
  EXPECT_NE(Find("--*"), nullptr);
}

TEST(Ledger, EveryEntryKeepsTheLedgersInvariants) {
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    ASSERT_NE(e->steps, nullptr);
    ASSERT_NE(e->module, nullptr);
    switch (e->role) {
      case GLAY_PROPERTY_LAYOUT:
      case GLAY_PROPERTY_INLINE:
        EXPECT_STRNE(e->steps, "-") << e->name;
        EXPECT_NE(e->steps[0], '\0') << e->name;
        if (strcmp(e->steps, "?") == 0 || strcmp(e->steps, "out") == 0) {
          EXPECT_NE(e->note, nullptr) << e->name << ": an unscheduled or out-of-scope entry says why";
          EXPECT_FALSE(e->implemented) << e->name;
        }
        break;
      case GLAY_PROPERTY_NONE:
        EXPECT_NE(e->note, nullptr) << e->name << ": a none entry says whose it is";
        EXPECT_STREQ(e->steps, "-") << e->name;
        break;
      case GLAY_PROPERTY_PAINT:
      case GLAY_PROPERTY_SHORTHAND:
        EXPECT_STREQ(e->steps, "-") << e->name;
        break;
      default:
        ADD_FAILURE() << e->name << ": role " << (int)e->role;
    }
    bool set = e->saturation != GLAY_SATURATION_UNSET && e->rounding != GLAY_ROUNDING_UNSET;
    bool unset = e->saturation == GLAY_SATURATION_UNSET && e->rounding == GLAY_ROUNDING_UNSET;
    EXPECT_TRUE(e->implemented ? set : unset) << e->name;
    if (e->alias_of) {
      const GLAY_PropertyEntry * t = glay_property_ledger_find(e->alias_of, strlen(e->alias_of));
      ASSERT_NE(t, nullptr) << e->name;
      EXPECT_EQ(t->alias_of, nullptr) << e->name;
      EXPECT_EQ(t->role, e->role) << e->name;
      EXPECT_STREQ(t->steps, e->steps) << e->name;
    }
  }
}

TEST(Ledger, ClassifiesByTheMostSpecificRule) {
  // A logical group: both members of `size` share an entry, whatever module defines them.
  ASSERT_NE(Find("width"), nullptr);
  ASSERT_NE(Find("inline-size"), nullptr);
  EXPECT_EQ(Find("width")->role, GLAY_PROPERTY_LAYOUT);
  EXPECT_STREQ(Find("width")->steps, "3");
  EXPECT_TRUE(Find("width")->reads_length);
  EXPECT_STREQ(Find("margin-inline-start")->steps, Find("margin-left")->steps);
  // A property rule over its module's default: css-borders is paint, its widths are layout.
  EXPECT_EQ(Find("border-top-color")->role, GLAY_PROPERTY_PAINT);
  EXPECT_EQ(Find("border-top-width")->role, GLAY_PROPERTY_LAYOUT);
  // An alias takes its target's entry.
  ASSERT_NE(Find("-webkit-flex-direction")->alias_of, nullptr);
  EXPECT_STREQ(Find("-webkit-flex-direction")->alias_of, "flex-direction");
  EXPECT_STREQ(Find("-webkit-flex-direction")->steps, Find("flex-direction")->steps);
  EXPECT_EQ(Find("-webkit-flex-direction")->role, Find("flex-direction")->role);
  // The legacy box longhands are markup's supplement to the pin, laid out as flex at step 6; -webkit-box-orient is
  // also read for line clamp at step 3, where a vertical legacy box that clamps applies continue: -webkit-legacy.
  EXPECT_EQ(Find("-webkit-box-pack")->alias_of, nullptr);
  EXPECT_EQ(Find("-webkit-box-pack")->role, GLAY_PROPERTY_LAYOUT);
  EXPECT_STREQ(Find("-webkit-box-pack")->steps, "6");
  EXPECT_EQ(Find("-webkit-box-orient")->alias_of, nullptr);
  EXPECT_STREQ(Find("-webkit-box-orient")->steps, "3,6");
  // -webkit-box-direction is not in the pin at all; markup supplies it as both pinned browsers take it.
  ASSERT_NE(Find("-webkit-box-direction"), nullptr);
  EXPECT_EQ(Find("-webkit-box-direction")->role, GLAY_PROPERTY_LAYOUT);
  EXPECT_STREQ(Find("-webkit-box-direction")->steps, "6");
  EXPECT_EQ(Find("font-size")->role, GLAY_PROPERTY_INLINE);
  EXPECT_EQ(Find("margin")->role, GLAY_PROPERTY_SHORTHAND);
  EXPECT_FALSE(Find("z-index")->reads_length);
  // Block layout (step 3.1) implements the sizing, margin, padding and border-width longhands and display; a property
  // of a later step is not implemented.
  EXPECT_TRUE(Find("width")->implemented);
  EXPECT_TRUE(Find("margin-block-start")->implemented);
  EXPECT_TRUE(Find("display")->implemented);
  EXPECT_FALSE(Find("float")->implemented);
  EXPECT_FALSE(Find("vertical-align")->implemented);
  EXPECT_STREQ(Find("fit-tolerance")->steps, "out");       // ruled out of scope 2026-12-05
  EXPECT_STREQ(Find("scroll-marker-group")->steps, "4");
  EXPECT_STREQ(Find("math-style")->steps, "8.7"); // a slice, as step 7's
  EXPECT_STREQ(Find("math-shift")->steps, "8.7");
}

// Painting is scheduled in the same ledger (design.md §9): every paint entry names the steps that draw it, a none
// entry none, and a layout entry its drawing half where layout-paint reads the property itself.
TEST(Ledger, EveryPaintEntryHasAPaintingStep) {
  size_t paint = 0;
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    ASSERT_NE(e->paint_steps, nullptr) << e->name;
    if (e->role == GLAY_PROPERTY_PAINT) {
      paint++;
      EXPECT_STRNE(e->paint_steps, "-") << e->name;
    }
    if (e->role == GLAY_PROPERTY_NONE || e->role == GLAY_PROPERTY_SHORTHAND) {
      EXPECT_STREQ(e->paint_steps, "-") << e->name;
    }
  }
  EXPECT_GT(paint, 150u);
  EXPECT_STREQ(Find("background-color")->paint_steps, "5");
  EXPECT_STREQ(Find("box-shadow-color")->paint_steps, "5b"); // a property rule over its module's 5
  EXPECT_STREQ(Find("opacity")->steps, "4");                  // a stacking context
  EXPECT_STREQ(Find("opacity")->paint_steps, "5b");           // and its drawing half
  EXPECT_STREQ(Find("width")->paint_steps, "-");
  EXPECT_STREQ(Find("column-rule-color")->paint_steps, "6,7.PT3");
  EXPECT_STREQ(Find("-webkit-background-clip")->paint_steps, Find("background-clip")->paint_steps); // an alias
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// Step 7 is owned by its slices: every property of it that is still refused, or not drawn, with the slice that builds it.
// What the sources refuse beside properties is listed by tools/ledger/refusals.tsv.
TEST(Ledger, EveryPropertyOfStep7NamesTheSliceThatOwnsIt) {
  const std::map<std::string, std::string> want = {
      {"block-step-align", "7.Z6"},
      {"block-step-insert", "7.Z6"},
      {"block-step-round", "7.Z6"},
      {"block-step-size", "7.Z6"},
      {"border-boundary", "7.Z8"},
      {"border-collapse", "7.T4"},
      {"border-spacing", "7.T2"},
      {"box-snap", "7.Z7"},
      {"break-after", "7.B1"},
      {"break-before", "7.B1"},
      {"break-inside", "7.B3"},
      {"caption-side", "7.T5"},
      {"clear", "7.F2,7.F3"},
      {"column-count", "7.M1"},
      {"column-fill", "7.M1,7.M2"},
      {"column-height", "7.M4"},
      {"column-span", "7.M3"},
      {"column-width", "7.M1"},
      {"column-wrap", "7.M4"},
      {"copy-into", "7.P3"},
      {"empty-cells", "7.PT2"},
      {"float", "7.F2,7.F3"},
      {"float-defer", "7.Z4"},
      {"float-offset", "7.Z4"},
      {"float-reference", "7.Z4"},
      {"flow-from", "7.Z2"},
      {"flow-into", "7.Z2"},
      {"footnote-display", "7.Z5"},
      {"footnote-policy", "7.Z5"},
      {"line-grid", "7.Z7"},
      {"line-height-step", "7.Z6"},
      {"line-snap", "7.Z7"},
      {"margin-break", "7.B3"},
      {"orphans", "7.B2"},
      {"page", "7.P1"},
      {"page-break-after", "7.P1"},
      {"page-break-before", "7.P1"},
      {"page-break-inside", "7.P1"},
      {"region-fragment", "7.Z2"},
      {"shape-image-threshold", "7.F7"},
      {"shape-inside", "7.Z8"},
      {"shape-margin", "7.F7"},
      {"shape-outside", "7.F7"},
      {"shape-padding", "7.Z8"},
      {"string-set", "7.P3"},
      {"table-layout", "7.T2"},
      {"widows", "7.B2"},
      {"wrap-flow", "7.Z3"},
      {"wrap-through", "7.Z3"},
  };
  std::map<std::string, std::string> got;
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    const std::string steps = e->steps, paint = e->paint_steps;
    for (const std::string & s : {"," + steps + ",", "," + paint + ","}) {
      EXPECT_EQ(s.find(",7,"), std::string::npos) << e->name << " names step 7 and no slice of it";
    }
    if (!e->alias_of && !e->implemented && steps.find("7.") != std::string::npos) {
      got[e->name] = steps;
    }
    if (e->role == GLAY_PROPERTY_PAINT && !e->alias_of && steps == "-" && paint.rfind("7.", 0) == 0) {
      got[e->name] = paint;
    }
  }
  EXPECT_EQ(got, want);
}
