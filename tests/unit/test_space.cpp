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

extern "C" {
#include "../../src/flow/wrap.h"
bool glay__space_same(const GLAY_ConstraintSpace * a, const GLAY_ConstraintSpace * b); // core/box_internal.h, which C++ does not take
}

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

/* A fragmentainer of that kind and size, the box at `offset`, with nothing else of it set. */
static GLAY_Fragmentainer In(GLAY_FragmentationKind kind, int32_t block_size, int32_t offset) {
  GLAY_Fragmentainer f{};
  f.kind = kind;
  f.block_size = U(block_size);
  f.block_offset = U(offset);
  return f;
}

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
  GLAY_Exclusion e{};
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
  for (GLAY_ExclusionSide side : {GLAY_EXCLUSION_BOTH, GLAY_EXCLUSION_MINIMUM, GLAY_EXCLUSION_MAXIMUM, GLAY_EXCLUSION_NEITHER}) {
    bad = Ex(0, 0, 1, 1, side);
    EXPECT_EQ(glay_exclusions_create(nullptr, &bad, 1, &s, &e), GLAY_ERR_INVALID) << side;
    EXPECT_STREQ(e.field, "side");
  }
  bad = Ex(0, 0, 1, 1, (GLAY_ExclusionSide)(GLAY_EXCLUSION_NEITHER + 1));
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
       p->fragmentainer.block_size = U(-1);
     },
        "fragmentainer"},
    {[](GLAY_ConstraintSpace * p) {
       p->fragmentainer.kind = GLAY_FRAGMENTATION_PAGE;
       p->fragmentainer.enclosing = 1; // the bit of no context
     },
        "fragmentainer"},
    {[](GLAY_ConstraintSpace * p) { p->fragmentainer_start = GLAY_FRAGMENTAINER_FIRST; }, "fragmentainer_start"}, // in none
    {[](GLAY_ConstraintSpace * p) {
       p->fragmentainer.kind = GLAY_FRAGMENTATION_PAGE;
       p->fragmentainer_start = GLAY_FRAGMENTAINER_FIXED + 1;
     },
        "fragmentainer_start"},
    {[](GLAY_ConstraintSpace * p) { p->fragmentainer_held = {GLAY_SIZE_DEFINITE, U(1)}; }, "fragmentainer_held"}, // in none
    {[](GLAY_ConstraintSpace * p) {
       p->fragmentainer.kind = GLAY_FRAGMENTATION_PAGE;
       p->fragmentainer_held.kind = GLAY_SIZE_MIN_CONTENT;
     },
        "fragmentainer_held"},
    {[](GLAY_ConstraintSpace * p) { p->cell_borders.width[3] = U(-1); }, "cell_borders"},
    {[](GLAY_ConstraintSpace * p) { p->cell_length = {GLAY_SIZE_DEFINITE, U(-1)}; }, "cell_length"},
    {[](GLAY_ConstraintSpace * p) { p->table_captions = U(-1); }, "table_captions"},
    {[](GLAY_ConstraintSpace * p) { p->line_grid.active = true; }, "line_grid"},
    {[](GLAY_ConstraintSpace * p) { p->math_stretch.kind = (GLAY_MathStretchKind)4; }, "math_stretch"},
    {[](GLAY_ConstraintSpace * p) { p->math_stretch.inline_size = U(1); }, "math_stretch"},
    {[](GLAY_ConstraintSpace * p) { p->math_stretch.descent = U(1); }, "math_stretch"},
    {[](GLAY_ConstraintSpace * p) { p->math_stretch = {GLAY_MATH_STRETCH_INLINE, U(1), U(1), U(0)}; }, "math_stretch"},
    {[](GLAY_ConstraintSpace * p) { p->math_stretch = {GLAY_MATH_STRETCH_BLOCK, U(1), U(1), U(1)}; }, "math_stretch"},
    {[](GLAY_ConstraintSpace * p) { p->math_stretch = {GLAY_MATH_STRETCH_SHOWN, U(0), U(1), U(0)}; }, "math_stretch"},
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
  // A negative margin may put a box before the start of its fragmentainer.
  s.fragmentainer = In(GLAY_FRAGMENTATION_COLUMN, 10, -1);
  s.fragmentainer.enclosing = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE);
  s.fragmentainer.spanners = true;
  s.fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_UNFORCED;
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  // What is beside an operator may have no size, or one below zero.
  s.math_stretch = {GLAY_MATH_STRETCH_INLINE, U(-1), U(0), U(0)};
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  s.math_stretch = {GLAY_MATH_STRETCH_BLOCK, U(0), U(3), U(-5)};
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  s.flex_block = GLAY_FLEX_BLOCK_REST;
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  s.flex_block = GLAY_FLEX_BLOCK_EXACT;
  EXPECT_EQ(glay_space_check(&s, nullptr), GLAY_OK);
  s.flex_block = GLAY_FLEX_BLOCK_EXACT + 1;
  e = GLAY_Error{};
  EXPECT_EQ(glay_space_check(&s, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "flex_block");
}

TEST(Space, AJoinedMarginIsOnABlockSide) {
  GLAY_ConstraintSpace s;
  GLAY_Error e;
  glay_space_init(&s);
  s.stretch_joined = (1 << GMARK_CSS_SIDE_TOP) | (1 << GMARK_CSS_SIDE_BOTTOM);
  EXPECT_EQ(glay_space_check(&s, &e), GLAY_OK);
  s.stretch_joined = 1 << GMARK_CSS_SIDE_LEFT;
  EXPECT_EQ(glay_space_check(&s, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "stretch_joined");
  s.flow.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_LR;
  EXPECT_EQ(glay_space_check(&s, &e), GLAY_OK);
  s.stretch_joined = 1 << 4;
  EXPECT_EQ(glay_space_check(&s, &e), GLAY_ERR_INVALID);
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
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_FRAGMENTAINER_START), "fragmentainer_start");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_STOP_AT), "stop_at");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_CELL_BORDERS), "cell_borders");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_CELL_LENGTH), "cell_length");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_TABLE_CAPTIONS), "table_captions");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_CHARACTER_AXIS), "character_axis");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_LINE_GRID), "line_grid");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_MATH_STRETCH), "math_stretch");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_STRETCH_JOINED), "stretch_joined");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_WRAP), "wrap");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_PLACED), "placed");
  EXPECT_STREQ(glay_space_field_name(GLAY_FIELD_TABLE_STEP), "table_step");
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
  GLAY_Environment a{1, U(800), U(600), U(15), U(10), 0, nullptr, 0, U(0), U(0), false, false};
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
  GLAY_Environment env1{1, U(800), U(600), U(0), U(0), 0, nullptr, 0, U(0), U(0), false, false};
  GLAY_Environment env2{2, U(800), U(600), U(0), U(0), 0, nullptr, 0, U(0), U(0), false, false};
  // Any address will do for a box here: a point is compared by it and nothing reads it.
  GLAY_BreakPoint * point = nullptr;
  ASSERT_EQ(glay_break_point_create(nullptr, (const GLAY_Box *)(const void *)&one, GLAY_BREAK_BEFORE_CHILD, 1,
                GLAY_BREAK_APPEAL_PERFECT, nullptr, &point, nullptr),
      GLAY_OK);
  // A square text flows in, twice.
  GLAY_WrapContext * wraps[2] = {};
  for (GLAY_WrapContext *& w : wraps) {
    GLAY_ShapeEdge sides[2] = {{0, 0, 0, 10, false}, {10, 0, 10, 10, true}};
    GLAY_ShapeEdges edges{};
    edges.edge = sides;
    edges.count = 2;
    GLAY_WrapWork work{0, 1000};
    GLAY_WrapShape * shape = nullptr;
    const GLAY_LogicalRect box = {{U(0), U(0)}, {U(10), U(10)}};
    ASSERT_EQ(glay__wrap_shape_create(glay_allocator_default(), &edges, 0, 0, &work, &shape, nullptr), GLAY_OK);
    ASSERT_EQ(glay__wrap_create(glay_allocator_default(), nullptr, shape, {U(0), U(0)}, &box, &w, nullptr), GLAY_OK);
    glay__wrap_shape_unref(shape);
  }
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  key.exclusions = ex1;
  key.wrap = wraps[0];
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
    {GLAY_FIELD_WRAP, [](GLAY_ConstraintSpace * p, void *) { p->wrap = nullptr; }, nullptr},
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
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->bfc_settled = true; }, nullptr},
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->float_state.margin_base = U(1); }, nullptr},
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->float_state.has_clear = true; }, nullptr},
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->float_state.settle_only = true; }, nullptr},
    {GLAY_FIELD_BFC_OFFSET, [](GLAY_ConstraintSpace * p, void *) { p->float_state.adjoining = 1; }, nullptr},
    {GLAY_FIELD_FRAGMENTAINER_START, [](GLAY_ConstraintSpace * p, void *) { p->fragmentainer_start = GLAY_FRAGMENTAINER_FIRST; }, nullptr},
    {GLAY_FIELD_FRAGMENTAINER_START, [](GLAY_ConstraintSpace * p, void *) { p->after_break = true; }, nullptr},
    {GLAY_FIELD_PLACED, [](GLAY_ConstraintSpace * p, void * a) { p->placed = (GLAY_PlacedBoxes *)a; }, &env2}, // (none and some differ whatever they hold)
    {GLAY_FIELD_STOP_AT, [](GLAY_ConstraintSpace * p, void * a) { p->stop_at = (GLAY_BreakPoint *)a; }, point},
    {GLAY_FIELD_CELL_BORDERS, [](GLAY_ConstraintSpace * p, void *) { p->cell_borders.collapsed = true; }, nullptr},
    {GLAY_FIELD_CELL_BORDERS, [](GLAY_ConstraintSpace * p, void *) { p->cell_borders.width[3] = U(1); }, nullptr},
    {GLAY_FIELD_CELL_LENGTH, [](GLAY_ConstraintSpace * p, void *) { p->cell_length.kind = GLAY_SIZE_DEFINITE; }, nullptr},
    {GLAY_FIELD_TABLE_CAPTIONS, [](GLAY_ConstraintSpace * p, void *) { p->table_captions = U(1); }, nullptr},
    {GLAY_FIELD_TABLE_STEP, [](GLAY_ConstraintSpace * p, void *) { p->table_step.inline_start = U(-1); }, nullptr},
    {GLAY_FIELD_TABLE_STEP, [](GLAY_ConstraintSpace * p, void *) { p->table_step.inline_end = U(-1); }, nullptr},
    {GLAY_FIELD_TABLE_STEP, [](GLAY_ConstraintSpace * p, void *) { p->table_step.block_start = U(-1); }, nullptr},
    {GLAY_FIELD_TABLE_STEP, [](GLAY_ConstraintSpace * p, void *) { p->table_step.block_end = U(-1); }, nullptr},
    {GLAY_FIELD_TABLE_STEP, [](GLAY_ConstraintSpace * p, void *) { p->table_step.content = U(-1); }, nullptr},
    {GLAY_FIELD_CHARACTER_AXIS, [](GLAY_ConstraintSpace * p, void *) { p->character_axis.active = true; }, nullptr},
    {GLAY_FIELD_CHARACTER_AXIS, [](GLAY_ConstraintSpace * p, void *) { p->character_axis.distance = U(1); }, nullptr},
    {GLAY_FIELD_LINE_GRID, [](GLAY_ConstraintSpace * p, void *) { p->line_grid.active = true; }, nullptr},
    {GLAY_FIELD_LINE_GRID, [](GLAY_ConstraintSpace * p, void *) { p->line_grid.offset = U(1); }, nullptr},
    {GLAY_FIELD_LINE_GRID, [](GLAY_ConstraintSpace * p, void *) { p->line_grid.pitch = U(1); }, nullptr},
    {GLAY_FIELD_LINE_GRID, [](GLAY_ConstraintSpace * p, void *) { p->line_grid.baseline[GLAY_GRID_BASELINE_ALPHABETIC] = U(1); }, nullptr},
    {GLAY_FIELD_LINE_GRID, [](GLAY_ConstraintSpace * p, void *) { p->line_grid.baseline[GLAY_GRID_BASELINE_TEXT_UNDER] = U(1); }, nullptr},
    {GLAY_FIELD_LINE_GRID, [](GLAY_ConstraintSpace * p, void *) { p->line_grid.end = U(1); }, nullptr},
    {GLAY_FIELD_MATH_STRETCH, [](GLAY_ConstraintSpace * p, void *) { p->math_stretch.kind = GLAY_MATH_STRETCH_BLOCK; }, nullptr},
    {GLAY_FIELD_MATH_STRETCH, [](GLAY_ConstraintSpace * p, void *) { p->math_stretch.inline_size = U(1); }, nullptr},
    {GLAY_FIELD_MATH_STRETCH, [](GLAY_ConstraintSpace * p, void *) { p->math_stretch.ascent = U(1); }, nullptr},
    {GLAY_FIELD_MATH_STRETCH, [](GLAY_ConstraintSpace * p, void *) { p->math_stretch.descent = U(1); }, nullptr},
    {GLAY_FIELD_STRETCH_JOINED, [](GLAY_ConstraintSpace * p, void *) { p->stretch_joined = 1; }, nullptr},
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
    EXPECT_TRUE(glay__space_same(&key, &s)) << glay_space_field_name(c.field);
    c.change(&s, c.arg);
    EXPECT_FALSE(glay_deps_admits(&d, &key, &s)) << glay_space_field_name(c.field);
    EXPECT_FALSE(glay__space_same(&key, &s)) << glay_space_field_name(c.field) << " is all that differs, and a box asked for both has two answers";
    GLAY_Dependencies none;
    glay_deps_init(&none);
    EXPECT_TRUE(glay_deps_admits(&none, &key, &s)) << glay_space_field_name(c.field);
  }
  // Whether the box is laid out for pages is held to by every report, one that read nothing too.
  GLAY_Dependencies nothing;
  glay_deps_init(&nothing);
  GLAY_ConstraintSpace paged = key;
  paged.fragmentainer.paged = true;
  EXPECT_FALSE(glay_deps_admits(&nothing, &key, &paged));
  EXPECT_FALSE(glay_deps_admits(&nothing, &paged, &key));
  EXPECT_TRUE(glay_deps_admits(&nothing, &paged, &paged));
  EXPECT_FALSE(glay__space_same(&key, &paged));
  // Equal contents in another allocation are the same exclusions.
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_EXCLUSIONS, U(0));
  GLAY_ConstraintSpace s = key;
  s.exclusions = ex2;
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  glay_deps_exact(&d, GLAY_FIELD_WRAP, U(0));
  s.wrap = wraps[1];
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  // In a fragmentainer, its size and the box's offset in it matter; outside one they are not read.
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_FRAGMENTAINER, U(0));
  GLAY_ConstraintSpace k2 = key;
  k2.fragmentainer = In(GLAY_FRAGMENTATION_COLUMN, 300, 0);
  s = k2;
  s.fragmentainer.block_offset = U(10);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.block_size = U(301);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.enclosing = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.spanners = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.endless = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.contained = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.unforced = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.discards = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.later = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.spread = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.blank = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.given = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.definite = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.limited = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.clamps = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.automatic = true;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.lines = 1;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.least = U(1);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.within.most = U(1);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.lines_before = 1;
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.cloned_end = U(1);
  EXPECT_FALSE(glay_deps_admits(&d, &k2, &s));
  s = k2;
  s.fragmentainer.cloned_start = U(1);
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
  glay__wrap_unref(wraps[0]);
  glay__wrap_unref(wraps[1]);
  glay_exclusions_unref(ex2);
  glay_break_point_unref(point);
}

// How far below its place a box is held is part of what precedes it.
TEST(Deps, WhatHoldsABoxIsReadWithWhatPrecedesIt) {
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  key.fragmentainer = In(GLAY_FRAGMENTATION_COLUMN, 300, 100);
  key.fragmentainer_held = {GLAY_SIZE_DEFINITE, U(5)};
  EXPECT_EQ(glay_space_check(&key, nullptr), GLAY_OK);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  GLAY_ConstraintSpace s = key;
  s.fragmentainer_held.value = U(4);
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  glay_deps_exact(&d, GLAY_FIELD_FRAGMENTAINER_START, U(0));
  EXPECT_TRUE(glay_deps_admits(&d, &key, &key));
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  s.fragmentainer_held = GLAY_Size{};
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
}

// An answer that reached no break holds wherever as much room is left, in a fragmentainer of any kind that stands to pages
// as the one it was made in does.
TEST(Deps, ARoomHoldsWhereverThatMuchIsLeft) {
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  key.fragmentainer = In(GLAY_FRAGMENTATION_COLUMN, 300, 100);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_room(&d, U(80));
  glay_deps_room(&d, U(120)); // the greater
  glay_deps_room(&d, U(50));
  EXPECT_TRUE(glay_deps_has(&d, GLAY_FIELD_FRAGMENTAINER));
  EXPECT_EQ(Raw(d.room), Raw(U(120)));
  EXPECT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_OK);
  GLAY_ConstraintSpace s = key;
  s.fragmentainer = In(GLAY_FRAGMENTATION_REGION, 130, 10);
  s.fragmentainer.spanners = true;
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s)); // exactly 120
  s.fragmentainer.block_offset = glay_unit_add(U(10), glay_unit_from_raw(1, nullptr), nullptr);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  s.fragmentainer = GLAY_Fragmentainer{};
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  // One laid out in no fragmentainer goes into one it fits.
  EXPECT_TRUE(glay_deps_admits(&d, &s, &key));
  // A page, a fragmentainer in a page and one outside pages are three places: what is in a box that scrolls breaks in
  // the first two alone, and in columns of a page as it does not in the page's own flow (a table's cells).
  GLAY_ConstraintSpace places[3] = {key, key, key};
  places[1].fragmentainer.enclosing = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE);
  places[2].fragmentainer = In(GLAY_FRAGMENTATION_PAGE, 300, 100);
  for (int from = 0; from < 3; from++) {
    for (int to = 0; to < 3; to++) {
      EXPECT_EQ(glay_deps_admits(&d, &places[from], &places[to]), from == to) << from << " " << to;
    }
    GLAY_ConstraintSpace none = key;
    none.fragmentainer = GLAY_Fragmentainer{};
    EXPECT_EQ(glay_deps_admits(&d, &places[from], &none), from == 0) << from;
    EXPECT_EQ(glay_deps_admits(&d, &none, &places[from]), from == 0) << from;
  }
  // A report that needs more than its own space has is a defect.
  key.fragmentainer.block_offset = U(181);
  GLAY_Error e{};
  EXPECT_EQ(glay_deps_check(&d, &key, &e), GLAY_ERR_INTERNAL);
  EXPECT_STREQ(e.field, "fragmentainer");
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  // An exact read stands, before and after, and through a merge either way.
  key.fragmentainer.block_offset = U(100);
  s = key;
  s.fragmentainer.block_offset = U(99);
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  GLAY_Dependencies exact;
  glay_deps_init(&exact);
  glay_deps_exact(&exact, GLAY_FIELD_FRAGMENTAINER, U(0));
  GLAY_Dependencies m[4];
  m[0] = d;
  glay_deps_exact(&m[0], GLAY_FIELD_FRAGMENTAINER, U(0));
  m[1] = exact;
  glay_deps_room(&m[1], U(1));
  m[2] = d;
  glay_deps_merge(&m[2], &exact);
  m[3] = exact;
  glay_deps_merge(&m[3], &d);
  for (int i = 0; i < 4; i++) {
    EXPECT_FALSE(glay_deps_admits(&m[i], &key, &s)) << i;
    EXPECT_TRUE(glay_deps_admits(&m[i], &key, &key)) << i;
  }
  // Two loose reports merge to one, and one merged into nothing stays loose.
  GLAY_Dependencies more, none;
  glay_deps_init(&more);
  glay_deps_init(&none);
  glay_deps_room(&more, U(200));
  glay_deps_merge(&none, &d);
  EXPECT_EQ(Raw(none.room), Raw(U(120)));
  EXPECT_TRUE(glay_deps_admits(&none, &key, &s));
  glay_deps_merge(&none, &more);
  EXPECT_EQ(Raw(none.room), Raw(U(200)));
}

// An answer that met no float holds wherever none reaches the band it asked about, measured from where the box is.
TEST(Deps, AClearBandHoldsWhereNoFloatReachesIt) {
  GLAY_Exclusion one = Ex(0, 100, 10, 50, GLAY_EXCLUSION_INLINE_START); // block positions 100 to 150
  GLAY_ExclusionSpace * floats = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, &one, 1, &floats, nullptr), GLAY_OK);
  GLAY_ConstraintSpace key, s;
  glay_space_init(&key);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_clear_band(&d, U(5), U(5)); // an empty band asks nothing
  EXPECT_FALSE(glay_deps_has(&d, GLAY_FIELD_EXCLUSIONS));
  glay_deps_clear_band(&d, U(0), U(30));
  glay_deps_clear_band(&d, U(-10), U(20)); // together -10 to 30
  EXPECT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_OK);
  s = key;
  s.exclusions = floats;
  struct {
    int at;
    bool holds;
  } cases[] = {{0, true}, {70, true}, {71, false}, {120, false}, {159, false}, {160, true}};
  for (const auto & c : cases) {
    s.bfc_offset.block_offset = U(c.at);
    EXPECT_EQ(glay_deps_admits(&d, &key, &s), c.holds) << c.at;
  }
  // Clearance may start the box lower than its estimate, and the band reaches down from there.
  s.bfc_offset.block_offset = U(0);
  s.float_state.has_clear = true;
  s.float_state.clear_to = U(71);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  s.bfc_settled = true; // (it starts where it is told, whatever is cleared)
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  s.bfc_settled = false;
  s.float_state.has_clear = false; // (what it would clear to is then not read)
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  GLAY_Error e{};
  s.bfc_offset.block_offset = U(120);
  EXPECT_EQ(glay_deps_check(&d, &s, &e), GLAY_ERR_INTERNAL);
  EXPECT_STREQ(e.field, "exclusions");
  // Read exactly, any difference counts.
  s.bfc_offset.block_offset = U(0);
  GLAY_Dependencies exact;
  glay_deps_init(&exact);
  glay_deps_exact(&exact, GLAY_FIELD_EXCLUSIONS, U(0));
  glay_deps_merge(&exact, &d);
  EXPECT_FALSE(glay_deps_admits(&exact, &key, &s));
  GLAY_Dependencies m;
  glay_deps_init(&m);
  glay_deps_merge(&m, &d);
  EXPECT_TRUE(glay_deps_admits(&m, &key, &s));
  glay_deps_exact(&m, GLAY_FIELD_EXCLUSIONS, U(0));
  EXPECT_FALSE(glay_deps_admits(&m, &key, &s));
  glay_exclusions_unref(floats);
}

// An answer that met a line grid holds as far from a line of it, anywhere in the context.
TEST(Deps, WholeLinesOfAGridLeaveAnAnswer) {
  GLAY_ConstraintSpace key, s;
  glay_space_init(&key);
  key.line_grid.active = true;
  key.line_grid.pitch = U(30);
  key.line_grid.offset = U(4);
  key.bfc_settled = true;
  key.bfc_offset.block_offset = key.float_state.margin_base = U(50);
  GLAY_Dependencies d, exact;
  glay_deps_init(&d);
  glay_deps_init(&exact);
  glay_deps_whole_lines(&d);
  glay_deps_exact(&exact, GLAY_FIELD_LINE_GRID, U(0));
  EXPECT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_OK);
  for (int by = -65; by <= 65; by++) {
    s = key;
    s.bfc_offset.block_offset = s.float_state.margin_base = U(50 + by);
    EXPECT_EQ(glay_deps_admits(&d, &key, &s), by % 30 == 0) << by;
    s.line_grid.offset = U(4 + by); // (the grid went with it)
    EXPECT_TRUE(glay_deps_admits(&d, &key, &s)) << by;
  }
  // A start that is settled is where it is, whatever it was made of; one that is not goes as all that decides it does.
  s = key;
  s.bfc_offset.block_offset = U(80);
  s.margin_strut.positive = U(7);
  EXPECT_TRUE(glay_deps_admits(&d, &key, &s));
  s.bfc_settled = false;
  EXPECT_FALSE(glay_deps_admits(&d, &key, &s));
  key.bfc_settled = false;
  const auto moved = [&](auto && change) {
    s = key;
    s.bfc_offset.block_offset = s.float_state.margin_base = U(80);
    change();
    return glay_deps_admits(&d, &key, &s);
  };
  EXPECT_TRUE(moved([] {}));
  EXPECT_FALSE(moved([&] { s.float_state.margin_base = U(50); }));
  EXPECT_FALSE(moved([&] { s.float_state.has_clear = true; }));
  EXPECT_FALSE(moved([&] { s.margin_strut.positive = U(1); }));
  EXPECT_FALSE(moved([&] { s.margin_strut.negative = U(-1); }));
  EXPECT_FALSE(moved([&] { s.bfc_settled = true; }));
  EXPECT_FALSE(moved([&] { s.line_grid.pitch = U(15); }));
  EXPECT_FALSE(moved([&] { s.line_grid.baseline[GLAY_GRID_BASELINE_HANGING] = U(1); }));
  EXPECT_FALSE(moved([&] { s.line_grid.active = false; }));
  key.float_state.has_clear = true;
  key.float_state.clear_to = U(60);
  EXPECT_TRUE(moved([&] { s.float_state.clear_to = U(90); }));
  EXPECT_FALSE(moved([] {}));
  // Read exactly, any difference counts, whichever comes first.
  key.float_state.has_clear = false;
  GLAY_Dependencies m = d, n = exact, k;
  glay_deps_merge(&m, &exact);
  glay_deps_merge(&n, &d);
  glay_deps_init(&k);
  glay_deps_merge(&k, &d);
  s = key;
  s.bfc_offset.block_offset = s.float_state.margin_base = U(54 + 30);
  s.line_grid.offset = U(8);
  EXPECT_TRUE(glay_deps_admits(&k, &key, &s));
  EXPECT_FALSE(glay_deps_admits(&m, &key, &s));
  EXPECT_FALSE(glay_deps_admits(&n, &key, &s));
}

// Only three fields have a loose form, and a report is loose only of what it read.
TEST(Deps, AMalformedLooseReportAdmitsNothing) {
  GLAY_ConstraintSpace key;
  glay_space_init(&key);
  GLAY_Dependencies d;
  glay_deps_init(&d);
  glay_deps_exact(&d, GLAY_FIELD_FLOW, U(0));
  d.loose = 1u << GLAY_FIELD_FLOW;
  EXPECT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_ERR_INTERNAL);
  EXPECT_FALSE(glay_deps_admits(&d, &key, &key));
  GLAY_Dependencies m;
  glay_deps_init(&m);
  glay_deps_merge(&m, &d);
  EXPECT_EQ(glay_deps_check(&m, &key, nullptr), GLAY_ERR_INTERNAL);
  glay_deps_init(&d);
  d.loose = 1u << GLAY_FIELD_FRAGMENTAINER;
  EXPECT_EQ(glay_deps_check(&d, &key, nullptr), GLAY_ERR_INTERNAL);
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
