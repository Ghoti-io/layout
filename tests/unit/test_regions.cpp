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

// Named flows and regions (CSS Regions 1): which element goes into which flow, which is a region, and what boxes that makes. No browser has them;
// what is expected here is worked out by hand from the text.

#include "../test_helpers.h"

#include <string>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/core/fragment_internal.h"
#include "../../src/flow/gen_region.h"
bool glay__box_region(const GLAY_Box * box); // box_internal.h, which C++ does not read
}

namespace {

std::string own_text(const GLAY_Box * b);

// The boxes under `b`: an element by its id with what is in it in parentheses, one without an id as if it were not there, a region's own box as "=", text
// in quotes, an anonymous block with inline content in square brackets.
std::string inside(const Page & p, const GLAY_Box * b) {
  std::string out;
  for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
    const std::string in = inside(p, k);
    const GLAY_Node node = glay_box_node(k);
    std::string name, part;
    const std::string mode = glay_box_mode(k) ? glay_box_mode(k)->name : "";
    for (const char * id : {"a", "b", "c", "d", "e", "f", "r", "s", "t", "u", "v", "w"}) {
      if (node && !glay_box_anonymous(k) && glay_box_pseudo(k) == GLAY_PSEUDO_NONE && node == p.el((std::string("#") + id).c_str())) {
        name = id;
      }
    }
    if (mode == "region") {
      part = "=" + in;
    }
    else if (!glay_box_anonymous(k) && glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
      part = glay_box_pseudo(k) == GLAY_PSEUDO_BEFORE ? "::before" : glay_box_pseudo(k) == GLAY_PSEUDO_AFTER ? "::after" : "::other";
      part += in.empty() || in[0] != '=' ? "" : "(" + in + ")";
    }
    else if (!own_text(k).empty()) {
      part = "'" + own_text(k) + "'";
    }
    else {
      part = name.empty() ? in : in.empty() ? name : name + "(" + in + ")";
    }
    if (!part.empty()) {
      out += (out.empty() ? "" : " ") + part;
    }
  }
  return out;
}

std::string own_text(const GLAY_Box * b) {
  size_t length = 0;
  const char * text = glay_box_text(b, &length);
  std::string s = text ? std::string(text, length) : "";
  return s.find_first_not_of(" \n") == std::string::npos ? "" : s;
}

// The document's boxes, then each named flow that is shown, in the order they are laid out in, as "name: boxes".
std::string laid(const Context & cx, const Page & p) {
  GLAY_ContextView v;
  glay__context_view(cx.c, &v);
  std::string out = v.boxes ? inside(p, glay_box_tree_root(v.boxes)) : "";
  for (size_t at = 0; at < v.regions->flow_count; at++) {
    for (size_t i = 0; i < v.regions->flow_count; i++) {
      const GLAY_NamedFlow * f = &v.regions->flows[i];
      if (f->place == at && f->shown) {
        out += " | " + std::string(f->name) + ": " + (f->root ? inside(p, f->root) : "none");
      }
    }
  }
  return out;
}

const char * const kSheet = "body{font:10px/10px Ahem} .x{flow-into:x} .y{flow-into:y} .cx{flow-into:x content} .fx{flow-from:x} .fy{flow-from:y}";

// What was refused.
std::string others(const Refused & r) {
  std::string out;
  for (const std::string & f : r.features) {
    out += (out.empty() ? "" : "; ") + f;
  }
  return out;
}

std::string boxes(const std::string & body, const std::string & sheet = "") {
  Page p(body, kSheet + sheet);
  Context cx(p, false);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * result = nullptr;
  GLAY_Error e{};
  if (glay_context_layout(cx.c, &env, &result, &e) != GLAY_OK) {
    return std::string("error: ") + (e.message ? e.message : "") + " " + (e.field ? e.field : "");
  }
  glay_layout_result_unref(result);
  const std::string refused = others(cx.refused);
  return laid(cx, p) + (refused.empty() ? "" : " ! " + refused);
}

} // namespace

// An element with `flow-into` is in no box of its parent; it is in the flow, and a region has a box for its part of that and none of its children's.
TEST(Regions, AnElementGoesIntoItsFlow) {
  EXPECT_EQ(boxes("<div id=a>1<div id=b class=x>2</div>3</div><div id=r class=fx>4</div>"), "a('1' '3') r(=) | x: b('2')");
  // Whichever comes first.
  EXPECT_EQ(boxes("<div id=r class=fx></div><div id=a class=x>2</div>"), "r(=) | x: a('2')");
  // Text on both sides of it is one run of inline content: nothing is between.
  EXPECT_EQ(boxes("<div id=a>1<div class=x>2</div>3<div id=b></div></div><div id=r class=fx></div>"), "a('1' '3' b) r(=) | x: '2'");
}

// "Content" puts the element's children in the flow, and leaves its box, with its ::before and ::after, empty where it is.
TEST(Regions, TheContentOfAnElement) {
  EXPECT_EQ(boxes("<div id=a class=cx>1<p id=b>2</p></div><div id=r class=fx></div>", "#a::before,#a::after{content:'q'}"),
      "a(::before ::after) r(=) | x: '1' b('2')");
}

// Elements of a flow are in it in document order, from wherever they come, and text next to an element's is not joined to it.
TEST(Regions, InDocumentOrder) {
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=s><div id=b class=x></div><div id=t class=cx><i id=c>1</i></div></div><div id=d class=x></div>"
                  "<div id=r class=fx></div>"),
      "s(t) r(=) | x: a b c('1') d");
  // One inside another comes after it.
  EXPECT_EQ(boxes("<div id=a class=x><div id=b><div id=c class=x></div></div><div id=d></div></div><div id=r class=fx></div>"),
      "r(=) | x: a(b d) c");
  // One in a third flow between, and the first again in that.
  EXPECT_EQ(boxes("<div id=a class=x><div id=b class=y><div id=c class=x></div><div id=d></div></div><div id=e></div></div>"
                  "<div id=r class=fx></div><div id=s class=fy></div>"),
      "r(=) s(=) | y: b(d) | x: a(e) c");
  // What is around both goes on after what came between: the flow's own inline content, and a run-in that waits for the block after it.
  EXPECT_EQ(boxes("<div id=a class=cx>1<div id=b class=y><div id=c class=x>2</div></div></div><i id=d class=x>3</i><div id=r class=fx></div><div id=s class=fy></div>"),
      "a r(=) s(=) | y: b | x: '1' c('2') d('3')");
  EXPECT_EQ(boxes("<div id=a class=cx>1<div id=b class=x>2</div>3</div><div id=r class=fx></div>"), "a r(=) | x: '1' b('2') '3'");
  EXPECT_EQ(boxes("<div id=a style='display:run-in'>1</div><div id=b class=x>2</div><div id=c>3</div><div id=r class=fx></div>"), "c(a('1') '3') r(=) | x: b('2')");
}

// "If there is no region chain ... the content is not rendered."
TEST(Regions, AFlowWithoutARegionIsNotShown) {
  EXPECT_EQ(boxes("<div id=a class=x>1</div><div id=b>2</div>"), "b('2')");
  // What is in it and goes into a flow that has a region is shown there.
  EXPECT_EQ(boxes("<div id=a class=x>1<div id=c><div id=d class=y>3</div>4</div></div><div id=b>2</div><div id=r class=fy></div>"), "b('2') r(=) | y: d('3')");
  EXPECT_EQ(boxes("<div id=a class=cx>1<div id=c><div id=d class=y>3</div>4</div></div><div id=r class=fy></div>"), "a r(=) | y: d('3')");
  EXPECT_EQ(boxes("<div class=x>1<div id=c class=y></div>2<div id=d class=y></div></div><div id=r class=fy></div>"), "r(=) | y: c d");
}

// A region's children make no boxes, and one among them is none; what goes into a flow from there does.
TEST(Regions, TheChildrenOfARegion) {
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx>1<div id=s class=fy><div id=b class=y></div></div></div>"), "r(=) | x: a");
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx>1<div id=b class=y></div>2</div><div id=s class=fy></div>"), "r(=) s(=) | y: b | x: a");
  // A region in what goes into a flow from there is one: it is not under the first any more.
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx><div id=b class=y><div id=s style='flow-from:w'></div></div></div><div id=t class=fy></div>"
                  "<div id=c style='flow-into:w'></div>"),
      "r(=) t(=) | y: b(s(=)) | w: c | x: a");
}

// ::before and ::after of a region are beside its part of the flow.
TEST(Regions, TheGeneratedContentOfARegion) {
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx></div>", "#r::before,#r::after{content:'q'}"), "r(::before = ::after) | x: a");
}

// `flow-from` with a name nothing goes into is no region with content: "the region's content is ... nothing", its children are not rendered either.
TEST(Regions, ARegionOfAnEmptyFlow) {
  EXPECT_EQ(boxes("<div id=r class=fx><div id=a>1</div></div>"), "r(=) | x: none");
}

// "Regions in a cycle are not regions": they are ordinary elements, whose children have boxes.
TEST(Regions, ACycleMakesNoRegion) {
  EXPECT_EQ(boxes("<div id=a class=x>1<div id=r class=fx>2</div></div><div id=b>3</div>"), "b('3')");
  EXPECT_EQ(boxes("<div id=a class=x><div id=r class=fx>2</div></div><div id=s class=fx></div>"), "s(=) | x: a(r('2'))");
  EXPECT_EQ(boxes("<div id=a class=x><div id=r class=fy>1</div></div><div id=b class=y><div id=s class=fx>2</div></div><div id=t class=fx></div>"
                  "<div id=u class=fy></div>"),
      "t(=) u(=) | x: a(r('1')) | y: b(s('2'))");
  // An element that is a region and in a flow is no cycle.
  EXPECT_EQ(boxes("<div id=a class=x>1</div><div id=b class=y style='flow-from:x'></div><div id=r class=fy></div>"), "r(=) | y: b(=) | x: a('1')");
  // One whose content goes into another flow has both.
  EXPECT_EQ(boxes("<div id=a class=x>1</div><div id=b class='cy fx'>2<i id=c>3</i></div><div id=r class=fy></div>", ".cy{flow-into:y content}"),
      "b(=) r(=) | y: '2' c('3') | x: a('1')");
  // A region in content that goes into its flow is in a cycle as well.
  EXPECT_EQ(boxes("<div id=a class=cx>1<div id=r class=fx>2</div></div><div id=s class=fx></div>"), "a s(=) | x: '1' r('2')");
}

// A name is compared as it is written, and a name in an element with style containment is that element's.
TEST(Regions, NamesAndScopes) {
  EXPECT_EQ(boxes("<div id=a style='flow-into:Foo'></div><div id=b style='flow-into:foo'></div><div id=r style='flow-from:foo'></div>"), "r(=) | foo: b");
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=c style='contain:style'><div id=b class=x></div><div id=s class=fx></div></div><div id=r class=fx></div>"),
      "c(s(=)) r(=) | x: b | x: a");
  // "none" names no flow.
  EXPECT_EQ(boxes("<div id=a style='flow-into:none'></div><div id=r style='flow-from:none'></div>"), "a r");
}

// What a region may be: a block container with content of its own.
TEST(Regions, WhatIsNoRegion) {
  EXPECT_EQ(boxes("<div id=a class=x></div><span id=r class=fx>1</span>"), "r('1')");
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx style='display:flex'><div id=b></div></div>"), "r(b)");
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx style='display:grid'><div id=b></div></div>"), "r(b)");
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx style='display:contents'><div id=b></div></div>"), "b");
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=r class=fx style='display:none'></div>"), "");
  for (const char * d : {"inline-block", "flow-root", "table-cell", "list-item"}) {
    const std::string got = boxes("<div id=a class=x></div><div id=r class=fx style='list-style:none;display:" + std::string(d) + "'>1</div>");
    EXPECT_EQ(got, "r(=) | x: a") << d;
  }
  // An item of a flex container is a block container.
  EXPECT_EQ(boxes("<div id=a class=x></div><div id=b style='display:flex'><span id=r class=fx>1</span></div>"), "b(r(=)) | x: a");
}

// "An element in a flow that itself has flow-into comes after it": one that is in an inline box of the flow comes after that box, which
// what is block-level in it does not divide; what is inline-level follows in the same line (test_region_layout). Nothing of the walk's order changes.
TEST(Regions, AnElementInInlineContentOfItsOwnFlow) {
  const std::string region = "<div id=r class=fx></div>";
  struct Case {
    const char * body;
    const char * want;
  };
  for (const Case & k : std::initializer_list<Case>{
           // Inline-level, where it is: after the inline box that held it.
           {"<i id=a class=x>1<b id=c class=x>2</b>3</i>", "r(=) | x: a('1' '3') c('2')"},
           // Block-level: the whole of the inline box before it, and no part of it after.
           {"<i id=a class=x>1<div id=c class=x>2</div>3</i>", "r(=) | x: a('1' '3') c('2')"},
           // Then another that is inline-level, and what is after the inline box.
           {"<i id=a class=x>1<div id=c class=x>2</div><b id=d class=x>3</b>4</i><i id=e class=x>5</i>",
               "r(=) | x: a('1' '4') c('2') d('3') e('5')"},
           // Deeper in inline boxes, and two blocks.
           {"<i id=a class=x>1<b id=b><div id=c class=x>2</div><div id=d class=x>3</div></b>4</i>", "r(=) | x: a('1' b '4') c('2') d('3')"},
           // First in the inline box, whose text is then before it.
           {"<i id=a class=x><b id=c class=x>1</b>2</i>", "r(=) | x: a('2') c('1')"},
           // One that has one of its own.
           {"<i id=a class=x>1<div id=c class=x><i id=d>2<div id=e class=x>3</div>4</i></div>5</i>", "r(=) | x: a('1' '5') c(d('2' '4')) e('3')"},
       }) {
    EXPECT_EQ(boxes(std::string(k.body) + region), k.want) << k.body;
  }
  // A counter goes by the document.
  EXPECT_EQ(boxes("<i id=a class=x>1<div id=c class=x></div>2</i><div id=d class=x></div>" + region,
                "body{counter-reset:n} #a,#c,#d{counter-increment:n} #a::after,#c::before,#d::before{content:counter(n)}"),
      "r(=) | x: a('1' '2' ::after) c(::before) d(::before)");
}

// "A CSS Region's document children are not visually formatted": a fieldset's legend is one, so it has no rendered legend either.
TEST(Regions, AFieldsetIsARegion) {
  EXPECT_EQ(boxes("<div id=a class=x>1</div><fieldset id=r class=fx><legend id=b>2</legend>3</fieldset>"), "r(=) | x: a('1')");
}

// "Block container pseudo-elements where the value of 'flow-from' computes to a <custom-ident> and the value of 'content' computes to
// content/none are generated as CSS Regions" (CSS Regions 1): `normal` is none on ::before and ::after.
TEST(Regions, APseudoElementWithoutContentIsARegion) {
  const std::string flow = "<div id=a class=x>1</div><div id=r>2</div>";
  const std::string region = "#r::before{flow-from:x;display:block;width:50px}";
  EXPECT_EQ(boxes(flow, region), "r(::before(=) '2') | x: a('1')");
  EXPECT_EQ(boxes(flow, "#r::before{content:none;flow-from:x;display:inline-block}"), "r(::before(=) '2') | x: a('1')");
  EXPECT_EQ(boxes(flow, "#r::after{content:normal;flow-from:x;display:block}"), "r('2' ::after(=)) | x: a('1')");
  // With content of its own it is the box it would be, and an inline box is no block container.
  EXPECT_EQ(boxes(flow, "#r::before{content:'q';flow-from:x;display:block}"), "r(::before '2')");
  EXPECT_EQ(boxes(flow, "#r::before{content:none;flow-from:x}"), "r('2')");
  // A details' ::details-content is a region as it is written, and what it would hold is nowhere.
  EXPECT_EQ(boxes("<div id=a class=x>1</div><details id=r open><summary>s</summary>2<b id=b class=y>3</b></details><div id=s class=fy></div>",
                "#r::details-content{flow-from:x}"),
      "r(::other 's' ::other(=)) s(=) | y: b('3') | x: a('1')");
  // A region that is in the flow it names is none, and one without content then has no box.
  EXPECT_EQ(boxes("<div id=a class=x><div id=r></div></div><div id=s class=fx></div>", region), "s(=) | x: a(r)");
}

// A marker of an element of a flow is refused where the scroll container has a group for it, and an element that has none is no marker's.
TEST(Regions, OnlyAnElementWithAScrollMarkerIsRefusedForIt) {
  const std::string html = "<div id=s><p id=a class=x><b id=b>1</b></p><p id=c class=x><b id=d>2</b></p><div id=r class=fx></div></div>",
                    group = "#s{overflow:auto;scroll-marker-group:after}", refused = "! a ::scroll-marker in a named flow (7.Z2b)";
  const std::string plain = boxes(html.c_str(), "#s{overflow:auto}");
  EXPECT_EQ(plain.find("! "), std::string::npos) << plain;
  const struct {
    const char * marker;
    bool made;
  } cases[] = {
      {"", false},
      {"#b::scroll-marker{color:red}", false},
      {"#b::scroll-marker{content:none}", false},
      {"#a::scroll-marker{content:'m';display:none}", false},
      {"#b::scroll-marker{content:'';display:contents}", false},
      {"#b::scroll-marker{content:'m';display:contents}", true},
      {"#b::scroll-marker{content:''}", true},
      {"#b::scroll-marker{content:'m'}", true},
      {"#d::scroll-marker{content:'m';display:block}", true},
      {"#r::scroll-marker{content:'m'}", false}, // (it is in no flow)
  };
  for (const auto & c : cases) {
    const std::string got = boxes(html.c_str(), (group + c.marker).c_str());
    EXPECT_EQ(got.find(refused) != std::string::npos, c.made) << c.marker << ": " << got;
    EXPECT_EQ(got.find("! ") != std::string::npos, c.made) << c.marker << ": " << got;
    // With no group there is no place for one either.
    EXPECT_EQ(boxes(html.c_str(), (std::string("#s{overflow:auto}") + c.marker).c_str()), plain) << c.marker;
  }
}

// The limits the regions in `f` say their content has, in order: "auto" or a height.
void limits(const GLAY_Fragment * f, std::string & out) {
  if (const GLAY_FragmentRegion * k = glay__fragment_region(f)) {
    EXPECT_TRUE(glay__box_region(glay_fragment_box(f)));
    out += (out.empty() ? "" : " ") + (k->limited ? std::to_string(static_cast<int>(glay_unit_to_px(k->limit))) : std::string("auto"));
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    limits(glay_fragment_child(f, i), out);
  }
}

// What the layout of a region tells that of its flow: how high its content may be, where something other than its content says so.
TEST(Regions, ARegionSaysHowHighItsContentMayBe) {
  const struct {
    const char * regions;
    const char * want;
  } cases[] = {
      {"<div class=fx></div><div class=fx style='height:40px;padding:5px'></div><div class=fx style='height:40px;padding:5px;box-sizing:border-box'></div>", "auto 40 30"},
      {"<div class=fx style='max-height:30px'></div><div class=fx style='min-height:30px'></div><div class=fx style='height:50%'></div>", "30 auto auto"},
      // What a container gives its item is no limit, and what the item's own properties say is one.
      {"<div style='display:flex;height:50px'><div class=fx></div><div class=fx style='height:20px'></div><div class=fx style='max-height:30px'></div></div>", "auto 20 30"},
      {"<div style='display:grid;height:50px'><div class=fx></div></div>", "auto"},
      // Between insets it is as high as they make it.
      {"<div style='position:relative;height:60px'><div class=fx style='position:absolute;top:10px;bottom:15px'></div></div>", "35"},
      {"<div>none</div>", ""},
  };
  for (const auto & c : cases) {
    Page p(std::string("<div class=x></div>") + c.regions, kSheet);
    Context cx(p, false);
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * result = nullptr;
    GLAY_Error e{};
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    std::string got;
    limits(glay_layout_result_fragment(result), got);
    EXPECT_EQ(got, c.want) << c.regions;
    EXPECT_EQ(glay__fragment_region_inside(glay_layout_result_fragment(result)), !got.empty());
    glay_layout_result_unref(result);
  }
}

// An anonymous table is made of the parts that are next to each other in the flow, though they come from different places.
TEST(Regions, PartsOfTablesJoinInTheFlow) {
  const std::string cell = "style='display:table-cell'";
  Page p("<p id=a><b id=b class=x " + cell + ">1</b></p> <p id=c><b id=d class=x " + cell + ">2</b></p><div id=r class=fx></div>", kSheet);
  Context cx(p, false);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * result = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &result, nullptr), GLAY_OK);
  glay_layout_result_unref(result);
  GLAY_ContextView v;
  glay__context_view(cx.c, &v);
  ASSERT_EQ(v.regions->flow_count, 1u);
  size_t kids = 0;
  for (const GLAY_Box * k = glay_box_first_child(v.regions->flows[0].root); k; k = glay_box_next_sibling(k)) {
    kids++;
  }
  EXPECT_EQ(kids, 1u);
  EXPECT_EQ(laid(cx, p), "a c r(=) | x: b('1') d('2')");
}

// A document without a named flow has its boxes made once.
TEST(Regions, OnlyWhatHasAFlowPaysForIt) {
  for (const bool flows : {false, true}) {
    Page p(flows ? "<div class=x></div><div class=fx></div>" : "<div></div><div></div>", kSheet);
    Context cx(p);
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * result = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.field ? e.field : "");
    glay_layout_result_unref(result);
    GLAY_ContextStats stats = glay_context_stats(cx.c);
    EXPECT_EQ(stats.box_builds, flows ? 2u : 1u);
  }
}

// A change of either property makes the boxes again.
TEST(Regions, AChangeRebuildsTheBoxes) {
  Page p("<div id=a>1</div><div id=r>2</div>", std::string(kSheet) + ".m{flow-into:x} .n{flow-from:x} .p{flow-into:x;contain:style}");
  Context cx(p, false);
  auto after = [&](const char * id, const char * name) {
    GMARK_Tree_Node * n = p.el(id);
    if (name) {
      EXPECT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", name, 1), GMARK_TREE_OK);
      p.sync();
      const GLAY_Change change{n, GLAY_CHANGE_STYLE};
      EXPECT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    }
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * result = nullptr;
    EXPECT_EQ(glay_context_layout(cx.c, &env, &result, nullptr), GLAY_OK);
    glay_layout_result_unref(result);
    return laid(cx, p);
  };
  EXPECT_EQ(after("#a", nullptr), "a('1') r('2')");
  EXPECT_EQ(after("#a", "m"), "r('2')");
  EXPECT_EQ(after("#r", "n"), "r(=) | x: a('1')");
  EXPECT_EQ(after("#a", "p"), "r(=) | x: none");
  EXPECT_EQ(after("#a", "m"), "r(=) | x: a('1')");
  EXPECT_EQ(after("#a", "k"), "a('1') r(=) | x: none");
  EXPECT_EQ(after("#r", "k"), "a('1') r('2')");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
