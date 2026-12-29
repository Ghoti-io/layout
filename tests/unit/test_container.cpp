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

// Container queries (CSS Conditional 5): size, scroll-state and style queries and cq* units answered from the boxes
// the context lays out, the layout done again until the answers settle, and what is refused.

#include "test_helpers.h"

#include <ghoti.io/layout/font_metrics.h>
#include <ghoti.io/markup/css/css_cssom_document.h>

#include <cstddef>
#include <cstring>
#include <map>
#include <memory>
#include <string>

namespace {

void walk(const GLAY_Fragment * f, int32_t ox, int32_t oy, std::map<const void *, Rect> & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
    GLAY_LogicalSize sz = glay_fragment_size(k);
    Rect r{ox + glay_unit_to_raw(o.inline_offset), oy + glay_unit_to_raw(o.block_offset), glay_unit_to_raw(sz.inline_size),
        glay_unit_to_raw(sz.block_size)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE && !out.count(glay_box_node(b))) {
      out[glay_box_node(b)] = r;
    }
    walk(k, r.x, r.y, out);
  }
}

std::map<const void *, Rect> layout(Context & cx, const GLAY_Environment & env, GLAY_Result want = GLAY_OK,
    GLAY_Error * err = nullptr) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  std::map<const void *, Rect> out;
  GLAY_Result r = glay_context_layout(cx.c, &env, &res, &e);
  EXPECT_EQ(r, want) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (err) {
    *err = e;
  }
  if (r == GLAY_OK) {
    walk(glay_layout_result_fragment(res), 0, 0, out);
    glay_layout_result_unref(res);
  }
  return out;
}

bool count_reader(void * user, const GLAY_ContainerRead *) {
  ++*static_cast<size_t *>(user);
  return true;
}

uint64_t passes(const Context & cx) {
  return glay_context_stats(cx.c).container_passes;
}

bool has(const Refused & r, const std::string & feature) {
  for (const std::string & f : r.features) {
    if (f == feature) {
      return true;
    }
  }
  return false;
}

std::string all(const Refused & r) {
  std::string s;
  for (const std::string & f : r.features) {
    s += f + "; ";
  }
  return s;
}

} // namespace

// ---- size queries and cq* units ----

TEST(ContainerSize, AQueryReadsTheContentBoxOfTheNearestContainer) {
  // #c's content box is 300 wide (its padding and border are outside it): (width > 250px) holds and (width: 300px) holds.
  Page p("<div id=c><div id=k></div><div id=m></div></div>",
      "#c{container-type:inline-size;width:300px;padding:0 10px;border:5px solid} #k,#m{height:5px}"
      " @container (width > 250px) { #k { width: 40px } } @container (width: 300px) { #m { width: 17px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(40));
  EXPECT_EQ(boxes[p.el("#m")].w, px(17));
  EXPECT_EQ(passes(cx), 1u);
}

TEST(ContainerSize, CqUnitsAreTheSameFactAsTheQuery) {
  // 10cqw is 30px and 10cqh is 4px (a size container 300 by 40); outside any container a cq unit is the small viewport's.
  Page p("<div id=c><div id=k></div></div><div id=v></div>",
      "#c{container-type:size;width:300px;height:40px;padding:3px} #k{width:10cqw;height:10cqh} #v{width:1cqw;height:1cqh}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(30));
  EXPECT_EQ(boxes[p.el("#k")].h, px(4));
  EXPECT_EQ(boxes[p.el("#v")].w, px(12.8));
  EXPECT_EQ(boxes[p.el("#v")].h, px(8));
}

// A container-relative length in an attribute of MathML is of the element's own containers, never the viewport's, and the read is
// reported as one of the element's, though its style reads none.
TEST(ContainerSize, ALengthInAMathMLAttributeIsOfTheElementsContainers) {
  Page p("<div id=c><div id=k a=10cqw b=5cqmin d=10vw e=50% f=2em></div></div><div id=v a=10cqw></div>",
      "#c{container-type:size;width:300px;height:40px} #k{font-size:20px}");
  Context cx(p);
  layout(cx, viewport());
  const GLAY_StyledTree * t = p.t();
  auto length = [&](const char * id, const char * name) {
    GMARK_CSS_Computed_Style * style = nullptr;
    uint64_t version = 0;
    EXPECT_EQ(t->style(t->user, p.el(id), GLAY_PSEUDO_NONE, &style, &version, nullptr), GLAY_OK);
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    GLAY_Unit out = glay_unit_zero(), basis = glay_unit_from_px_int(80, nullptr);
    GLAY_Error e{};
    EXPECT_EQ(t->math_length(t->user, p.el(id), name, style, &basis, &kind, &out, nullptr, &e), GLAY_OK) << id << " " << name << ": " << e.message;
    EXPECT_EQ(kind, GLAY_LENGTH_RESOLVED) << id << " " << name;
    gmark_css_computed_free(style);
    return glay_unit_to_raw(out);
  };
  auto read = [&](const char * id) {
    size_t readers = 0;
    EXPECT_EQ(t->container_reads(t->user, p.el(id), GMARK_CSS_CONTAINER_NO_PSEUDO, GMARK_CSS_CONTAINER_READ_ALL, count_reader, &readers, nullptr), GLAY_OK);
    return readers;
  };
  EXPECT_EQ(length("#k", "d"), px(128));
  EXPECT_EQ(length("#k", "e"), px(40));
  EXPECT_EQ(length("#k", "f"), px(40)) << "the font is the style's that is given";
  EXPECT_EQ(read("#c"), 0u);
  EXPECT_EQ(length("#k", "a"), px(30));
  EXPECT_EQ(length("#k", "b"), px(2)) << "a twentieth of 40";
  EXPECT_EQ(length("#v", "a"), px(128)) << "no container: the small viewport";
  EXPECT_GT(read("#c"), 0u);
}

TEST(ContainerSize, ACqUnitInASizeFeatureReadsTheContainersOwnContainer) {
  // In #q's condition 50cqw is half of #c's content box (400px); #r has no container around it, so 25cqw is a quarter
  // of the small viewport (1280px).
  Page p("<div id=c><div id=q><div id=k></div></div></div><div id=r><div id=m></div></div>",
      "#c{container-type:inline-size;width:400px} #q,#r{container-type:inline-size;width:300px} #k,#m{height:1px}"
      " @container (width > 50cqw) { #k { width: 17px } } @container (width > 25cqw) { #m { width: 19px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(17)); // 300 > 200
  EXPECT_NE(boxes[p.el("#m")].w, px(19)); // 300 > 320 is false
}

TEST(ContainerSize, AUnitIsInTheElementsOwnAxes) {
  // #k's inline axis is horizontal and its container's vertical: 10cqi is in #k's own inline axis (CSS Conditional 5,
  // 7: "the same rules as container size queries on the relevant axis"), the width, which the inline-size container #v
  // does not answer, so it is 10% of the small viewport's width (1280px). #m, in the container's writing mode, reads
  // #v's inline size.
  const char * sheet = "#v{container-type:inline-size;writing-mode:vertical-rl;height:150px;width:60px}"
                       " #k{writing-mode:horizontal-tb;width:10px;height:10cqi} #m{width:10cqi;height:5px}";
  {
    Page p("<div id=v><div id=k></div></div>", sheet);
    Context cx(p);
    auto boxes = layout(cx, viewport());
    EXPECT_EQ(boxes[p.el("#k")].h, px(128));
  }
  Page p("<div id=v><div id=m></div></div>", sheet);
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#m")].h, px(15)); // #m's block size, its physical width: 10% of #v's inline 150px
}

TEST(ContainerSize, AScrollbarIsNotInTheContentBox) {
  // A 15px scrollbar of an overflow: scroll container takes its room from the content box the query reads.
  Page p("<div id=c><div id=k></div></div>",
      "#c{container-type:inline-size;width:200px;overflow-y:scroll} #k{width:10cqw;height:1px}");
  Context cx(p);
  GLAY_Environment env = viewport();
  env.scrollbar_thickness = U(15);
  auto boxes = layout(cx, env);
  EXPECT_EQ(boxes[p.el("#k")].w, px(18.5));
}

TEST(ContainerSize, NestedContainersSettleInAsManyLayoutsAsTheyAreDeep) {
  // The first layout has no boxes to answer from, so every query is unknown; then each container's width is decided by
  // the answer of the one around it: three more layouts, the last of which changes nothing a style read.
  Page p("<div id=a><div id=b><div id=c><div id=k></div></div></div></div>",
      "#a{container-type:inline-size;width:400px} #b{container-type:inline-size;width:100px}"
      " #c{container-type:inline-size;width:10px} #k{width:5px;height:5px}"
      " @container (width > 300px) { #b { width: 250px } } @container (width > 200px) { #c { width: 50% } }"
      " @container (width > 100px) { #k { height: 37px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#b")].w, px(250));
  EXPECT_EQ(boxes[p.el("#c")].w, px(125));
  EXPECT_EQ(boxes[p.el("#k")].h, px(37));
  EXPECT_EQ(passes(cx), 3u);
  // Laid out again with nothing changed, the answers kept are the ones the styles read: no layout is done again.
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].h, px(37));
  EXPECT_EQ(passes(cx), 3u);
}

namespace {
// The adapter's table with its `containers` callback wrapped to write down the flags of every call. The table's
// callbacks share one user, the adapter, so the wrapper finds what it wraps through this pointer.
struct FlagSpy {
  const GLAY_StyledTree * real = nullptr;
  std::string flags;
};
FlagSpy * g_flag_spy = nullptr;
GLAY_Result spy_containers(void * user, const GLAY_ContainerSource * s, uint32_t f, bool * restyled, GLAY_Error * e) {
  g_flag_spy->flags += std::to_string(f);
  return g_flag_spy->real->containers(user, s, f, restyled, e);
}
} // namespace

TEST(ContainerSize, TheTreeIsToldWhenAnAnswerChanges) {
  // Each layout begins with 0; generating the boxes is a restart (2); an answer a style read changed is 1, before the
  // boxes are generated again.
  Page p("<div id=c><div id=k></div></div>",
      "#c{container-type:inline-size;width:300px} #k{height:5px} @container (width > 250px) { #k { height: 9px } }");
  FlagSpy spy;
  spy.real = p.t();
  g_flag_spy = &spy;
  GLAY_StyledTree t = *p.t();
  t.containers = spy_containers;
  p.tree = &t;
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].h, px(9));
  EXPECT_EQ(spy.flags, "0212");
}

TEST(ContainerSize, AResizeIsAnsweredAtTheNextLayout) {
  Page p("<div id=c><div id=k></div></div>",
      "#c{container-type:inline-size;width:50%} #k{height:5px} @container (width > 500px) { #k { height: 20px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800, 1));
  EXPECT_EQ(boxes[p.el("#k")].h, px(20));
  GLAY_Change ch{nullptr, GLAY_CHANGE_ENVIRONMENT};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport(800, 800, 2));
  EXPECT_EQ(boxes[p.el("#k")].h, px(5));
  boxes = layout(cx, viewport(1280, 800, 3));
  EXPECT_EQ(boxes[p.el("#k")].h, px(20));
}

namespace {
// The adapter's table with a container length in an attribute: `linethickness` is a tenth of #c's content width, and #f is
// reported as a reader of #c.
struct LengthSpy {
  const GLAY_StyledTree * real = nullptr;
  const GLAY_ContainerSource * source = nullptr;
  GLAY_Node container = nullptr, reader = nullptr;
  GMARK_CSS_Computed_Style * style = nullptr; // the reader's first, given ever after
  uint64_t version = 0;
  int asked = 0;
};
LengthSpy * g_length_spy = nullptr;
GLAY_Result length_containers(void * user, const GLAY_ContainerSource * s, uint32_t f, bool * restyled, GLAY_Error * e) {
  g_length_spy->source = s;
  return g_length_spy->real->containers(user, s, f, restyled, e);
}
GLAY_Result length_style(void * user, GLAY_Node element, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * e) {
  if (element != g_length_spy->reader || pseudo != GLAY_PSEUDO_NONE) {
    return g_length_spy->real->style(user, element, pseudo, out, version, e);
  }
  g_length_spy->asked++;
  if (!g_length_spy->style) {
    const GLAY_Result r = g_length_spy->real->style(user, element, pseudo, &g_length_spy->style, &g_length_spy->version, e);
    if (r != GLAY_OK) {
      return r;
    }
  }
  *out = gmark_css_computed_retain(g_length_spy->style);
  *version = g_length_spy->version;
  return GLAY_OK;
}
GLAY_Result length_reads(void * user, GLAY_Node container, GMARK_CSS_Container_Pseudo pseudo, uint32_t kinds, GLAY_ContainerReadFn visit,
    void * visit_user, GLAY_Error * e) {
  if ((!container || container == g_length_spy->container) && (kinds & GMARK_CSS_CONTAINER_READ_UNIT)) {
    GLAY_ContainerRead line{};
    line.size = sizeof line;
    line.element = g_length_spy->reader;
    line.container = g_length_spy->container;
    line.kinds = GMARK_CSS_CONTAINER_READ_UNIT;
    if (!visit(visit_user, &line)) {
      return GLAY_OK;
    }
  }
  return g_length_spy->real->container_reads(user, container, pseudo, kinds, visit, visit_user, e);
}
GLAY_Result length_math(void * user, GLAY_Node element, const char * name, const GMARK_CSS_Computed_Style * style, const GLAY_Unit * basis,
    GLAY_LengthKind * kind, GLAY_Unit * out, bool * clamped, GLAY_Error * e) {
  GMARK_CSS_Container_Metrics m{};
  if (element != g_length_spy->reader || std::strcmp(name, "linethickness") != 0) {
    return g_length_spy->real->math_length(user, element, name, style, basis, kind, out, clamped, e);
  }
  *kind = GLAY_LENGTH_RESOLVED;
  *out = glay_unit_zero();
  if (g_length_spy->source->content_box(g_length_spy->source->user, g_length_spy->container, GMARK_CSS_CONTAINER_NO_PSEUDO, &m)) {
    *out = U(m.width / 10);
  }
  return GLAY_OK;
}
} // namespace

// An attribute's length reads the container and the element's style does not: the style is made the same object at the same version
// after the resize, and the box is laid out with the new length all the same.
TEST(ContainerSize, ALengthOfAnAttributeFollowsItsContainer) {
  Page p("<div id=c><math display=block><mfrac id=f><mspace width=10px height=0px /><mspace width=10px height=0px /></mfrac></math></div>",
      "#c{container-type:inline-size;width:400px}", false, true);
  LengthSpy spy;
  spy.real = p.t();
  spy.container = p.el("#c");
  spy.reader = p.el("#f");
  g_length_spy = &spy;
  GLAY_StyledTree t = *p.t();
  t.style = length_style;
  t.containers = length_containers;
  t.container_reads = length_reads;
  t.math_length = length_math;
  p.tree = &t;
  Context cx(p);
  int32_t height[3];
  const char * const widths[3] = {"width:400px", "width:1000px", "width:400px"};
  for (size_t i = 0; i < 3; i++) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#c"), nullptr, nullptr, "style", widths[i], std::strlen(widths[i])), GMARK_TREE_OK);
    p.sync();
    const GLAY_Change change{p.el("#c"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    height[i] = layout(cx, viewport())[p.el("#f")].h;
  }
  EXPECT_GT(spy.asked, 1);
  // The numerator stands on the bar and the denominator hangs from it, each past its gap: 40px, then 100px.
  EXPECT_EQ(height[1] - height[0], px(60));
  EXPECT_EQ(height[2], height[0]);
  gmark_css_computed_free(spy.style);
}

TEST(ContainerSize, TheLayoutsAgainAreBoundedByMaxRestarts) {
  Page p("<div id=a><div id=b><div id=k></div></div></div>",
      "#a{container-type:inline-size;width:400px} #b{container-type:inline-size;width:100px} #k{height:5px}"
      " @container (width > 300px) { #b { width: 250px } } @container (width > 200px) { #k { height: 9px } }");
  GLAY_Limits l{};
  l.max_restarts = 1; // the chain needs two: one for #a's answer, one for #b's
  GLAY_ContextOptions o = glay_context_options_default();
  o.tree = p.t();
  o.registry = registry();
  o.fonts = glay_test_fonts(true);
  o.limits = &l;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_restarts");
  glay_context_destroy(c);
  l.max_restarts = 2;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK);
  glay_layout_result_unref(res);
  glay_context_destroy(c);
}

TEST(ContainerSize, ARefusalOfAStyleTheLayoutDoesNotEndWithIsNotMade) {
  // Before #c is laid out the query is unknown, so #a paginates its contents (refused); after, it does not.
  Page p("<div id=c><div id=a></div></div>",
      "#c{container-type:inline-size;width:300px} #a{continue:paginate;height:4px} @container (width > 100px) { #a { continue: normal } }");
  {
    Context strict(p);
    auto boxes = layout(strict, viewport());
    EXPECT_EQ(boxes[p.el("#a")].h, px(4));
  }
  Context reporting(p, false);
  layout(reporting, viewport());
  EXPECT_TRUE(reporting.refused.features.empty()) << all(reporting.refused);
}

TEST(ContainerSize, ARefusalOfTheStyleTheLayoutEndsWithFailsTheStrictForm) {
  Page p("<div id=c><div id=a></div></div>",
      "#c{container-type:inline-size;width:300px} @container (width > 100px) { #a { continue: paginate } }");
  Context strict(p);
  GLAY_Error e{};
  layout(strict, viewport(), GLAY_ERR_UNSUPPORTED, &e);
  ASSERT_NE(e.field, nullptr);
  EXPECT_STREQ(e.field, "continue: paginate");
  Context reporting(p, false);
  layout(reporting, viewport());
  EXPECT_EQ(reporting.refused.features.size(), 1u) << all(reporting.refused);
}

TEST(ContainerSize, AnAssumedMetricBehindAnAnswerIsRefused) {
  // No font metrics: an ex in a size feature is answered with an assumed x-height, which is refused (step -).
  Page p("<div id=c><div id=k></div></div>",
      "#c{container-type:inline-size;width:300px} @container (width > 10ex) { #k { height: 3px } }");
  Context strict(p);
  GLAY_Error e{};
  layout(strict, viewport(), GLAY_ERR_UNSUPPORTED, &e);
  ASSERT_NE(e.field, nullptr);
  EXPECT_STREQ(e.field, glay_font_metric_feature(GMARK_CSS_ASSUMED_EX));
  Context reporting(p, false);
  layout(reporting, viewport());
  EXPECT_TRUE(has(reporting.refused, std::string(glay_font_metric_feature(GMARK_CSS_ASSUMED_EX)) + " (-)")) << all(reporting.refused);
}

// ---- the containment container-type gives ----

TEST(ContainerType, SizeAndInlineSizeContainTheBoxAndMakeItIndependent) {
  // size: sized as if empty; inline-size: its child's margin stays inside it; scroll-state: no containment.
  Page p("<div id=a><div id=a1></div></div><div id=b><div id=b1></div></div><div id=e><div id=e1></div></div>",
      "#a{container-type:size;width:100px} #a1{height:50px} #b,#e{margin-top:0} #b{container-type:inline-size}"
      " #b1,#e1{height:10px;margin-top:10px} #e{container-type:scroll-state}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")].h, 0);
  EXPECT_EQ(boxes[p.el("#b")].h, px(20));
  EXPECT_EQ(boxes[p.el("#e")].h, px(10));
  EXPECT_EQ(boxes[p.el("#e1")].y, boxes[p.el("#e")].y);
}

// ---- style queries ----

TEST(ContainerStyle, EveryElementIsAContainerForAStyleQuery) {
  Page p("<div id=c><div><div id=k></div></div></div><div id=n><div id=m></div></div>",
      "#c{--t:1} #n{container-name:x;--t:2} #k,#m{height:1px} @container style(--t: 1) { #k { width: 33px } }"
      " @container x style(--t: 2) { #m { width: 44px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(33));
  EXPECT_EQ(boxes[p.el("#m")].w, px(44));
  EXPECT_EQ(passes(cx), 0u); // a style query reads computed styles, which no layout changes
}

// ---- scroll-state queries ----

TEST(ContainerScrollState, ScrollableIsAnsweredAtTheScrollOrigin) {
  // Overflowing at the bottom only: scrollable past the bottom (block-end) edge, not the top; overflow: hidden is
  // not scrollable by the user (CSS Conditional 5, 6.3.4), nor is a box that is no scroll container.
  Page p("<div id=s><div id=s1></div></div><div id=t><div id=t1></div></div><div id=u><div id=u1></div></div>",
      "#s,#t,#u{container-type:scroll-state;width:100px;height:100px} #s{overflow:auto} #t{overflow:hidden}"
      " #s1,#t1,#u1{width:10px;height:300px}"
      " @container scroll-state(scrollable: bottom) { #s1,#t1,#u1 { width: 50px } }"
      " @container scroll-state(scrollable: top) { #s1,#t1,#u1 { margin-left: 3px } }"
      " @container scroll-state(scrollable: block-end) { #s1,#t1,#u1 { margin-left: 7px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#s1")].w, px(50));
  EXPECT_EQ(boxes[p.el("#s1")].x, px(7));
  EXPECT_EQ(boxes[p.el("#t1")].w, px(10));
  EXPECT_EQ(boxes[p.el("#u1")].w, px(10));
}

TEST(ContainerScrollState, ScrollableMapsTheLogicalEdgesThroughTheContainersFlow) {
  // vertical-rl: the block-end edge is the left one.
  Page p("<div id=s><div id=k></div></div>",
      "#s{container-type:scroll-state;writing-mode:vertical-rl;width:100px;height:100px;overflow:auto;scrollbar-width:none}"
      " #k{width:300px;height:5px}"
      " @container scroll-state(scrollable: left) { #k { height: 20px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(20)); // #k's inline size, which is its physical height
}

TEST(ContainerScrollState, AnAnswerThatFlipsWithTheStylesItDecidesIsRefused) {
  // Scrollable shrinks the content so that it is not, which makes it scrollable: a layout cycle.
  Page p("<div id=s><div id=k></div></div>",
      "#s{container-type:scroll-state;height:100px;overflow:auto} #k{height:300px}"
      " @container scroll-state(scrollable: bottom) { #k { height: 50px } }");
  Context strict(p);
  GLAY_Error e{};
  layout(strict, viewport(), GLAY_ERR_UNSUPPORTED, &e);
  ASSERT_NE(e.field, nullptr);
  EXPECT_STREQ(e.field, "a scroll-state query whose answer changes the scroll state it reads (a layout cycle)");
  Context reporting(p, false);
  layout(reporting, viewport());
  EXPECT_TRUE(has(reporting.refused, "a scroll-state query whose answer changes the scroll state it reads (a layout cycle) (-)"))
      << all(reporting.refused);
}

namespace {
// A caller's scroll state: one scroll container at an offset, with a last relative scroll, and one snap target.
struct Scroller {
  const void * container = nullptr;
  GLAY_Unit inline_offset = glay_unit_zero();
  GLAY_Unit block_offset = glay_unit_zero();
  uint32_t scrolled = 0;
  const void * target = nullptr;
  uint32_t axes = 0;
  int pseudo = GLAY_PSEUDO_NONE; // the box of `container` and `target` answered for
  GLAY_ViewSource source() {
    GLAY_ViewSource s{};
    s.size = sizeof s;
    s.user = this;
    s.state = [](void * user, const void * node, int pseudo, GLAY_ScrollState * out) {
      auto * me = static_cast<Scroller *>(user);
      if (node != me->container || pseudo != me->pseudo) {
        return false;
      }
      out->inline_offset = me->inline_offset;
      out->block_offset = me->block_offset;
      out->scrolled = me->scrolled;
      return true;
    };
    s.snapped = [](void * user, const void * node, int pseudo) {
      auto * me = static_cast<Scroller *>(user);
      return node == me->target && pseudo == me->pseudo ? me->axes : 0u;
    };
    return s;
  }
};
} // namespace

// The caller's scroll state answers `scrollable` at its offset (past the start edge once scrolled from it, past the end
// edge until the end), `scrolled` with its last relative scroll, and `snapped` with its snap choice (CSS Conditional 5,
// 6.3; CSS Scroll Snap 2: a snap target is one "the user-agent has chosen to snap a given snap container to").
TEST(ContainerScrollState, TheCallersScrollState) {
  const char * body = "<div id=s><div id=k></div><div id=m></div></div><div id=p><div id=t><div id=u></div></div></div>";
  const char * sheet = "#s{container-type:scroll-state;overflow:auto;height:10px} #k,#m{height:20px}"
                       " #p{overflow:auto;height:10px;scroll-snap-type:y mandatory} #t{container-type:scroll-state;scroll-snap-align:start;height:30px}"
                       " @container scroll-state(scrollable: top) { #k { width: 1px } }"
                       " @container scroll-state(scrollable: bottom) { #k { margin-left: 2px } }"
                       " @container scroll-state(scrolled: bottom) { #m { width: 3px } }"
                       " @container scroll-state(scrolled) { #m { margin-left: 4px } }"
                       " @container scroll-state(snapped: y) { #u { width: 5px } }"
                       " @container scroll-state(snapped: none) { #u { margin-left: 6px } }";
  Page p(body, sheet);
  {
    // No scroll source: the initial scroll position, never scrolled, snapped to nothing.
    Context cx(p, false);
    auto boxes = layout(cx, viewport());
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
    EXPECT_NE(boxes[p.el("#k")].w, px(1));
    EXPECT_EQ(boxes[p.el("#k")].x, px(2));
    EXPECT_NE(boxes[p.el("#m")].w, px(3));
    EXPECT_EQ(boxes[p.el("#m")].x, px(0));
    EXPECT_NE(boxes[p.el("#u")].w, px(5));
    EXPECT_EQ(boxes[p.el("#u")].x, px(6));
  }
  {
    // Scrolled down to the end (40px of content in a 10px scrollport: 30px of room, an offset past it taken as the end),
    // the last scroll downward, and #t snapped in y.
    Scroller sc;
    sc.container = p.el("#s");
    sc.block_offset = U(35);
    sc.scrolled = GMARK_CSS_EDGE_BOTTOM;
    sc.target = p.el("#t");
    sc.axes = GMARK_CSS_SNAP_AXIS_Y;
    GLAY_ViewSource src = sc.source();
    GLAY_Environment env = viewport();
    env.view = &src;
    Context cx(p, false);
    auto boxes = layout(cx, env);
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
    EXPECT_EQ(boxes[p.el("#k")].w, px(1));
    EXPECT_EQ(boxes[p.el("#k")].x, px(0));
    EXPECT_EQ(boxes[p.el("#m")].w, px(3));
    EXPECT_EQ(boxes[p.el("#m")].x, px(4));
    EXPECT_EQ(boxes[p.el("#u")].w, px(5));
    EXPECT_EQ(boxes[p.el("#u")].x, px(0));
  }
  {
    // Midway: scrollable both ways.
    Scroller sc;
    sc.container = p.el("#s");
    sc.block_offset = U(15);
    GLAY_ViewSource src = sc.source();
    GLAY_Environment env = viewport();
    env.view = &src;
    Context cx(p, false);
    auto boxes = layout(cx, env);
    EXPECT_EQ(boxes[p.el("#k")].w, px(1));
    EXPECT_EQ(boxes[p.el("#k")].x, px(2));
  }
}

// `stuck` names the edges the box's sticky shift keeps it inside, at the caller's scroll offset (CSS Conditional 5,
// 6.3.1): none before the scroller reaches it, the top once it does. A container that is not sticky matches no value of
// it, `none` included.
TEST(ContainerScrollState, StuckIsAnsweredFromTheStickyShifts) {
  Page p("<div id=s><div id=before></div><div id=t><div id=k></div></div><div id=u><div id=m></div></div>"
         "<div id=after></div></div>",
      "#s{height:100px;overflow:hidden}#before{height:30px}#t{container-type:scroll-state;position:sticky;top:0;height:20px}"
      "#after{height:300px}#k,#m{width:10px;height:1px}#u{container-type:scroll-state}"
      " @container scroll-state(stuck: top) { #k { width: 50px } }"
      " @container scroll-state(stuck: bottom) { #k { height: 3px } }"
      " @container scroll-state(stuck: none) { #k, #m { margin-left: 2px } }");
  for (const double offset : {0.0, 80.0}) {
    Scroller sc;
    sc.container = p.el("#s");
    sc.block_offset = U(offset);
    GLAY_ViewSource src = sc.source();
    GLAY_Environment env = viewport();
    env.view = &src;
    Context cx(p, false);
    auto boxes = layout(cx, env);
    EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
    EXPECT_EQ(boxes[p.el("#k")].w, px(offset > 0 ? 50 : 10)) << offset;
    EXPECT_EQ(boxes[p.el("#k")].h, px(1)) << offset;
    EXPECT_EQ(boxes[p.el("#k")].x, px(offset > 0 ? 0 : 2)) << offset;
    EXPECT_EQ(boxes[p.el("#m")].x, px(0)) << offset;
  }
}

// The root element is no scroll container (its overflow goes to the viewport, which takes it with a used `visible`, CSS
// Overflow 3, 3.3), so none of `scrollable`'s values match for it, `none` included (CSS Conditional 5, 6.3.4: "None of
// the values match if the container is not a scroll container"), though the viewport scrolls.
TEST(ContainerScrollState, TheRootIsNoScrollContainer) {
  Page p("<div id=k></div><div id=t></div>",
      "html{container-type:scroll-state;overflow:scroll} #k{height:5px} #t{height:3000px}"
      " @container scroll-state(scrollable: bottom) { #k { width: 30px } }"
      " @container scroll-state(scrollable: none) { #k { height: 7px } }"
      " @container scroll-state(snapped: none) { #k { margin-left: 3px } }");
  Context cx(p, false);
  auto boxes = layout(cx, viewport());
  EXPECT_TRUE(cx.refused.features.empty()) << all(cx.refused);
  EXPECT_NE(boxes[p.el("#k")].w, px(30));
  EXPECT_EQ(boxes[p.el("#k")].h, px(5));
  // It is a scroll-state container all the same: it is no snap target, which `snapped: none` matches.
  EXPECT_EQ(boxes[p.el("#k")].x, px(3));
}

// ---- details and ::details-content ----

TEST(ContainerDetails, AnOpenDetailsWithItsSummaryFirstIsLaidOut) {
  // The ::details-content is no container, so the query of its contents finds the details.
  Page p("<details open id=d><summary id=s>S</summary><div id=k></div></details>",
      "#d{container-type:inline-size;width:300px} summary{list-style:none;font:10px/1 Ahem} #k{height:5px}"
      " @container (width > 200px) { #k { width: 120px } }");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(120));
  EXPECT_EQ(boxes[p.el("#k")].y, px(10));
}

// ---- a tree without the container callbacks, and the adapter's conditions ----

TEST(ContainerTree, WithoutTheCallbacksAQueryContainerIsRefused) {
  Page p("<div id=c></div><details open><summary>S</summary></details>", "#c{container-type:inline-size}");
  // The same adapter's table, cut short before the container callbacks.
  GLAY_StyledTree t = *p.t();
  t.size = offsetof(GLAY_StyledTree, containers);
  p.tree = &t;
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_TRUE(has(cx.refused, "container-type in a styled tree without the container callbacks (-)")) << all(cx.refused);
  // A details is laid out all the same: its ::details-content's style is the tree's `style`, and it is no container.
  EXPECT_EQ(cx.refused.features.size(), 1u) << all(cx.refused);
}

TEST(ContainerTree, TheAdapterKeepsTheDocumentsConditions) {
  Page p("<div id=c><div id=k></div></div>",
      "#c{container-type:inline-size;width:300px} #k{height:1px} @container (width > 250px) { #k { width: 40px } }"
      " @media (width > 1000px) { #k { height: 2px } }");
  const GMARK_CSS_Conditions * mine = gmark_cssom_document_conditions(p.doc);
  {
    Context cx(p);
    auto boxes = layout(cx, viewport());
    EXPECT_EQ(boxes[p.el("#k")], R(0, 0, 40, 2));
    // A resize through the adapter keeps its container interface.
    GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(nullptr);
    media.viewport.width = 800;
    GMARK_CSS_Conditions_Options o = gmark_css_conditions_options_default();
    o.media = &media;
    ASSERT_EQ(glay_markup_tree_set_conditions(p.adapter, &o, nullptr, nullptr), GLAY_OK);
    GLAY_Change ch{nullptr, GLAY_CHANGE_ENVIRONMENT};
    ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
    GLAY_Change all_style{p.el("#k"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &all_style, 1, nullptr), GLAY_OK);
    boxes = layout(cx, viewport(800, 800, 2));
    EXPECT_EQ(boxes[p.el("#k")], R(0, 0, 40, 1));
    // Conditions replaced behind the adapter are found at the next layout.
    GMARK_CSS_Conditions * other = nullptr;
    ASSERT_EQ(gmark_css_conditions_new(registry(), nullptr, &other), GMARK_CSS_OK);
    ASSERT_EQ(gmark_cssom_document_set_conditions(p.doc, other, nullptr), GMARK_CSS_OK);
    gmark_css_conditions_free(other);
    GLAY_Error e{};
    layout(cx, viewport(800, 800, 3), GLAY_ERR_INVALID, &e);
    ASSERT_NE(e.field, nullptr);
    EXPECT_STREQ(e.field, "conditions");
  }
  EXPECT_NE(mine, nullptr);
}

TEST(ContainerTree, DestroyingTheAdapterGivesTheConditionsBack) {
  Page p("<div id=c></div>", "");
  const GMARK_CSS_Conditions * mine = gmark_cssom_document_conditions(p.doc);
  ASSERT_NE(mine, nullptr);
  GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
  o.document = p.doc;
  o.tree = p.markup;
  o.registry = registry();
  GLAY_MarkupTree * second = nullptr;
  ASSERT_EQ(glay_markup_tree_create(&o, &second, nullptr), GLAY_OK);
  EXPECT_NE(gmark_cssom_document_conditions(p.doc), mine);
  glay_markup_tree_destroy(second);
  EXPECT_EQ(gmark_cssom_document_conditions(p.doc), mine);
}

TEST(ContainerTree, WithoutConditionsTheAdapterStartsFromTheDocuments) {
  // The document evaluates in an 800px-wide media environment of its own, through its element interface: an adapter
  // given no conditions keeps both, so `(width > 1000px)` stays false, where markup's default environment would make it
  // true.
  Page p("<div id=c><div id=k></div></div>",
      "#c{container-type:inline-size;width:300px} #k{height:1px} @container (width > 250px) { #k { width: 40px } }"
      " @media (width > 1000px) { #k { height: 2px } }");
  glay_markup_tree_destroy(p.adapter);
  p.adapter = nullptr;
  GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(nullptr);
  media.viewport.width = 800;
  GMARK_CSS_Conditions_Options co = gmark_css_conditions_options_default();
  co.media = &media;
  co.element_interface = gmark_css_markup_interface(p.css);
  GMARK_CSS_Conditions * own = nullptr;
  ASSERT_EQ(gmark_css_conditions_new(registry(), &co, &own), GMARK_CSS_OK);
  ASSERT_EQ(gmark_cssom_document_set_conditions(p.doc, own, nullptr), GMARK_CSS_OK);
  gmark_css_conditions_free(own);
  GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
  o.document = p.doc;
  o.tree = p.markup;
  o.registry = registry();
  ASSERT_EQ(glay_markup_tree_create(&o, &p.adapter, nullptr), GLAY_OK);
  GMARK_CSS_Conditions_Options got{};
  ASSERT_EQ(gmark_css_conditions_options(gmark_cssom_document_conditions(p.doc), &got), GMARK_CSS_OK);
  EXPECT_EQ(got.element_interface, gmark_css_markup_interface(p.css));
  ASSERT_NE(got.media, nullptr);
  EXPECT_EQ(got.media->viewport.width, 800);
  EXPECT_NE(got.container, nullptr);
  {
    Context cx(p);
    auto boxes = layout(cx, viewport());
    EXPECT_EQ(boxes[p.el("#k")], R(0, 0, 40, 1));
    // Conditions the caller gives without an element interface keep the document's.
    GMARK_CSS_Conditions_Options bare = gmark_css_conditions_options_default();
    ASSERT_EQ(glay_markup_tree_set_conditions(p.adapter, &bare, nullptr, nullptr), GLAY_OK);
    ASSERT_EQ(gmark_css_conditions_options(gmark_cssom_document_conditions(p.doc), &got), GMARK_CSS_OK);
    EXPECT_EQ(got.element_interface, gmark_css_markup_interface(p.css));
  }
}

// ---- media queries ----

// The caller's media environment is the document's through the adapter (glay_markup_tree_set_conditions()), its
// environment variables included: an env() in a media feature takes the caller's value. Layout's own environment
// (GLAY_Environment) has no environment variables; the caller's media environment is where they are.
TEST(MediaTree, TheCallersEnvironmentVariablesReachAMediaQuery) {
  Page p("<div id=k></div>", "#k{height:1px} @media (width > env(safe-area-inset-top, 5000px)) { #k { height: 2px } }");
  Context cx(p);
  EXPECT_EQ(layout(cx, viewport())[p.el("#k")].h, px(1)) << "no variable: the fallback, 5000px";
  GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(nullptr);
  media.env_variable = [](void *, const GMARK_CSS_String * name, const uint32_t *, size_t count, GMARK_CSS_String * out) {
    if (count != 0 || name->length != 19 || std::memcmp(name->data, "safe-area-inset-top", 19) != 0) {
      return false;
    }
    out->data = "10px";
    out->length = 4;
    return true;
  };
  GMARK_CSS_Conditions_Options o = gmark_css_conditions_options_default();
  o.media = &media;
  ASSERT_EQ(glay_markup_tree_set_conditions(p.adapter, &o, nullptr, nullptr), GLAY_OK);
  GLAY_Change ch{p.el("#k"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  EXPECT_EQ(layout(cx, viewport())[p.el("#k")].h, px(2));
}

// A media query whose length rests on a font metric nothing measured decides which rules apply to every element by a
// guess: refused at the root element (step -), the strict form failing; a media environment that answers the metric
// leaves nothing to refuse.
TEST(MediaTree, AMediaQueryOnAnAssumedMetricIsRefused) {
  Page p("<div id=k></div>", "#k{height:1px} @media (width > 10ex) { #k { height: 2px } }");
  const std::string feature = "a media query with ex units without the initial font's metric";
  {
    Context strict(p);
    GLAY_Error e{};
    layout(strict, viewport(), GLAY_ERR_UNSUPPORTED, &e);
    ASSERT_NE(e.field, nullptr);
    EXPECT_EQ(std::string(e.field), feature);
  }
  {
    Context reporting(p, false);
    layout(reporting, viewport());
    ASSERT_EQ(reporting.refused.features.size(), 1u) << all(reporting.refused);
    EXPECT_EQ(reporting.refused.features[0], feature + " (-)");
    EXPECT_EQ(reporting.refused.nodes[0], p.t()->root(p.t()->user));
    // Reported again at the next layout, which reads the same rules.
    layout(reporting, viewport());
    EXPECT_EQ(reporting.refused.features.size(), 2u) << all(reporting.refused);
  }
  GMARK_CSS_Media_Environment media = gmark_css_media_environment_default(nullptr);
  media.font_metric = [](void *, const GMARK_CSS_Font_Query * q, GMARK_CSS_Font_Metric, double * px) {
    *px = q->size_px / 2;
    return true;
  };
  GMARK_CSS_Conditions_Options o = gmark_css_conditions_options_default();
  o.media = &media;
  ASSERT_EQ(glay_markup_tree_set_conditions(p.adapter, &o, nullptr, nullptr), GLAY_OK);
  Context cx(p);
  EXPECT_EQ(layout(cx, viewport())[p.el("#k")].h, px(2));
}


namespace {
// The computed style the tree answers for `node` now, as a hash.
std::string style_now(const Page & p, GLAY_Node node) {
  GMARK_CSS_Computed_Style * s = nullptr;
  uint64_t version = 0;
  GLAY_Error error{};
  EXPECT_EQ(p.t()->style(p.t()->user, node, GLAY_PSEUDO_NONE, &s, &version, &error), GLAY_OK);
  unsigned char hash[GMARK_CSS_COMPUTED_HASH_LENGTH] = {};
  EXPECT_EQ(gmark_css_computed_hash(s, hash), GMARK_CSS_OK);
  gmark_css_computed_free(s);
  return std::string(reinterpret_cast<const char *>(hash), sizeof hash);
}
} // namespace

// A destroyed context's source is dropped by the tree, so that a style asked for later is answered as before any layout and
// not from freed memory. A context that was not the last to give the tree its source takes nothing with it.
TEST(ContainerSize, ADestroyedContextLeavesNoAnswersInTheTree) {
  const char * const markup = "<div id=c><div id=k></div></div>";
  const char * const sheet = "#c{container-type:inline-size;width:300px} @container (width > 250px) { #k { height: 9px } }";
  Page p(markup, sheet), never(markup, sheet);
  const std::string unknown = style_now(never, never.el("#k"));
  std::unique_ptr<Context> first(new Context(p)), second(new Context(p));
  layout(*first, viewport());
  layout(*second, viewport());
  const std::string answered = style_now(p, p.el("#k"));
  ASSERT_NE(answered, unknown);
  first.reset();
  EXPECT_EQ(style_now(p, p.el("#k")), answered);
  second.reset();
  EXPECT_EQ(style_now(p, p.el("#k")), unknown);
  Context third(p);
  EXPECT_EQ(layout(third, viewport())[p.el("#k")].h, px(9));
}

// Size containment has no effect on a table or its internal boxes, so they answer no size query and no cq* unit; a caption does.
TEST(ContainerSize, ATableAndItsPartsAnswerNoSizeQuery) {
  Page p("<table><tr><td class=c><div class=k id=a>XXXXXXXXXXXXXXXXXXXXXXXXX</div></td></tr></table>"
         "<table class=c style='width:300px'><tr><td><div class=k id=b>XXXXX</div></td></tr></table>"
         "<table><tr class=c><td><div class=k id=d>XXXXX</div></td></tr></table>"
         "<table><tbody class=c><tr><td><div class=k id=e>XXXXX</div></td></tr></tbody></table>"
         "<table><caption class=c><div class=k id=f>XXXXX</div></caption><tr><td>XXXXXXXXXXXXXXXXXXXX</td></tr></table>",
      "html{font:10px/10px Ahem}td{padding:0}.c{container-type:inline-size}.k{height:10px}@container (min-width:1px){.k{height:30px}}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  for (const char * id : {"#a", "#b", "#d", "#e"}) {
    EXPECT_EQ(boxes[p.el(id)].h, px(10)) << id;
  }
  EXPECT_EQ(boxes[p.el("#f")].h, px(30));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
