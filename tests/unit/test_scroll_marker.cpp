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

// Scroll markers and scroll buttons (CSS Overflow 5): which boxes are made, where in the box tree, and in what order.
// Where they are laid out is the corpus's, against the pinned browser that has them.

#include "test_helpers.h"

#include <string>

namespace {

std::string pseudo_name(int pseudo) {
  static const char * const names[] = {"group", "marker", "bs", "is", "ie", "be"};
  if (pseudo >= GLAY_PSEUDO_SCROLL_MARKER_GROUP && pseudo <= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END) {
    return names[pseudo - GLAY_PSEUDO_SCROLL_MARKER_GROUP];
  }
  if (pseudo >= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP && pseudo <= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END) {
    return std::string("slot-") + names[pseudo - GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP];
  }
  if (pseudo == GLAY_PSEUDO_DETAILS_CONTENT) {
    return "slot";
  }
  return pseudo == GLAY_PSEUDO_NONE ? "" : std::to_string(pseudo);
}

// The boxes under `b` as text: an element by its id, a pseudo-element by "id::name", other boxes passed through; a box with boxes under it gives them in parentheses.
std::string tree(const Page & p, const GLAY_Box * b, const std::vector<const char *> & ids) {
  std::string out;
  for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
    const std::string inside = tree(p, k, ids);
    std::string name;
    if (!glay_box_anonymous(k)) {
      for (const char * id : ids) {
        if (glay_box_node(k) == p.el((std::string("#") + id).c_str())) {
          name = id;
        }
      }
      if (!name.empty() && glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
        name += "::" + pseudo_name(glay_box_pseudo(k));
      }
    }
    // A pseudo-element's text is a box of its own name inside it.
    std::string part = name.empty() ? inside : inside == name ? name : inside.empty() ? name : name + "(" + inside + ")";
    if (!part.empty()) {
      out += (out.empty() ? "" : " ") + part;
    }
  }
  return out;
}

struct Made {
  GLAY_LayoutResult * result = nullptr;
  std::string boxes;
  ~Made() {
    glay_layout_result_unref(result);
  }
};

std::string boxes(Context & cx, const Page & p, const std::vector<const char *> & ids) {
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  Made m;
  if (glay_context_layout(cx.c, &env, &m.result, &e) != GLAY_OK) {
    return std::string("error: ") + (e.message ? e.message : "") + " " + (e.field ? e.field : "");
  }
  return tree(p, glay_fragment_box(glay_layout_result_fragment(m.result)), ids);
}

const char * const kScroller = "body{font:10px/10px Ahem} .s{overflow:auto;height:40px}"
                               " .i::scroll-marker{content:'m'} .s::scroll-button(*){content:'b'}";

const std::vector<const char *> kIds = {"r", "w", "s", "a", "b", "c", "o", "t", "d"};

} // namespace

// The group before or after its scroll container, the four buttons before the container after a group that precedes, and
// the markers in the group in tree order.
TEST(ScrollMarker, TheBoxesGoBesideTheirScrollContainer) {
  const struct {
    const char * group;
    const char * expected;
  } cases[] = {
      {"before", "w(s::group(a::marker b::marker) s::bs s::is s::ie s::be s(a b) t)"},
      {"after", "w(s::bs s::is s::ie s::be s(a b) s::group(a::marker b::marker) t)"},
      {"none", "w(s::bs s::is s::ie s::be s(a b) t)"},
      // The keywords in either order; a mode with no side still makes the group, which then follows.
      {"links before", "w(s::group(a::marker b::marker) s::bs s::is s::ie s::be s(a b) t)"},
      {"tabs", "w(s::bs s::is s::ie s::be s(a b) s::group(a::marker b::marker) t)"},
  };
  for (const auto & c : cases) {
    Page p("<div id=w><div class=s id=s><div class=i id=a></div><div class=i id=b></div></div><div id=t></div></div>",
        std::string(kScroller) + ".s{scroll-marker-group:" + c.group + "}");
    Context cx(p);
    EXPECT_EQ(boxes(cx, p, {"w", "s", "a", "b", "t"}), c.expected) << c.group;
  }
}

// A cell scrolls too: its group and buttons are before and after it, as they are an inline-block's, and so not in the anonymous
// table made round it alone, which begins after what precedes the cell. In an inline box they break it, being blocks.
TEST(ScrollMarker, ACellsAreBesideItsAnonymousTable) {
  for (const char * side : {"before", "after"}) {
    for (const char * in : {"<span>", "<div>", "X<span>X"}) {
      std::string made[2];
      for (int cell = 0; cell < 2; cell++) {
        Page p(std::string("<div id=w>") + in + "<b class=s id=s><b class=i id=a></b></b></div>",
            std::string(kScroller) + "#s{scroll-marker-group:" + side + ";display:" + (cell ? "table-cell" : "inline-block") + "}");
        Context cx(p);
        made[cell] = boxes(cx, p, kIds);
      }
      EXPECT_EQ(made[1], made[0]) << side << in;
      EXPECT_EQ(made[1], std::string(side) == "before" ? "w(s::group(a::marker) s::bs s::is s::ie s::be s(a))" : "w(s::bs s::is s::ie s::be s(a) s::group(a::marker))") << in;
    }
  }
}

// An element's marker is in the group of its nearest scroll container along its containing blocks, and nowhere where
// that one has no group.
TEST(ScrollMarker, AMarkerIsInItsNearestScrollContainersGroup) {
  Page p("<div class=s id=s><div class=i id=a><div class=i id=b></div></div>"
         "<div id=t style='overflow:hidden'><div class=i id=c></div></div>"
         "<div class=i id=o style='position:absolute'></div><div class=i id=d></div></div>",
      std::string(kScroller) + ".s{scroll-marker-group:after} .s::scroll-button(*){content:none}");
  Context cx(p);
  // #c is in #t, a scroll container with no group; #o's containing block is the initial one, outside #s.
  EXPECT_EQ(boxes(cx, p, kIds), "s(a(b) t(c) o d) s::group(a::marker b::marker d::marker)");
}

// The root's group and buttons are its own boxes: the group first or last, the buttons before its content.
TEST(ScrollMarker, TheRootsAreItsChildren) {
  for (const char * side : {"before", "after"}) {
    Page p("<div class=i id=a></div>", std::string("body{font:10px/10px Ahem} .i::scroll-marker{content:'m'}"
                                                   " html::scroll-button(down){content:'b';display:block} html{scroll-marker-group:") +
                                           side + "}");
    Context cx(p);
    const std::string got = boxes(cx, p, {"a"});
    const std::string html = "html";
    GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    GLAY_LayoutResult * result = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    const GLAY_Box * root = glay_box_first_child(glay_fragment_box(glay_layout_result_fragment(result)));
    std::vector<int> pseudos;
    for (const GLAY_Box * k = glay_box_first_child(root); k; k = glay_box_next_sibling(k)) {
      if (!glay_box_anonymous(k)) {
        pseudos.push_back(glay_box_pseudo(k));
      }
    }
    const std::vector<int> expected = std::string(side) == "before"
        ? std::vector<int>{GLAY_PSEUDO_SCROLL_MARKER_GROUP, GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END, GLAY_PSEUDO_NONE}
        : std::vector<int>{GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END, GLAY_PSEUDO_NONE, GLAY_PSEUDO_SCROLL_MARKER_GROUP};
    EXPECT_EQ(pseudos, expected) << side << ": " << got;
    glay_layout_result_unref(result);
  }
}

// A group with no box of its own has none to attach markers to, and an element of `display: contents` has its marker all
// the same.
TEST(ScrollMarker, DisplayContents) {
  Page p("<div class=s id=s><div class=i id=a style='display:contents'></div></div>",
      std::string(kScroller) + ".s{scroll-marker-group:after} .s::scroll-button(*){content:none}");
  Context cx(p);
  EXPECT_EQ(boxes(cx, p, kIds), "s s::group(a::marker)");
  Page q("<div class=s id=s><div class=i id=a></div></div>",
      std::string(kScroller) + ".s{scroll-marker-group:after} .s::scroll-button(*){content:none}"
                               " .s::scroll-marker-group{display:contents}");
  Context cy(q);
  EXPECT_EQ(boxes(cy, q, kIds), "s(a)");
}

// A ::details-content that is a scroll container has its own group and markers.
TEST(ScrollMarker, TheSlotHasItsOwn) {
  Page p("<details open id=d><summary></summary><div class=i id=a></div></details>",
      std::string(kScroller) + "#d::details-content{overflow:auto;height:40px;scroll-marker-group:after}");
  Context cx(p);
  EXPECT_EQ(boxes(cx, p, {"d", "a"}), "d(d::slot(a) d::slot-group(a::marker))");
}

// A group that is a flex or grid container holds the markers as its items, and a group and buttons beside a scroll container
// that is an item are items too: block-level boxes, whatever their display.
TEST(ScrollMarker, FlexAndGridContainers) {
  const char * const displays[] = {"flex", "inline-flex", "grid", "-webkit-box"};
  for (const char * d : displays) {
    Page p("<div id=w><div class=s id=s><div class=i id=a></div><div class=i id=b></div></div></div>",
        std::string(kScroller) + ".s{scroll-marker-group:before} #w,.s::scroll-marker-group{display:" + d + "}");
    Context cx(p);
    EXPECT_EQ(boxes(cx, p, kIds), "w(s::group(a::marker b::marker) s::bs s::is s::ie s::be s(a b))") << d;
  }
  // The scroll container itself a flex container: its group and buttons are beside it, not items of it.
  Page p("<div class=s id=s style='display:flex'><div class=i id=a></div></div>", std::string(kScroller) + ".s{scroll-marker-group:after}");
  Context cx(p);
  EXPECT_EQ(boxes(cx, p, kIds), "s::bs s::is s::ie s::be s(a) s::group(a::marker)");
}

// A change that makes, or takes away, a group or a marker is laid out as a first layout would be.
TEST(ScrollMarker, AChangeRebuildsTheBoxes) {
  Page p("<div class=s id=s><div class=i id=a></div></div>",
      std::string(kScroller) + ".s::scroll-button(*){content:none} .s.g{scroll-marker-group:after} .i.q::scroll-marker{content:none}");
  Context cx(p);
  EXPECT_EQ(boxes(cx, p, kIds), "s(a)");
  GMARK_Tree_Node * s = p.el("#s");
  GLAY_Change ch{s, GLAY_CHANGE_STYLE};
  ASSERT_EQ(gmark_tree_element_set_attribute(s, nullptr, nullptr, "class", "s g", 3), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  EXPECT_EQ(boxes(cx, p, kIds), "s(a) s::group(a::marker)");
  GMARK_Tree_Node * a = p.el("#a");
  GLAY_Change change{a, GLAY_CHANGE_STYLE};
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "i q", 3), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  EXPECT_EQ(boxes(cx, p, kIds), "s(a) s::group");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
