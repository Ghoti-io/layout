/**
 * @file
 *
 * The version the library reports.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include <string>

TEST(Version, LinkedLibraryMatchesTheHeaders) {
  EXPECT_STREQ(glay_version_string(), GLAY_VERSION_STRING);
  EXPECT_EQ(glay_version_number(), GLAY_VERSION_NUMBER);
}

TEST(Version, NumberPacksOneBytePerComponent) {
  EXPECT_EQ(GLAY_MAKE_VERSION(1, 2, 3), 0x010203u);
  EXPECT_EQ(glay_version_number(),
      GLAY_MAKE_VERSION(
          GLAY_VERSION_MAJOR, GLAY_VERSION_MINOR, GLAY_VERSION_PATCH));
}

TEST(Version, StringBeginsWithTheNumericComponents) {
  const std::string numbers = std::to_string(GLAY_VERSION_MAJOR) + "." +
      std::to_string(GLAY_VERSION_MINOR) + "." +
      std::to_string(GLAY_VERSION_PATCH);
  EXPECT_EQ(std::string(glay_version_string()).rfind(numbers, 0), 0u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
