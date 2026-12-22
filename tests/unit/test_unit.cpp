/**
 * @file
 *
 * The 1/64 px unit: saturation at its range, the rounding of each operation, and
 * the conversions from a `double`.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include <cmath>
#include <cstdint>
#include <vector>
#include <limits>

namespace {

GLAY_Unit U(int64_t raw) {
  bool c = false;
  GLAY_Unit u = glay_unit_from_raw(raw, &c);
  EXPECT_FALSE(c) << raw;
  return u;
}

int32_t R(GLAY_Unit u) { return glay_unit_to_raw(u); }

} // namespace

TEST(UnitRange, TheRangeIsTwoToTheTwentyFiveMinusOneSixtyFourthPixel) {
  EXPECT_EQ(R(glay_unit_max()), INT32_MAX);
  EXPECT_EQ(R(glay_unit_min()), -INT32_MAX);
  EXPECT_EQ(glay_unit_to_px(glay_unit_max()), 33554432.0 - 1.0 / 64.0);
  EXPECT_EQ(glay_unit_to_px(glay_unit_min()), -(33554432.0 - 1.0 / 64.0));
  EXPECT_EQ(R(glay_unit_zero()), 0);
}

TEST(UnitRange, FromRawSaturatesOnEachSideOfBothPoints) {
  bool c = false;
  EXPECT_EQ(R(glay_unit_from_raw(INT32_MAX, &c)), INT32_MAX);
  EXPECT_FALSE(c);
  EXPECT_EQ(R(glay_unit_from_raw((int64_t)INT32_MAX + 1, &c)), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_from_raw(-(int64_t)INT32_MAX, &c)), -INT32_MAX);
  EXPECT_FALSE(c);
  EXPECT_EQ(R(glay_unit_from_raw(-(int64_t)INT32_MAX - 1, &c)), -INT32_MAX);
  EXPECT_TRUE(c) << "INT32_MIN is never produced";
  c = false;
  EXPECT_EQ(R(glay_unit_from_raw(INT64_MAX, &c)), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_from_raw(INT64_MIN, &c)), -INT32_MAX);
  EXPECT_TRUE(c);
}

TEST(UnitRange, WholePixelsSaturateAt33554432) {
  bool c = false;
  EXPECT_EQ(R(glay_unit_from_px_int(33554431, &c)), 33554431 * 64);
  EXPECT_FALSE(c);
  EXPECT_EQ(R(glay_unit_from_px_int(33554432, &c)), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_from_px_int(INT32_MIN, &c)), -INT32_MAX);
  EXPECT_TRUE(c);
}

TEST(UnitFlag, EveryOperationThatCanClampSetsItAndNoneClearsIt) {
  struct Op {
    const char * name;
    GLAY_Unit (*run)(bool *);
  };
  const Op ops[] = {
      {"add", [](bool * c) { return glay_unit_add(glay_unit_max(), U(1), c); }},
      {"add negative", [](bool * c) { return glay_unit_add(glay_unit_min(), U(-1), c); }},
      {"sub", [](bool * c) { return glay_unit_sub(glay_unit_max(), U(-1), c); }},
      {"sub negative", [](bool * c) { return glay_unit_sub(glay_unit_min(), U(1), c); }},
      {"mul_div", [](bool * c) { return glay_unit_mul_div(glay_unit_max(), 2, 1, GLAY_ROUND_ZERO, c); }},
      {"mul_div by zero", [](bool * c) { return glay_unit_mul_div(U(5), 1, 0, GLAY_ROUND_ZERO, c); }},
      {"from_raw", [](bool * c) { return glay_unit_from_raw((int64_t)INT32_MAX + 1, c); }},
      {"from_px_int", [](bool * c) { return glay_unit_from_px_int(INT32_MAX, c); }},
      {"from_px", [](bool * c) { GLAY_Unit u; glay_unit_from_px(1e12, &u, c); return u; }},
      {"from_measure", [](bool * c) { GLAY_Unit u; glay_unit_from_measure(1e12, &u, c); return u; }},
  };
  for (const Op & op : ops) {
    bool c = false;
    (void)op.run(&c);
    EXPECT_TRUE(c) << op.name << " clamped and did not say so";
    bool already = true;
    (void)op.run(&already);
    EXPECT_TRUE(already) << op.name << " cleared a flag that was set";
    (void)op.run(nullptr); // a caller that does not care passes NULL
  }
  bool c = false;
  (void)glay_unit_add(U(1), U(2), &c);
  (void)glay_unit_sub(U(1), U(2), &c);
  (void)glay_unit_mul_div(U(7), 1, 2, GLAY_ROUND_NEAREST, &c);
  EXPECT_FALSE(c) << "an exact result set the flag";
}

TEST(UnitArithmetic, AddAndSubtractAreExactInsideTheRangeAndSaturateOutsideIt) {
  bool c = false;
  EXPECT_EQ(R(glay_unit_add(U(100), U(-30), &c)), 70);
  EXPECT_EQ(R(glay_unit_sub(U(100), U(130), &c)), -30);
  EXPECT_EQ(R(glay_unit_add(U(INT32_MAX - 1), U(1), &c)), INT32_MAX);
  EXPECT_FALSE(c);
  EXPECT_EQ(R(glay_unit_add(U(INT32_MAX), U(1), &c)), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_add(glay_unit_max(), glay_unit_max(), &c)), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_sub(glay_unit_min(), glay_unit_max(), &c)), -INT32_MAX);
  EXPECT_TRUE(c);
}

TEST(UnitArithmetic, NegationIsExactAtBothEnds) {
  EXPECT_EQ(R(glay_unit_neg(glay_unit_max())), -INT32_MAX);
  EXPECT_EQ(R(glay_unit_neg(glay_unit_min())), INT32_MAX);
  EXPECT_EQ(R(glay_unit_neg(U(0))), 0);
}

TEST(UnitArithmetic, SaturationIsNotAssociative) {
  // max + 1 - 1 clamps at the first step, then comes back one short of max + 1 - 1 computed exactly.
  bool c1 = false, c2 = false;
  GLAY_Unit left = glay_unit_sub(glay_unit_add(glay_unit_max(), U(1), &c1), U(1), &c1);
  GLAY_Unit right = glay_unit_add(glay_unit_max(), glay_unit_sub(U(1), U(1), &c2), &c2);
  EXPECT_EQ(R(left), INT32_MAX - 1);
  EXPECT_TRUE(c1);
  EXPECT_EQ(R(right), INT32_MAX);
  EXPECT_FALSE(c2);
}

TEST(UnitMulDiv, EachRoundingModeAtBothSigns) {
  struct Row { int32_t a, b, c; int32_t zero, up, down, nearest; };
  const Row rows[] = {
      {7, 1, 2, 3, 4, 3, 4},
      {-7, 1, 2, -3, -3, -4, -4},
      {5, 1, 2, 2, 3, 2, 3},
      {-5, 1, 2, -2, -2, -3, -3},
      {7, -1, 2, -3, -3, -4, -4},
      {7, 1, -2, -3, -3, -4, -4},
      {-7, -1, -2, -3, -3, -4, -4},
      {7, 1, 3, 2, 3, 2, 2},
      {8, 1, 3, 2, 3, 2, 3},
      {9, 1, 3, 3, 3, 3, 3},
      {0, 5, 7, 0, 0, 0, 0},
  };
  for (const Row & r : rows) {
    bool c = false;
    EXPECT_EQ(R(glay_unit_mul_div(U(r.a), r.b, r.c, GLAY_ROUND_ZERO, &c)), r.zero) << r.a << "*" << r.b << "/" << r.c;
    EXPECT_EQ(R(glay_unit_mul_div(U(r.a), r.b, r.c, GLAY_ROUND_UP, &c)), r.up) << r.a << "*" << r.b << "/" << r.c;
    EXPECT_EQ(R(glay_unit_mul_div(U(r.a), r.b, r.c, GLAY_ROUND_DOWN, &c)), r.down) << r.a << "*" << r.b << "/" << r.c;
    EXPECT_EQ(R(glay_unit_mul_div(U(r.a), r.b, r.c, GLAY_ROUND_NEAREST, &c)), r.nearest) << r.a << "*" << r.b << "/" << r.c;
    EXPECT_FALSE(c);
  }
}

TEST(UnitMulDiv, TheIntermediateDoesNotOverflowBeforeTheClamp) {
  bool c = false;
  // 2^31-1 times 2^31-1 is under 2^62: exact in the intermediate, so dividing back is exact and unclamped.
  EXPECT_EQ(R(glay_unit_mul_div(glay_unit_max(), INT32_MAX, INT32_MAX, GLAY_ROUND_ZERO, &c)), INT32_MAX);
  EXPECT_FALSE(c);
  EXPECT_EQ(R(glay_unit_mul_div(glay_unit_min(), INT32_MAX, INT32_MAX, GLAY_ROUND_ZERO, &c)), -INT32_MAX);
  EXPECT_FALSE(c);
  // The most negative divisor and multiplier are legal.
  EXPECT_EQ(R(glay_unit_mul_div(U(64), INT32_MIN, INT32_MIN, GLAY_ROUND_ZERO, &c)), 64);
  EXPECT_FALSE(c);
  // 100% of the maximum is the maximum; 101% clamps.
  EXPECT_EQ(R(glay_unit_mul_div(glay_unit_max(), 100, 100, GLAY_ROUND_ZERO, &c)), INT32_MAX);
  EXPECT_FALSE(c);
  EXPECT_EQ(R(glay_unit_mul_div(glay_unit_max(), 101, 100, GLAY_ROUND_ZERO, &c)), INT32_MAX);
  EXPECT_TRUE(c);
}

TEST(UnitMulDiv, ADivisionByZeroSaturatesToTheSignAndSaysSo) {
  bool c = false;
  EXPECT_EQ(R(glay_unit_mul_div(U(5), 1, 0, GLAY_ROUND_ZERO, &c)), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_mul_div(U(-5), 1, 0, GLAY_ROUND_ZERO, &c)), -INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  EXPECT_EQ(R(glay_unit_mul_div(U(0), 1, 0, GLAY_ROUND_ZERO, &c)), 0);
  EXPECT_FALSE(c) << "zero over zero is zero, not a clamp";
}

TEST(UnitFromPx, ASpecifiedLengthTruncatesTowardZero) {
  GLAY_Unit u;
  bool c = false;
  ASSERT_TRUE(glay_unit_from_px(0.5, &u, &c));
  EXPECT_EQ(R(u), 32);
  ASSERT_TRUE(glay_unit_from_px(1.0 / 64.0, &u, &c));
  EXPECT_EQ(R(u), 1);
  ASSERT_TRUE(glay_unit_from_px(1.0 / 64.0 * 1.9, &u, &c));
  EXPECT_EQ(R(u), 1);
  ASSERT_TRUE(glay_unit_from_px(-1.0 / 64.0 * 1.9, &u, &c));
  EXPECT_EQ(R(u), -1) << "toward zero, not floor";
  ASSERT_TRUE(glay_unit_from_px(-0.01, &u, &c));
  EXPECT_EQ(R(u), 0);
  ASSERT_TRUE(glay_unit_from_px(-0.0, &u, &c));
  EXPECT_EQ(R(u), 0);
  EXPECT_FALSE(c);
}

// The conversion is written without a 64-bit integer conversion (32-bit x86 has none but the x87 unit's); here it is
// against the same arithmetic done in 64-bit integers, over every magnitude and at the ends of the range.
TEST(UnitFromPx, IsTheSnapAndTheRoundingDoneInIntegersAtEveryMagnitude) {
  auto expected = [](double v, GLAY_Round mode, bool * clamped) {
    double s = v * 1048576.0;
    int64_t t = (int64_t)s;
    double frac = s - (double)t;
    if (frac >= 0.5) t++;
    else if (frac <= -0.5) t--;
    return R(glay_unit_from_raw(glay_unit_div_(t, 16384, mode), clamped));
  };
  std::vector<double> values;
  const double step = 1.0 / 1048576.0; // 2^-20 px
  for (double edge : {0.0, 1.0 / 64.0, 1024.0, 4096.0, 33554431.984375, 33554432.0, 67108864.0, 4294967296.0, 1e12}) {
    for (int k = -3; k <= 3; k++) {
      for (double half : {-0.5 * step, -0.25 * step, 0.0, 0.25 * step, 0.5 * step}) {
        double v = edge + k * step + half;
        values.push_back(v);
        values.push_back(-v);
        values.push_back(edge + k / 64.0);
        values.push_back(-(edge + k / 64.0));
      }
    }
  }
  uint64_t state = 1;
  for (int i = 0; i < 200000; i++) { // a fixed sequence, the magnitude from 2^-22 to 2^26 px
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    double v = (double)(state >> 11) / 9007199254740992.0 * (double)(1ULL << (i % 49)) / 4194304.0;
    values.push_back(state & 1 ? v : -v);
  }
  for (double v : values) {
    for (GLAY_Round mode : {GLAY_ROUND_ZERO, GLAY_ROUND_UP}) {
      GLAY_Unit u;
      bool c = false, want_c = false;
      ASSERT_TRUE(mode == GLAY_ROUND_ZERO ? glay_unit_from_px(v, &u, &c) : glay_unit_from_measure(v, &u, &c));
      int32_t want = expected(v, mode, &want_c);
      ASSERT_EQ(R(u), want) << v << " " << (int)mode;
      ASSERT_EQ(c, want_c) << v << " " << (int)mode;
    }
  }
}

TEST(UnitFromPx, ADecimalTimesAnIntegerIsNotTruncatedAUnitShort) {
  // 4.35 * 100 is 434.99999999999994 in a double; 435 px is 27840 units.
  volatile double a = 4.35, b = 100.0;
  double v = a * b;
  ASSERT_NE(v, 435.0) << "the test needs the inexact product";
  GLAY_Unit u;
  bool c = false;
  ASSERT_TRUE(glay_unit_from_px(v, &u, &c));
  EXPECT_EQ(R(u), 435 * 64);
  ASSERT_TRUE(glay_unit_from_measure(v, &u, &c));
  EXPECT_EQ(R(u), 435 * 64) << "a measure that is exact must not round up a unit";
  EXPECT_FALSE(c);
}

TEST(UnitFromPx, AUlpEitherSideOfAMultipleOfOneSixtyFourthIsThatMultiple) {
  for (int32_t k : {1, 7, 64, 6400, 123456, 33554431}) {
    double exact = (double)k / 64.0;
    GLAY_Unit u;
    bool c = false;
    for (double v : {exact, std::nextafter(exact, 1e300), std::nextafter(exact, -1e300), exact + 1e-9, exact - 1e-9}) {
      ASSERT_TRUE(glay_unit_from_px(v, &u, &c));
      EXPECT_EQ(R(u), k) << k << " " << v;
      ASSERT_TRUE(glay_unit_from_measure(v, &u, &c));
      EXPECT_EQ(R(u), k) << k << " " << v << " (measure)";
    }
  }
}

TEST(UnitFromPx, ASnapStepOffIsOneUnitOffInTheDocumentedDirection) {
  const double step = 1.0 / 1048576.0; // 2^-20
  GLAY_Unit u;
  bool c = false;
  const double exact = 100.0;
  ASSERT_TRUE(glay_unit_from_px(exact + step, &u, &c));
  EXPECT_EQ(R(u), 6400);
  ASSERT_TRUE(glay_unit_from_px(exact - step, &u, &c));
  EXPECT_EQ(R(u), 6399) << "one snap step below a multiple truncates down";
}

TEST(UnitFromPx, TheRangeSaturatesAndNotANumberIsRefused) {
  GLAY_Unit u = glay_unit_zero();
  bool c = false;
  ASSERT_TRUE(glay_unit_from_px(33554432.0 - 1.0 / 64.0, &u, &c));
  EXPECT_EQ(R(u), INT32_MAX);
  EXPECT_FALSE(c);
  ASSERT_TRUE(glay_unit_from_px(33554432.0, &u, &c));
  EXPECT_EQ(R(u), INT32_MAX);
  EXPECT_TRUE(c);
  c = false;
  ASSERT_TRUE(glay_unit_from_px(-33554432.0, &u, &c));
  EXPECT_EQ(R(u), -INT32_MAX);
  EXPECT_TRUE(c);
  for (double v : {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), 1e300, -1e300, 5e18 / 1048576.0}) {
    c = false;
    ASSERT_TRUE(glay_unit_from_px(v, &u, &c));
    EXPECT_EQ(R(u), v > 0 ? INT32_MAX : -INT32_MAX) << v;
    EXPECT_TRUE(c) << v;
  }
  u.raw = 12345; // sentinel: a refused value leaves the output alone
  c = false;
  EXPECT_FALSE(glay_unit_from_px(std::nan(""), &u, &c));
  EXPECT_EQ(R(u), 12345);
  EXPECT_FALSE(glay_unit_from_measure(std::nan(""), &u, &c));
  EXPECT_EQ(R(u), 12345);
  EXPECT_FALSE(c);
}

TEST(UnitFromMeasure, ARoundsUpSoAnExactMeasureAndEveryWiderOneFits) {
  GLAY_Unit u;
  bool c = false;
  ASSERT_TRUE(glay_unit_from_measure(100.0, &u, &c));
  EXPECT_EQ(R(u), 6400);
  ASSERT_TRUE(glay_unit_from_measure(100.0 + 1.0 / 1048576.0, &u, &c));
  EXPECT_EQ(R(u), 6401) << "a measure a snap step over a multiple rounds up";
  ASSERT_TRUE(glay_unit_from_measure(100.0 + 1.0 / 64.0, &u, &c));
  EXPECT_EQ(R(u), 6401);
  ASSERT_TRUE(glay_unit_from_measure(100.0078, &u, &c));
  EXPECT_EQ(R(u), 6401) << "the case that wraps if it is truncated to 100.0";
  ASSERT_TRUE(glay_unit_from_measure(-100.001, &u, &c));
  EXPECT_EQ(R(u), -6400) << "toward +infinity";
  ASSERT_TRUE(glay_unit_from_measure(0.0, &u, &c));
  EXPECT_EQ(R(u), 0);
  EXPECT_FALSE(c);
}

TEST(UnitFromMeasure, NeverNarrowerThanTheMeasureBeyondTheSnapAndNeverMoreThanAUnitWider) {
  uint64_t state = 0x9E3779B97F4A7C15ull;
  for (int i = 0; i < 200000; i++) {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    double v = (double)(state >> 11) / 9007199254740992.0 * 1e6; // [0, 1e6)
    GLAY_Unit u;
    bool c = false;
    ASSERT_TRUE(glay_unit_from_measure(v, &u, &c));
    double w = glay_unit_to_px(u);
    ASSERT_GE(w, v - 1.0 / 1048576.0) << v;
    ASSERT_LT(w, v + 1.0 / 64.0 + 1.0 / 1048576.0) << v;
    ASSERT_FALSE(c);
  }
}

TEST(UnitCssPx, WhatIsReadIsWhatSettingItGives) {
  for (double ratio : {0.5, 1.0, 1.1, 1.25, 4.0 / 3, 1.5, 1.75, 2.25, 3.0, 64.0}) {
    uint64_t state = 0x9E3779B97F4A7C15ull;
    for (int i = -70000; i < 70000; i++) {
      state = state * 6364136223846793005ull + 1442695040888963407ull;
      for (int32_t raw : {(int32_t)i, (int32_t)(state >> 33), -(int32_t)(state >> 33)}) {
        bool c = false;
        ASSERT_EQ(R(glay_unit_from_css_px(glay_unit_to_css_px(U(raw), ratio), ratio, &c)), raw) << ratio;
        ASSERT_FALSE(c);
      }
    }
  }
}

TEST(UnitCssPx, TheNearestUnitAndTheBounds) {
  bool c = false;
  EXPECT_EQ(R(glay_unit_from_css_px(10, 1.5, &c)), 15 * 64);
  EXPECT_EQ(R(glay_unit_from_css_px(1.0 / 64, 1.5, &c)), 2) << "a half is away from zero";
  EXPECT_EQ(R(glay_unit_from_css_px(-1.0 / 64, 1.5, &c)), -2);
  EXPECT_EQ(R(glay_unit_from_css_px(1.0 / 64, 1.25, &c)), 1);
  EXPECT_EQ(R(glay_unit_from_css_px(std::nan(""), 1.5, &c)), 0);
  EXPECT_FALSE(c);
  // The largest length is 2^25 device px: 2^25 / ratio CSS px.
  for (double ratio : {1.0, 1.5, 3.0}) {
    c = false;
    EXPECT_LT(R(glay_unit_from_css_px(33554431 / ratio, ratio, &c)), GLAY_UNIT_MAX_RAW);
    EXPECT_FALSE(c);
    EXPECT_EQ(R(glay_unit_from_css_px(33554433 / ratio, ratio, &c)), GLAY_UNIT_MAX_RAW);
    EXPECT_TRUE(c);
    EXPECT_EQ(R(glay_unit_from_css_px(-1e300, ratio, &c)), -GLAY_UNIT_MAX_RAW);
  }
}

TEST(UnitCompare, OrderAndExtremes) {
  EXPECT_EQ(glay_unit_cmp(U(1), U(2)), -1);
  EXPECT_EQ(glay_unit_cmp(U(2), U(2)), 0);
  EXPECT_EQ(glay_unit_cmp(U(3), U(2)), 1);
  EXPECT_EQ(R(glay_unit_max_of(U(-3), U(2))), 2);
  EXPECT_EQ(R(glay_unit_min_of(U(-3), U(2))), -3);
  EXPECT_EQ(glay_unit_cmp(glay_unit_min(), glay_unit_max()), -1);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
