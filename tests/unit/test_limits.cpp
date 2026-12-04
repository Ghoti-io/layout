/**
 * @file
 *
 * The limits record: defaults for the zero fields and a hard maximum for each.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include <cstring>
#include <string>

namespace {

uint64_t * Slot(GLAY_Limits * l, unsigned i) {
  return (uint64_t *)l + i; // every field is a uint64_t, in the table's order
}

} // namespace

TEST(Limits, TheStructHasExactlyTheFieldsTheTableNames) {
  EXPECT_EQ(glay_limits_field_count() * sizeof(uint64_t), sizeof(GLAY_Limits));
}

TEST(Limits, EveryFieldHasAUsableDefaultAndAMaximumAboveIt) {
  for (unsigned i = 0; i < glay_limits_field_count(); i++) {
    const char * name = nullptr;
    uint64_t def = 0, max = 0;
    ASSERT_TRUE(glay_limits_field_info(i, &name, &def, &max));
    ASSERT_NE(name, nullptr);
    EXPECT_GT(def, 0u) << name << ": a default of 0 would mean no limit";
    EXPECT_GE(max, def) << name;
    EXPECT_LT(max, (uint64_t)1 << 32) << name << ": a limit that wide is no limit";
  }
  EXPECT_FALSE(glay_limits_field_info(glay_limits_field_count(), nullptr, nullptr, nullptr));
}

TEST(Limits, ZeroFieldsBecomeDefaultsAndNullIsAllDefaults) {
  GLAY_Limits zero = {}, out = {}, fromNull = {};
  GLAY_Error err = {};
  ASSERT_EQ(glay_limits_resolve(&zero, &out, &err), GLAY_OK);
  ASSERT_EQ(glay_limits_resolve(nullptr, &fromNull, &err), GLAY_OK);
  EXPECT_EQ(std::memcmp(&out, &fromNull, sizeof out), 0);
  for (unsigned i = 0; i < glay_limits_field_count(); i++) {
    uint64_t def = 0;
    ASSERT_TRUE(glay_limits_field_info(i, nullptr, &def, nullptr));
    EXPECT_EQ(*Slot(&out, i), def) << i;
  }
}

TEST(Limits, ASetFieldIsKeptAtAndBelowItsMaximumAndRefusedAbove) {
  for (unsigned i = 0; i < glay_limits_field_count(); i++) {
    const char * name = nullptr;
    uint64_t max = 0;
    ASSERT_TRUE(glay_limits_field_info(i, &name, nullptr, &max));
    GLAY_Limits in = {}, out = {};
    GLAY_Error err = {};
    *Slot(&in, i) = max;
    ASSERT_EQ(glay_limits_resolve(&in, &out, &err), GLAY_OK) << name;
    EXPECT_EQ(*Slot(&out, i), max) << name;
    *Slot(&in, i) = 1;
    ASSERT_EQ(glay_limits_resolve(&in, &out, &err), GLAY_OK) << name;
    EXPECT_EQ(*Slot(&out, i), 1u) << name;
    *Slot(&in, i) = max + 1;
    out = {};
    err = {};
    EXPECT_EQ(glay_limits_resolve(&in, &out, &err), GLAY_ERR_INVALID) << name;
    EXPECT_EQ(err.result, GLAY_ERR_INVALID) << name;
    EXPECT_STREQ(err.field, name) << "the error names the field that was too large";
    EXPECT_NE(err.message, nullptr);
    GLAY_Limits untouched = {};
    EXPECT_EQ(std::memcmp(&out, &untouched, sizeof out), 0) << name << ": a failure wrote the output";
  }
}

TEST(Limits, AFieldAtUint64MaxIsRefusedNotWrapped) {
  GLAY_Limits in = {}, out = {};
  *Slot(&in, 0) = UINT64_MAX;
  GLAY_Error err = {};
  EXPECT_EQ(glay_limits_resolve(&in, &out, &err), GLAY_ERR_INVALID);
}

TEST(Limits, ResolvingInPlaceWorksAndAMissingOutputIsInvalid) {
  GLAY_Limits l = {};
  ASSERT_EQ(glay_limits_resolve(&l, &l, nullptr), GLAY_OK);
  EXPECT_GT(l.max_depth, 0u);
  GLAY_Error err = {};
  EXPECT_EQ(glay_limits_resolve(&l, nullptr, &err), GLAY_ERR_INVALID);
  EXPECT_NE(err.message, nullptr);
  EXPECT_EQ(glay_limits_resolve(&l, nullptr, nullptr), GLAY_ERR_INVALID);
}

TEST(Limits, TheDepthDefaultAdmitsTheStackGatesHundredThousandDeepTree) {
  GLAY_Limits l = {};
  ASSERT_EQ(glay_limits_resolve(nullptr, &l, nullptr), GLAY_OK);
  EXPECT_GE(l.max_depth, 100000u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
