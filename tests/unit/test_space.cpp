/**
 * @file
 *
 * Logical geometry, the constraint space, the exclusion space and the dependency report:
 * the logical-to-physical map in every writing mode and direction (expected values from CSS
 * Writing Modes 4's abstract-to-physical table, not from markup, whose sides the code asks),
 * margin collapsing by CSS 2.1 section 8.3.1, and the cache key's boundaries.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>

#include <cstdlib>

namespace {

GLAY_Unit U(int px) { return glay_unit_from_px_int(px, nullptr); }
GLAY_Unit R(int64_t raw) { return glay_unit_from_raw(raw, nullptr); }
int32_t Raw(GLAY_Unit u) { return glay_unit_to_raw(u); }

GMARK_CSS_Flow Flow(GMARK_CSS_Writing_Mode wm, GMARK_CSS_Direction dir,
    GMARK_CSS_Text_Orientation to = GMARK_CSS_TEXT_ORIENTATION_MIXED) {
  GMARK_CSS_Flow f;
  f.writing_mode = wm;
  f.direction = dir;
  f.text_orientation = to;
  return f;
}

struct MapCase {
  GMARK_CSS_Writing_Mode wm;
  GMARK_CSS_Direction dir;
  GMARK_CSS_Text_Orientation to;
  int x, y, w, h;
};

// Container 1000 x 600; the rectangle is at inline 10, block 20, inline size 100, block size 50.
// horizontal-tb: inline is x (from the left for ltr, the right for rtl), block is y from the top.
// vertical-rl and sideways-rl: block is x from the right; inline is y from the top (ltr) or bottom (rtl).
// vertical-lr: block is x from the left; inline as vertical-rl.
// sideways-lr: block is x from the left; inline is y from the bottom (ltr) or top (rtl).
// upright text in a vertical mode uses ltr whatever `direction` says (Writing Modes 4, 5.1).
const MapCase kMap[] = {
  {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED, 10, 20, 100, 50},
  {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_RTL, GMARK_CSS_TEXT_ORIENTATION_MIXED, 890, 20, 100, 50},
  {GMARK_CSS_WRITING_MODE_VERTICAL_RL, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED, 930, 10, 50, 100},
  {GMARK_CSS_WRITING_MODE_VERTICAL_RL, GMARK_CSS_DIRECTION_RTL, GMARK_CSS_TEXT_ORIENTATION_MIXED, 930, 490, 50, 100},
  {GMARK_CSS_WRITING_MODE_VERTICAL_LR, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED, 20, 10, 50, 100},
  {GMARK_CSS_WRITING_MODE_VERTICAL_LR, GMARK_CSS_DIRECTION_RTL, GMARK_CSS_TEXT_ORIENTATION_MIXED, 20, 490, 50, 100},
  {GMARK_CSS_WRITING_MODE_SIDEWAYS_RL, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED, 930, 10, 50, 100},
  {GMARK_CSS_WRITING_MODE_SIDEWAYS_RL, GMARK_CSS_DIRECTION_RTL, GMARK_CSS_TEXT_ORIENTATION_MIXED, 930, 490, 50, 100},
  {GMARK_CSS_WRITING_MODE_SIDEWAYS_LR, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED, 20, 490, 50, 100},
  {GMARK_CSS_WRITING_MODE_SIDEWAYS_LR, GMARK_CSS_DIRECTION_RTL, GMARK_CSS_TEXT_ORIENTATION_MIXED, 20, 10, 50, 100},
  {GMARK_CSS_WRITING_MODE_VERTICAL_RL, GMARK_CSS_DIRECTION_RTL, GMARK_CSS_TEXT_ORIENTATION_UPRIGHT, 930, 10, 50, 100},
};

TEST(Geometry, LogicalToPhysicalInEveryWritingModeAndDirection) {
  GLAY_LogicalRect r;
  r.offset.inline_offset = U(10);
  r.offset.block_offset = U(20);
  r.size.inline_size = U(100);
  r.size.block_size = U(50);
  for (const MapCase & c : kMap) {
    GMARK_CSS_Flow f = Flow(c.wm, c.dir, c.to);
    GLAY_PhysicalRect p;
    bool clamped = false;
    ASSERT_EQ(glay_logical_to_physical(&f, U(1000), U(600), &r, &p, &clamped), GLAY_OK);
    SCOPED_TRACE(testing::Message() << "wm " << c.wm << " dir " << c.dir << " to " << c.to);
    EXPECT_EQ(Raw(p.x), Raw(U(c.x)));
    EXPECT_EQ(Raw(p.y), Raw(U(c.y)));
    EXPECT_EQ(Raw(p.width), Raw(U(c.w)));
    EXPECT_EQ(Raw(p.height), Raw(U(c.h)));
    EXPECT_FALSE(clamped);
    EXPECT_EQ(glay_flow_inline_is_horizontal(&f), c.wm == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB);
  }
}

TEST(Geometry, AFarEdgePlacementSaturatesAndSaysSo) {
  GMARK_CSS_Flow f = Flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_RTL);
  GLAY_LogicalRect r;
  r.offset.inline_offset = glay_unit_neg(glay_unit_max());
  r.offset.block_offset = U(0);
  r.size.inline_size = U(1);
  r.size.block_size = U(1);
  GLAY_PhysicalRect p;
  bool clamped = false;
  ASSERT_EQ(glay_logical_to_physical(&f, glay_unit_max(), U(10), &r, &p, &clamped), GLAY_OK);
  EXPECT_TRUE(clamped);
  EXPECT_EQ(Raw(p.x), Raw(glay_unit_sub(glay_unit_max(), U(1), nullptr)));
  // A left-to-right placement reads the offset as it is: nothing to clamp.
  f.direction = GMARK_CSS_DIRECTION_LTR;
  clamped = false;
  ASSERT_EQ(glay_logical_to_physical(&f, glay_unit_max(), U(10), &r, &p, &clamped), GLAY_OK);
  EXPECT_FALSE(clamped);
}

TEST(Geometry, RefusesAMissingArgumentOrAFlowOutsideTheEnumerations) {
  GMARK_CSS_Flow f = Flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_LTR);
  GLAY_LogicalRect r{};
  GLAY_PhysicalRect p;
  EXPECT_EQ(glay_logical_to_physical(nullptr, U(1), U(1), &r, &p, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_logical_to_physical(&f, U(1), U(1), nullptr, &p, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_logical_to_physical(&f, U(1), U(1), &r, nullptr, nullptr), GLAY_ERR_INVALID);
  f.writing_mode = (GMARK_CSS_Writing_Mode)5;
  EXPECT_EQ(glay_logical_to_physical(&f, U(1), U(1), &r, &p, nullptr), GLAY_ERR_INVALID);
  f.writing_mode = GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
  f.direction = (GMARK_CSS_Direction)2;
  EXPECT_EQ(glay_logical_to_physical(&f, U(1), U(1), &r, &p, nullptr), GLAY_ERR_INVALID);
  f.direction = GMARK_CSS_DIRECTION_LTR;
  f.text_orientation = (GMARK_CSS_Text_Orientation)3;
  EXPECT_EQ(glay_logical_to_physical(&f, U(1), U(1), &r, &p, nullptr), GLAY_ERR_INVALID);
}

// CSS 2.1 8.3.1: the largest positive margin plus the most negative one; all negative, the most negative.
TEST(MarginStrut, CollapsesByTheLargestPositiveAndMostNegative) {
  GLAY_MarginStrut s{};
  EXPECT_EQ(Raw(glay_margin_strut_sum(&s)), 0);
  glay_margin_strut_append(&s, U(10));
  glay_margin_strut_append(&s, U(30));
  glay_margin_strut_append(&s, U(20));
  EXPECT_EQ(Raw(glay_margin_strut_sum(&s)), Raw(U(30)));
  glay_margin_strut_append(&s, U(-5));
  glay_margin_strut_append(&s, U(-20));
  EXPECT_EQ(Raw(glay_margin_strut_sum(&s)), Raw(U(10)));
  GLAY_MarginStrut n{};
  glay_margin_strut_append(&n, U(-5));
  glay_margin_strut_append(&n, U(-20));
  glay_margin_strut_append(&n, U(0));
  EXPECT_EQ(Raw(glay_margin_strut_sum(&n)), Raw(U(-20)));
}

int g_fail_alloc = 0;
void * FailMalloc(void *, size_t n) { return g_fail_alloc ? nullptr : malloc(n); }
void * FailCalloc(void *, size_t a, size_t b) { return g_fail_alloc ? nullptr : calloc(a, b); }
void * FailRealloc(void *, void * p, size_t n) { return g_fail_alloc ? nullptr : realloc(p, n); }
void FailFree(void *, void * p) { free(p); }
const GLAY_Allocator kFailing = {nullptr, FailMalloc, FailCalloc, FailRealloc, FailFree};

GLAY_Exclusion Ex(int i, int b, int is, int bs, GLAY_ExclusionSide side) {
  GLAY_Exclusion e;
  e.rect.offset.inline_offset = U(i);
  e.rect.offset.block_offset = U(b);
  e.rect.size.inline_size = U(is);
  e.rect.size.block_size = U(bs);
  e.side = side;
  return e;
}

TEST(Exclusions, CopyCountCompareAndCount) {
  GLAY_Exclusion list[2] = {Ex(0, 0, 50, 20, GLAY_EXCLUSION_INLINE_START), Ex(200, 0, 40, 10, GLAY_EXCLUSION_INLINE_END)};
  GLAY_ExclusionSpace * a = nullptr;
  GLAY_ExclusionSpace * b = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, list, 2, &a, nullptr), GLAY_OK);
  list[1].rect.size.block_size = U(11); // the space copied the list
  ASSERT_EQ(glay_exclusions_create(nullptr, list, 2, &b, nullptr), GLAY_OK);
  EXPECT_EQ(glay_exclusions_count(a), 2u);
  EXPECT_EQ(Raw(glay_exclusions_at(a, 1)->rect.size.block_size), Raw(U(10)));
  EXPECT_EQ(glay_exclusions_at(a, 2), nullptr);
  EXPECT_FALSE(glay_exclusions_equal(a, b));
  EXPECT_TRUE(glay_exclusions_equal(a, a));
  list[1].rect.size.block_size = U(10);
  GLAY_ExclusionSpace * c = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, list, 2, &c, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_exclusions_equal(a, c));
  list[1].side = GLAY_EXCLUSION_INLINE_START;
  GLAY_ExclusionSpace * d = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, list, 2, &d, nullptr), GLAY_OK);
  EXPECT_FALSE(glay_exclusions_equal(a, d));
  GLAY_ExclusionSpace * empty = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, nullptr, 0, &empty, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_exclusions_equal(empty, nullptr));
  EXPECT_FALSE(glay_exclusions_equal(a, nullptr));
  EXPECT_EQ(glay_exclusions_count(nullptr), 0u);
  EXPECT_EQ(glay_exclusions_ref(a), a);
  glay_exclusions_unref(a); // two references, two drops: the sanitizers see a leak or a double free
  glay_exclusions_unref(a);
  glay_exclusions_unref(b);
  glay_exclusions_unref(c);
  glay_exclusions_unref(d);
  glay_exclusions_unref(empty);
  glay_exclusions_unref(nullptr);
}

TEST(Exclusions, RefusesBadInputAndReportsOutOfMemory) {
  GLAY_Exclusion bad = Ex(0, 0, -1, 1, GLAY_EXCLUSION_INLINE_START);
  GLAY_ExclusionSpace * s = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_exclusions_create(nullptr, &bad, 1, &s, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "rect");
  bad = Ex(0, 0, 1, -1, GLAY_EXCLUSION_INLINE_START);
  EXPECT_EQ(glay_exclusions_create(nullptr, &bad, 1, &s, &e), GLAY_ERR_INVALID);
  bad = Ex(0, 0, 1, 1, (GLAY_ExclusionSide)2);
  EXPECT_EQ(glay_exclusions_create(nullptr, &bad, 1, &s, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "side");
  EXPECT_EQ(glay_exclusions_create(nullptr, nullptr, 1, &s, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_exclusions_create(nullptr, nullptr, 0, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_exclusions_create(nullptr, &bad, SIZE_MAX, &s, &e), GLAY_ERR_INVALID); // the side is checked first
  GLAY_Exclusion ok = Ex(0, 0, 1, 1, GLAY_EXCLUSION_INLINE_END);
  g_fail_alloc = 1;
  EXPECT_EQ(glay_exclusions_create(&kFailing, &ok, 1, &s, &e), GLAY_ERR_OOM);
  g_fail_alloc = 0;
  EXPECT_EQ(e.result, GLAY_ERR_OOM);
}

TEST(Space, InitIsHorizontalLtrAndIndefiniteAndChecksClean) {
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  EXPECT_EQ(s.size, sizeof(s));
  EXPECT_EQ(s.flow.writing_mode, GMARK_CSS_WRITING_MODE_HORIZONTAL_TB);
  EXPECT_EQ(s.available_inline.kind, GLAY_SIZE_INDEFINITE);
  EXPECT_EQ(s.exclusions, nullptr);
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
}

TEST(Space, CheckNamesTheFieldThatIsWrong) {
  GLAY_ConstraintSpace s;
  GLAY_Error e{};
  struct Case {
    void (*plant)(GLAY_ConstraintSpace *);
    const char * field;
  } cases[] = {
    {[](GLAY_ConstraintSpace * p) { p->size = 1; }, "size"},
    {[](GLAY_ConstraintSpace * p) { p->flow.writing_mode = (GMARK_CSS_Writing_Mode)9; }, "flow"},
    {[](GLAY_ConstraintSpace * p) { p->available_inline.kind = (GLAY_SizeKind)4; }, "available_inline"},
    {[](GLAY_ConstraintSpace * p) { p->available_block = {GLAY_SIZE_DEFINITE, U(-1)}; }, "available_block"},
    {[](GLAY_ConstraintSpace * p) { p->percent_inline.kind = GLAY_SIZE_MIN_CONTENT; }, "percent_inline"},
    {[](GLAY_ConstraintSpace * p) { p->percent_block.kind = GLAY_SIZE_MAX_CONTENT; }, "percent_block"},
    {[](GLAY_ConstraintSpace * p) { p->fixed_inline = {GLAY_SIZE_DEFINITE, U(-3)}; }, "fixed_inline"},
    {[](GLAY_ConstraintSpace * p) { p->fixed_block.kind = GLAY_SIZE_MIN_CONTENT; }, "fixed_block"},
    {[](GLAY_ConstraintSpace * p) { p->scrollport.inline_size.kind = GLAY_SIZE_MIN_CONTENT; }, "scrollport"},
    {[](GLAY_ConstraintSpace * p) { p->scrollport.block_size = {GLAY_SIZE_DEFINITE, U(-1)}; }, "scrollport"},
    {[](GLAY_ConstraintSpace * p) { p->margin_strut.positive = U(-1); }, "margin_strut"},
    {[](GLAY_ConstraintSpace * p) { p->margin_strut.negative = U(1); }, "margin_strut"},
    {[](GLAY_ConstraintSpace * p) { p->text_group.align = GLAY_TEXT_GROUP_CENTER + 1; }, "text_group"},
    {[](GLAY_ConstraintSpace * p) { p->text_group.space = U(-1); }, "text_group"},
    {[](GLAY_ConstraintSpace * p) { p->baseline_shim.start = U(-1); }, "baseline_shim"},
    {[](GLAY_ConstraintSpace * p) { p->baseline_shim.end = U(-1); }, "baseline_shim"},
    {[](GLAY_ConstraintSpace * p) { p->fragmentainer.kind = (GLAY_FragmentationKind)4; }, "fragmentainer"},
    {[](GLAY_ConstraintSpace * p) {
       p->fragmentainer.kind = GLAY_FRAGMENTATION_PAGE;
       p->fragmentainer.block_offset = U(-1);
     },
        "fragmentainer"},
  };
  for (const Case & c : cases) {
    glay_space_init(&s);
    c.plant(&s);
    e = GLAY_Error{};
    EXPECT_EQ(glay_space_check(&s, &e), GLAY_ERR_INVALID) << c.field;
    EXPECT_STREQ(e.field, c.field);
  }
  // A negative definite size is wrong; a negative value under an indefinite kind is never read.
  glay_space_init(&s);
  s.available_inline.value = U(-5);
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  // An available size may be a min- or max-content constraint.
  s.available_inline.kind = GLAY_SIZE_MIN_CONTENT;
  s.available_block.kind = GLAY_SIZE_MAX_CONTENT;
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  EXPECT_EQ(glay_space_check(nullptr, nullptr), GLAY_ERR_INVALID);
  s.flex_block = GLAY_FLEX_BLOCK_STRETCH;
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  s.flex_block = GLAY_FLEX_BLOCK_STRETCH + 1;
  e = GLAY_Error{};
  EXPECT_EQ(glay_space_check(&s, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "flex_block");
}

TEST(Space, FieldNamesAndSizeFields) {
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_AVAILABLE_INLINE), "available_inline");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_ENVIRONMENT), "environment");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_LINE_CLAMP), "line_clamp");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_SCROLLPORT), "scrollport");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_TEXT_GROUP), "text_group");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_FLEX_BLOCK), "flex_block");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_BASELINE_SHIM), "baseline_shim");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_CONTENT_INLINE), "content_inline");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_SUBGRID), "subgrid");
  EXPECT_EQ(glay_space_field_name(GLAY_FIELD_COUNT), nullptr);
  EXPECT_EQ(glay_space_field_name((GLAY_SpaceField)-1), nullptr);
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  EXPECT_EQ(glay_space_size_field(&s, GLAY_FIELD_FIXED_BLOCK), &s.fixed_block);
  EXPECT_EQ(glay_space_size_field(&s, GLAY_FIELD_FLOW), nullptr);
  for (int f = 0; f < GLAY_FIELD_SIZE_COUNT; f++) {
    EXPECT_NE(glay_space_size_field(&s, (GLAY_SpaceField)f), nullptr) << f;
  }
}

TEST(Environment, EqualByVersionAndEveryField) {
  GLAY_Environment a{1, U(800), U(600), U(15), U(10), 0, nullptr, 0};
  GLAY_Environment b = a;
  EXPECT_TRUE(glay_environment_equal(&a, &b));
  b.viewport_width = U(801); // the caller forgot to bump the version: still a different input
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b = a;
  b.version = 2;
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b = a;
  GLAY_ViewSource src{};
  b.view = &src;
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b = a;
  b.scrollbar_thickness = U(0);
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b = a;
  b.scrollbar_thin_thickness = U(0);
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b = a;
  b.scrollbar_placement = GLAY_SCROLLBAR_RL_LEFT;
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b = a;
  b.device_pixel_ratio = 2;
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  b.device_pixel_ratio = 1; // 0 and 1 are the same ratio, and so is anything not finite and positive
  EXPECT_TRUE(glay_environment_equal(&a, &b));
  b.device_pixel_ratio = -3;
  EXPECT_TRUE(glay_environment_equal(&a, &b));
  b = a;
  b.viewport_height = U(1);
  EXPECT_FALSE(glay_environment_equal(&a, &b));
  EXPECT_TRUE(glay_environment_equal(nullptr, nullptr));
  EXPECT_FALSE(glay_environment_equal(&a, nullptr));
}

GLAY_ConstraintSpace Definite(int inline_px) {
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  s.available_inline = {GLAY_SIZE_DEFINITE, U(inline_px)};
  return s;
}

// "The available inline size, anywhere at or above 412 px": the boundaries are inclusive.
TEST(Deps, AnIntervalAdmitsItsBoundsAndNothingPastThem) {
  GLAY_ConstraintSpace key = Definite(500);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  ASSERT_EQ(glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(412), glay_unit_max()), GLAY_OK);
  ASSERT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_OK);
  GLAY_ConstraintSpace s = Definite(412);
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  s.available_inline.value = glay_unit_sub(U(412), R(1), nullptr);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  s.available_inline.value = glay_unit_max();
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  // The kind is part of the dependency: a max-content constraint is not "a size of at least 412".
  s.available_inline.kind = GLAY_SIZE_MAX_CONTENT;
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  // A field never read may change freely.
  s = Definite(600);
  s.available_block = {GLAY_SIZE_DEFINITE, U(7)};
  s.flow.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
}

TEST(Deps, ExactNarrowsToOneValueAndARepeatedRangeIntersects) {
  GLAY_Dependencies d;
  glay_deps_init(&d);
  ASSERT_EQ(glay_deps_range(&d, GLAY_FIELD_PERCENT_INLINE, U(100), U(300)), GLAY_OK);
  ASSERT_EQ(glay_deps_range(&d, GLAY_FIELD_PERCENT_INLINE, U(200), U(400)), GLAY_OK);
  EXPECT_EQ(Raw(d.lo[GLAY_FIELD_PERCENT_INLINE]), Raw(U(200)));
  EXPECT_EQ(Raw(d.hi[GLAY_FIELD_PERCENT_INLINE]), Raw(U(300)));
  ASSERT_EQ(glay_deps_exact(&d, GLAY_FIELD_PERCENT_INLINE, U(250)), GLAY_OK);
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  key.percent_inline = {GLAY_SIZE_DEFINITE, U(250)};
  GLAY_ConstraintSpace s = key;
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  s.percent_inline.value = glay_unit_add(U(250), R(1), nullptr);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  EXPECT_EQ(glay_deps_range(&d, GLAY_FIELD_FLOW, U(0), U(1)), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_deps_range(&d, GLAY_FIELD_PERCENT_INLINE, U(2), U(1)), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_deps_exact(&d, GLAY_FIELD_COUNT, U(0)), GLAY_ERR_INVALID);
  EXPECT_FALSE(glay_deps_has(&d, GLAY_FIELD_COUNT));
}

TEST(Deps, EveryOtherFieldIsComparedForEquality) {
  GLAY_Exclusion one = Ex(0, 0, 10, 10, GLAY_EXCLUSION_INLINE_START);
  GLAY_ExclusionSpace * ex1 = nullptr;
  GLAY_ExclusionSpace * ex2 = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, &one, 1, &ex1, nullptr), GLAY_OK);
  ASSERT_EQ(glay_exclusions_create(nullptr, &one, 1, &ex2, nullptr), GLAY_OK);
  GLAY_Environment env1{1, U(800), U(600), U(0), U(0), 0, nullptr, 0};
  GLAY_Environment env2{2, U(800), U(600), U(0), U(0), 0, nullptr, 0};
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  key.exclusions = ex1;
  key.environment = &env1;
  struct Case {
    GLAY_SpaceField field;
    void (*change)(GLAY_ConstraintSpace *, void *);
    void * arg;
  } cases[] = {
    {GLAY_FIELD_FLOW, [](GLAY_ConstraintSpace * p, void *) { p->flow.direction = GMARK_CSS_DIRECTION_RTL; }, nullptr},
    {GLAY_FIELD_FLOW, [](GLAY_ConstraintSpace * p, void *) { p->flow.text_orientation = GMARK_CSS_TEXT_ORIENTATION_UPRIGHT; }, nullptr},
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->bfc_offset.block_offset = U(1); }, nullptr},
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->bfc_offset.inline_offset = U(1); }, nullptr},
    {GLAY_FIELD_EXCLUSIONS, [](GLAY_ConstraintSpace * p, void *) { p->exclusions = nullptr; }, nullptr},
    {GLAY_FIELD_MARGIN_STRUT, [](GLAY_ConstraintSpace * p, void *) { p->margin_strut.positive = U(1); }, nullptr},
    {GLAY_FIELD_MARGIN_STRUT, [](GLAY_ConstraintSpace * p, void *) { p->margin_strut.negative = U(-1); }, nullptr},
    {GLAY_FIELD_FRAGMENTAINER, [](GLAY_ConstraintSpace * p, void *) { p->fragmentainer.kind = GLAY_FRAGMENTATION_PAGE; }, nullptr},
    {GLAY_FIELD_ENVIRONMENT, [](GLAY_ConstraintSpace * p, void * a) { p->environment = (const GLAY_Environment *)a; }, &env2},
    {GLAY_FIELD_LINE_CLAMP, [](GLAY_ConstraintSpace * p, void *) { p->line_clamp.active = true; }, nullptr},
    {GLAY_FIELD_LINE_CLAMP, [](GLAY_ConstraintSpace * p, void *) { p->line_clamp.lines = 2; }, nullptr},
    {GLAY_FIELD_LINE_CLAMP, [](GLAY_ConstraintSpace * p, void *) { p->line_clamp.skip = 1; }, nullptr},
    {GLAY_FIELD_LINE_CLAMP, [](GLAY_ConstraintSpace * p, void *) { p->line_clamp.follows = true; }, nullptr},
    {GLAY_FIELD_TEXT_GROUP, [](GLAY_ConstraintSpace * p, void *) { p->text_group.align = GLAY_TEXT_GROUP_END; }, nullptr},
    {GLAY_FIELD_TEXT_GROUP, [](GLAY_ConstraintSpace * p, void *) { p->text_group.space = U(1); }, nullptr},
    {GLAY_FIELD_FLEX_BLOCK, [](GLAY_ConstraintSpace * p, void *) { p->flex_block = GLAY_FLEX_BLOCK_INDEFINITE; }, nullptr},
    {GLAY_FIELD_FLEX_BLOCK, [](GLAY_ConstraintSpace * p, void *) { p->flex_block = GLAY_FLEX_BLOCK_CONTENT; }, nullptr},
    {GLAY_FIELD_BASELINE_SHIM, [](GLAY_ConstraintSpace * p, void *) { p->baseline_shim.start = U(1); }, nullptr},
    {GLAY_FIELD_BASELINE_SHIM, [](GLAY_ConstraintSpace * p, void *) { p->baseline_shim.end = U(1); }, nullptr},
    {GLAY_FIELD_CONTENT_INLINE, [](GLAY_ConstraintSpace * p, void *) { p->content_inline = true; }, nullptr},
    {GLAY_FIELD_SCROLLPORT, [](GLAY_ConstraintSpace * p, void *) { p->scrollport.block_size = {GLAY_SIZE_DEFINITE, U(0)}; }, nullptr},
    {GLAY_FIELD_SCROLLPORT, [](GLAY_ConstraintSpace * p, void *) { p->scrollport.inline_size = {GLAY_SIZE_DEFINITE, U(5)}; }, nullptr},
  };
  for (const Case & c : cases) {
    GLAY_Dependencies d;
    glay_deps_init(&d);
    ASSERT_EQ(glay_deps_exact(&d, c.field, U(0)), GLAY_OK);
    EXPECT_TRUE(glay_deps_has(&d, c.field));
    GLAY_ConstraintSpace s = key;
    EXPECT_TRUE(glay_deps_admits(&d, &key, &s)) << glay_space_field_name(c.field);
    c.change(&s, c.arg);
    EXPECT_FALSE(glay_deps_admits(&d, &key, &s)) << glay_space_field_name(c.field);
    GLAY_Dependencies none;
    glay_deps_init(&none);
    EXPECT_TRUE(glay_deps_admits(&none, &key, &s)) << glay_space_field_name(c.field);
  }
  // Equal contents in another allocation are the same exclusions.
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_EXCLUSIONS, U(0));
  GLAY_ConstraintSpace s = key;
  s.exclusions = ex2;
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  // In a fragmentainer, its size and the box's offset in it matter; outside one they are not read.
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_FRAGMENTAINER, U(0));
  GLAY_ConstraintSpace k2 = key;
  k2.fragmentainer = {GLAY_FRAGMENTATION_COLUMN, U(300), U(0)};
  s = k2;
  s.fragmentainer.block_offset = U(10);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.block_size = U(301);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = key;
  s.fragmentainer.block_size = U(5);
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  // A scrollport size's value is read only where it is definite.
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_SCROLLPORT, U(0));
  s = key;
  s.scrollport.inline_size.value = U(7);
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  glay_exclusions_unref(ex1);
  glay_exclusions_unref(ex2);
}

TEST(Deps, MergeIsTheUnionOfFieldsAndTheIntersectionOfIntervals) {
  GLAY_Dependencies a;
  GLAY_Dependencies b;
  glay_deps_init(&a);
  glay_deps_init(&b);
  glay_deps_range(&a, GLAY_FIELD_AVAILABLE_INLINE, U(100), U(500));
  glay_deps_range(&b, GLAY_FIELD_AVAILABLE_INLINE, U(300), U(900));
  glay_deps_exact(&b, GLAY_FIELD_FLOW, U(0));
  glay_deps_range(&b, GLAY_FIELD_FIXED_BLOCK, U(0), U(10));
  glay_deps_merge(&a, &b);
  EXPECT_TRUE(glay_deps_has(&a, GLAY_FIELD_FLOW));
  EXPECT_TRUE(glay_deps_has(&a, GLAY_FIELD_FIXED_BLOCK));
  EXPECT_FALSE(glay_deps_has(&a, GLAY_FIELD_EXCLUSIONS));
  EXPECT_EQ(Raw(a.lo[GLAY_FIELD_AVAILABLE_INLINE]), Raw(U(300)));
  EXPECT_EQ(Raw(a.hi[GLAY_FIELD_AVAILABLE_INLINE]), Raw(U(500)));
  EXPECT_EQ(Raw(a.hi[GLAY_FIELD_FIXED_BLOCK]), Raw(U(10)));
}

// Under-reporting is the defect a cache cannot recover from, so a report that does not hold the space
// it was made for, or names a field that does not exist, is caught and admits nothing.
TEST(Deps, AReportThatDoesNotHoldItsOwnSpaceIsADefectAndAdmitsNothing) {
  GLAY_ConstraintSpace key = Definite(500);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(600), U(700));
  GLAY_Error e{};
  EXPECT_EQ(glay_deps_check(&d, &key, &e), GLAY_ERR_INTERNAL);
  EXPECT_STREQ(e.field, "available_inline");
  GLAY_ConstraintSpace s = Definite(650);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  // Two disjoint reads of one field leave it empty: nothing is admitted, not even the key.
  glay_deps_init(&d);
  glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(0), U(10));
  glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(20), U(30));
  EXPECT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_ERR_INTERNAL);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &key));
  // An interval under an indefinite size is not read, so it cannot fail to hold it.
  GLAY_ConstraintSpace ind;
  glay_space_init(&ind);
  glay_deps_init(&d);
  glay_deps_range(&d, GLAY_FIELD_AVAILABLE_INLINE, U(600), U(700));
  EXPECT_EQ(glay_deps_check(&d, &ind, nullptr), GLAY_OK);
  EXPECT_TRUE(glay_deps_admits(&d, &ind, &ind));
  // A bit past the enumeration.
  glay_deps_init(&d);
  d.fields = 1u << GLAY_FIELD_COUNT;
  e = GLAY_Error{};
  EXPECT_EQ(glay_deps_check(&d, &key, &e), GLAY_ERR_INTERNAL);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &key));
  GLAY_Dependencies m;
  glay_deps_init(&m);
  glay_deps_merge(&m, &d);
  EXPECT_EQ(glay_deps_check(&m, &key, nullptr), GLAY_ERR_INTERNAL);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
