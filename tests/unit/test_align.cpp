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

// Block alignment (CSS Box Alignment 3; design.md §12, "Block alignment"): `align-content` on block containers, and
// the scrolling area it reaches in a scroll container. Text is set in Ahem (every glyph a 1em square), so every
// expected length is worked by hand.

#include "test_helpers.h"

#include <cstdint>
#include <string>

namespace {

GLAY_Environment env() {
  GLAY_Environment e = viewport(1280, 800);
  e.scrollbar_thickness = U(15);
  e.scrollbar_thin_thickness = U(10);
  return e;
}

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  // The fragment of `node`'s box, and its logical block offset from the initial containing block's, in px.
  const GLAY_Fragment * find(const void * node, double * block = nullptr) const {
    return walk(glay_layout_result_fragment(result), node, 0, block);
  }
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node, int64_t ob, double * block) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      int64_t kb = ob + glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        if (block) {
          *block = (double)kb / 64;
        }
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node, kb, block)) {
        return r;
      }
    }
    return nullptr;
  }
};

void lay(Context & cx, Laid & out) {
  GLAY_Error err{};
  GLAY_Environment e = env();
  GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

// The block offset of `child` in `parent`, px.
double offset_in(const Laid & l, const Page & p, const char * parent, const char * child) {
  double a = 0, b = 0;
  EXPECT_NE(l.find(p.el(parent), &a), nullptr) << parent;
  EXPECT_NE(l.find(p.el(child), &b), nullptr) << child;
  return b - a;
}

const std::string kBase = "body{font:20px/1 Ahem;margin:0} .c{height:100px} .k{height:20px}";

} // namespace

// Each value in a 100px container with 20px of content (80px free) and with 120px (20px over). A block container's
// default overflow alignment is safe, so overflowing content is start-aligned unless `unsafe` is given; the distributed
// values and the baseline values take their fallback alignments (3.3, 3.2): space-between and stretch flow-start (safe
// for space-between), space-around and space-evenly safe center, first baseline start, last baseline safe end.
TEST(Align, ContentPositionsAndFallbacksInABlockContainer) {
  struct Case {
    const char * value;
    double fits, overflows;
  };
  const Case cases[] = {
      {"normal", 0, 0},          {"start", 0, 0},          {"flow-start", 0, 0},       {"flex-start", 0, 0},
      {"end", 80, 0},            {"flow-end", 80, 0},      {"flex-end", 80, 0},        {"center", 40, 0},
      {"safe end", 80, 0},       {"unsafe end", 80, -20},  {"unsafe center", 40, -10}, {"space-between", 0, 0},
      {"stretch", 0, 0},         {"space-around", 40, 0},  {"space-evenly", 40, 0},    {"baseline", 0, 0},
      {"first baseline", 0, 0},  {"last baseline", 80, 0}, {"unsafe start", 0, 0},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.value);
    Page p("<div id=a class=c><div id=b class=k></div></div><div id=c class=c><div id=d style='height:120px'></div></div>",
        kBase + ".c{align-content:" + k.value + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(offset_in(l, p, "#a", "#b"), k.fits);
    EXPECT_EQ(offset_in(l, p, "#c", "#d"), k.overflows);
    EXPECT_TRUE(cx.refused.features.empty());
  }
}

// The subject is the content with the margins inside it, in the content box, inside the padding and border; the box's
// own size does not change. A value other than normal makes the box an independent formatting context, so #b's margin
// stays inside #a (in the 100px, it is 10 + 20 + 5 of content, 65px free: centered, #b is 32.5 + 10 into the content
// box) where under `normal` it collapses through #e's top.
TEST(Align, TheSubjectIsTheContentWithItsMarginsAndTheBoxIsIndependent) {
  Page p("<div id=a class=c><div id=b class=k style='margin:10px 0 5px'></div></div>"
         "<div id=e class=c><div id=f class=k style='margin-top:10px'></div></div>",
      kBase + "#a{align-content:center;padding:4px;border:3px solid} #e{align-content:normal}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(offset_in(l, p, "#a", "#b"), 7 + 32.5 + 10);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(l.find(p.el("#a"))).block_size), 114);
  double a = 0, e = 0;
  l.find(p.el("#a"), &a);
  l.find(p.el("#e"), &e);
  EXPECT_EQ(e - a, 114 + 10); // #f's margin collapsed through #e's top
  EXPECT_EQ(offset_in(l, p, "#e", "#f"), 0);
  // Under align-content: start, nothing moves, but the margin stays inside.
  Page q("<div id=e class=c><div id=f class=k style='margin-top:10px'></div></div>", kBase + "#e{align-content:start}");
  Context cq(q);
  Laid m;
  ASSERT_NO_FATAL_FAILURE(lay(cq, m));
  EXPECT_EQ(offset_in(m, q, "#e", "#f"), 10);
}

// The content moves with its baselines: an inline-block whose content is end-aligned sits on its line by its moved
// baseline. Its line's text is 20px and its own 20px line is 80px down, so the line box is 80 + 20 tall.
TEST(Align, TheBaselinesMoveWithTheContent) {
  Page p("<div id=a class=c>X</div><div id=w>X<span id=s style='display:inline-block;height:100px;align-content:end'>X</span></div>",
      kBase + "#a{align-content:end}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  GLAY_Baselines b = glay_fragment_baselines(l.find(p.el("#a")));
  ASSERT_TRUE(b.has_first);
  EXPECT_EQ(glay_unit_to_px(b.first), 80 + 16); // Ahem's ascent is 0.8em
  ASSERT_TRUE(b.has_last);
  EXPECT_EQ(glay_unit_to_px(b.last), 80 + 16);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(l.find(p.el("#w"))).block_size), 100);
  EXPECT_TRUE(cx.refused.features.empty());
}

// Size containment sizes the box as if it were empty; the subject is still the content laid out.
TEST(Align, SizeContainmentDoesNotChangeTheSubject) {
  Page p("<div id=a class=c><div id=b class=k></div></div>", kBase + "#a{contain:size;align-content:end}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(offset_in(l, p, "#a", "#b"), 80);
}

// In a vertical writing mode the block axis is horizontal: the content goes to the block end, the left.
TEST(Align, TheBlockAxisIsTheBoxs) {
  Page p("<div id=a><div id=b style='width:20px'></div></div>",
      kBase + "#a{writing-mode:vertical-rl;width:100px;height:50px;align-content:end}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  ASSERT_NE(a, nullptr);
  ASSERT_EQ(glay_fragment_child_count(a), 1u);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_child_offset(a, 0).block_offset), 80);
}

// In a block-axis scroll container the default overflow alignment is unsafe: overflowing content end-aligned shows its
// end at the initial scroll position, and the scrolling area reaches before the scrollport just far enough to scroll it
// to its start-aligned position (5.3). `safe` start-aligns it, and content that fits is aligned as specified. An `auto`
// scrollbar shows for that overflow, though nothing overflows the scrollport's end.
TEST(Align, AScrollContainerReachesTheOverflowContentAlignmentMoves) {
  struct Case {
    const char * sheet;
    double child, reach, area;
    bool bar;
  };
  const Case cases[] = {
      {"#a{overflow:hidden;align-content:end}", -20, 20, 120, false},
      {"#a{overflow:hidden;align-content:center}", -10, 10, 120, false},
      {"#a{overflow:hidden;align-content:unsafe end}", -20, 20, 120, false},
      {"#a{overflow:hidden;align-content:safe end}", 0, 0, 120, false},
      {"#a{overflow:hidden;align-content:space-around}", 0, 0, 120, false},
      {"#a{overflow:hidden;align-content:last baseline}", 0, 0, 120, false},
      {"#a{overflow:auto;align-content:end}", -20, 20, 120, true},
      {"#a{overflow:hidden;align-content:end} #b{height:30px}", 70, 0, 100, false},
      {"#a{overflow:clip;align-content:end}", 0, 0, 0, false},
      // The inline-axis scrollbar's 15px gutter is outside the content box: 85px, so 30px of content is 55px down.
      {"#a{overflow-x:scroll;overflow-y:hidden;align-content:end} #b{height:30px}", 55, 0, 85, false},
  };
  for (const Case & k : cases) {
    SCOPED_TRACE(k.sheet);
    Page p("<div id=a class=c><div id=b class=t></div></div>", kBase + " .t{height:120px} " + k.sheet);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    const GLAY_Fragment * a = l.find(p.el("#a"));
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(offset_in(l, p, "#a", "#b"), k.child);
    const GLAY_FragmentScroll * s = glay_fragment_scroll(a);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(glay_unit_to_px(s->block_start_reach), k.reach);
    EXPECT_EQ(s->block_scrollbar, k.bar);
    GLAY_LogicalRect area{};
    if (s->scroll_container) {
      ASSERT_TRUE(glay_fragment_scrolling_area(a, &area));
      EXPECT_EQ(glay_unit_to_px(area.offset.block_offset), -k.reach);
      EXPECT_EQ(glay_unit_to_px(area.size.block_size), k.area);
    }
    EXPECT_TRUE(cx.refused.features.empty());
  }
}

// A negative reach is refused as the record is set.
TEST(Align, ANegativeReachIsRefused) {
  GMARK_CSS_Flow flow{};
  GLAY_FragmentBuilder * b = nullptr;
  ASSERT_EQ(glay_fragment_builder_create(glay_allocator_default(), nullptr, &flow, &b, nullptr), GLAY_OK);
  GLAY_FragmentScroll s{};
  s.scroll_container = true;
  s.block_start_reach = U(-1);
  EXPECT_EQ(glay_fragment_builder_set_scroll(b, &s, nullptr), GLAY_ERR_INVALID);
  s.block_start_reach = U(1);
  EXPECT_EQ(glay_fragment_builder_set_scroll(b, &s, nullptr), GLAY_OK);
  glay_fragment_builder_discard(b);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
