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

#include <algorithm>
#include <cstring>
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
  if (pseudo == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER) {
    return pseudo == GLAY_PSEUDO_COLUMN_SCROLL_MARKER ? "col" : "slot-col";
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
        if (glay_box_node(k) == p.el(strcmp(id, "html") ? (std::string("#") + id).c_str() : id)) {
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
// With fragment boxes the root's group and buttons are still the viewport's: beside the boxes, and the group takes the markers of all of them.
TEST(ScrollMarker, ARootWithFragmentBoxesHasThemBesideItsBoxes) {
  for (const char * where : {"before", "after"}) {
    Page p("<div class=i id=a>A</div><div class=i id=b>B</div>",
        std::string("html{continue:fragments;height:100px;scroll-marker-group:") + where +
            "} .i{height:100px} .i::scroll-marker{content:'m'} html::scroll-marker-group{content:none} html::scroll-button(down){content:'d'}");
    Context cx(p);
    const bool before = std::string(where) == "before";
    EXPECT_EQ(boxes(cx, p, {"html", "a", "b"}), before ? "html::group(a::marker b::marker) html::be html html"
                                                       : "html::be html html html::group(a::marker b::marker)") << where;
  }
}

// What is in fragment boxes is scrolled by what scrolls its element, and has one marker however many styles its content has in them. An element
// whose fragment boxes would themselves scroll it is still refused: each would be a scroll container with a group of its own.
TEST(ScrollMarker, TheContentOfFragmentBoxesHasItsMarkers) {
  const std::string sheet = "body{font:10px/10px Ahem;orphans:1;widows:1} .s{overflow:auto;height:100px;scroll-marker-group:after}"
                            " #f{continue:fragments;height:20px} #f::nth-fragment(2){color:red} i{display:block;height:20px} i::scroll-marker{content:'m'}";
  Page p("<div class=s id=s><div id=f><i id=a></i><i id=b></i><i id=c></i></div></div>", sheet);
  Context cx(p);
  EXPECT_EQ(boxes(cx, p, {"s", "f", "a", "b", "c"}), "s(f f f) s::group(a::marker b::marker c::marker)");
  // A scroll container in the content has its own group in the content of each style.
  Page in("<div id=f><div class=s id=s><i id=a></i></div><div class=s id=t><i id=b></i></div></div>",
      sheet + " #f{height:100px}");
  Context other(in);
  Made m;
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  ASSERT_EQ(glay_context_layout(other.c, &env, &m.result, &e), GLAY_OK) << (e.message ? e.message : "");
  std::string shown;
  for (const GLAY_Box * k = glay_box_first_child(glay_fragment_box(glay_layout_result_fragment(m.result))); k; k = glay_box_next_sibling(k)) {
    for (const GLAY_Box * f = glay_box_first_child(k); f; f = glay_box_next_sibling(f)) {
      for (const GLAY_Box * b = glay_box_first_child(f); b; b = glay_box_next_sibling(b)) {
        if (const GLAY_Box * content = glay_box_fragment_content(b)) {
          shown += tree(in, content, {"s", "t", "a", "b"}) + ";";
        }
      }
    }
  }
  const std::string each = "s(a) s::group(a::marker) t(b) t::group(b::marker);";
  EXPECT_EQ(shown, each + each + each + each); // the content has two sets of styles, and each box shows one of them whole
  Page own("<div id=f class=s><i id=a></i></div>", sheet);
  Context last(own);
  EXPECT_EQ(boxes(last, own, {"f", "a"}), "error: The document uses a feature that is not supported yet a ::scroll-marker in a named flow");
}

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

// Each column of a multi-column container has the ::column::scroll-marker, however many columns there are, in the group of the nearest
// scroll container from the container itself outwards, after the markers of what is in the columns (pinned Chromium).
TEST(ScrollMarker, EachColumnHasOne) {
  const std::string sheet = "body{font:10px/10px Ahem;margin:0} .s{overflow:hidden;scroll-marker-group:after;width:100px}"
                            ".c{columns:2;gap:0;column-fill:auto;height:20px} .c::column::scroll-marker{content:''} .i::scroll-marker{content:''}"
                            ".s::scroll-marker-group{display:flex}";
  const struct {
    const char * name;
    const char * body;
    const char * more;
    const char * expected;
  } cases[] = {
      {"three", "<div class='s c' id=s><div id=a style='height:50px'></div></div>", "", "s(a) s::group(s::col s::col s::col)"},
      {"one", "<div class='s c' id=s><div id=a style='height:10px'></div></div>", "", "s(a) s::group(s::col)"},
      {"empty", "<div class='s c' id=s></div>", "", "s s::group(s::col)"},
      {"out of flow alone", "<div class='s c' id=s><div id=a style='position:absolute'></div></div>", "", "s(a) s::group(s::col)"},
      {"rows", "<div class='s c' id=s style='column-height:20px;height:auto'><div id=a style='height:90px'></div></div>", "",
          "s(a) s::group(s::col s::col s::col s::col s::col)"},
      {"spanner", "<div class='s c' id=s style='height:auto'><div id=a style='height:20px'></div><div id=b style='column-span:all;height:5px'></div><div id=c style='height:10px'></div></div>",
          "", "s(a b c) s::group(s::col s::col s::col)"},
      {"counters", "<div class=s id=s style='counter-reset:k;columns:1;height:100px'><p>1</p><p>2</p><p>3</p></div>",
          "p{height:100px;margin:0} .s::column::scroll-marker{content:counter(k);counter-increment:k;height:100px;width:100px}", "s s::group(s::col s::col s::col)"},
      {"markers in it", "<div class='s c' id=s><div class=i id=a style='height:50px'></div></div>", "", "s(a) s::group(a::marker s::col s::col s::col)"},
      {"in a scroller", "<div class=s id=s><div class='c i' id=c><div id=a style='height:30px'></div></div><div class=i id=b></div></div>", "",
          "s(c(a) b) s::group(c::marker c::col c::col b::marker)"},
      {"no group", "<div class='s c' id=s><div id=a style='height:50px'></div></div>", ".s{scroll-marker-group:none}", "s(a)"},
      {"no content", "<div class='s c' id=s><div id=a style='height:50px'></div></div>", ".c::column::scroll-marker{content:none}", "s(a) s::group"},
      {"no columns shown", "<div class='s c' id=s><div id=a style='height:50px'></div></div>", ".c::column{display:none}", "s(a) s::group"},
      {"fieldset", "<fieldset class='s c' id=s style='border:0;padding:0;margin:0'><div id=a style='height:50px'></div></fieldset>", "", "s(a) s::group(s::col s::col s::col)"},
      {"element and slot", "<div id=w class=s><details class=c open id=d style='height:auto'><summary style='display:block;height:1px'></summary><div id=a style='height:50px'></div></details></div>",
          "#w{height:100px} #d::details-content{columns:2;column-fill:auto;height:20px} #d::details-content::column::scroll-marker{content:''}",
          "w(d(d::slot(a))) w::group(d::slot-col d::slot-col d::slot-col d::col)"},
      {"no columns shown in the slot", "<details open id=d><summary></summary><div id=a style='height:50px'></div></details>",
          "#d::details-content{overflow:hidden;scroll-marker-group:after;width:100px;columns:2;column-fill:auto;height:20px}"
          "#d::details-content::column::scroll-marker{content:''} #d::details-content::column{display:none}", "d(d::slot(a) d::slot-group)"},
      {"slot", "<details open id=d><summary></summary><div id=a style='height:50px'></div></details>",
          "#d::details-content{overflow:hidden;scroll-marker-group:after;width:100px;columns:2;column-fill:auto;height:20px}"
          "#d::details-content::column::scroll-marker{content:''}",
          "d(d::slot(a) d::slot-group(d::slot-col d::slot-col d::slot-col))"},
  };
  for (const auto & k : cases) {
    Page p(k.body, sheet + k.more);
    Context cx(p);
    EXPECT_EQ(boxes(cx, p, kIds), k.expected) << k.name;
    EXPECT_EQ(boxes(cx, p, kIds), k.expected) << k.name << " again";
  }
}

// How many markers there are follows the columns of each layout, also where the markers take room from the columns.
TEST(ScrollMarker, ColumnsThatChange) {
  Page p("<div class=c id=s><div id=a></div></div>",
      "body{font:10px/10px Ahem;margin:0} .c{overflow:hidden;scroll-marker-group:after;width:100px;columns:2;gap:0;column-fill:auto;height:20px}"
      ".c::column::scroll-marker{content:''} #a{height:50px} .t #a{height:70px} .l #a{height:15px} .n::column::scroll-marker{content:none}");
  Context cx(p);
  GMARK_Tree_Node * s = p.el("#s");
  const struct {
    const char * cls;
    const char * expected;
  } steps[] = {{"c", "s(a) s::group(s::col s::col s::col)"}, {"c t", "s(a) s::group(s::col s::col s::col s::col)"},
      {"c l", "s(a) s::group(s::col)"}, {"c n", "s(a) s::group"}, {"c", "s(a) s::group(s::col s::col s::col)"}};
  for (const auto & k : steps) {
    GLAY_Change ch{s, GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(s, nullptr, nullptr, "class", k.cls, strlen(k.cls)), GMARK_TREE_OK);
    p.sync();
    GLAY_Change below{p.el("#a"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
    ASSERT_EQ(glay_context_changed(cx.c, &below, 1, nullptr), GLAY_OK);
    EXPECT_EQ(boxes(cx, p, kIds), k.expected) << k.cls;
  }
  // The group may be of a scroll container around it.
  Page o("<div id=w><div class=n id=s><div id=a></div></div></div>",
      "body{font:10px/10px Ahem;margin:0} #w{overflow:hidden;scroll-marker-group:after} #s{width:100px;columns:2;gap:0;column-fill:auto;height:20px}"
      ".c::column::scroll-marker{content:''} #a{height:50px}");
  Context co(o);
  for (const char * cls : {"n", "c", "n", "c"}) {
    GLAY_Change ch{o.el("#s"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(o.el("#s"), nullptr, nullptr, "class", cls, 1), GMARK_TREE_OK);
    o.sync();
    ASSERT_EQ(glay_context_changed(co.c, &ch, 1, nullptr), GLAY_OK);
    EXPECT_EQ(boxes(co, o, kIds), *cls == 'c' ? "w(s(a)) w::group(s::col s::col s::col)" : "w(s(a)) w::group") << cls;
  }
  // Each marker is 10px high above the columns, which are the higher the fewer markers there are: 60px less 10px for each. With three
  // there are 30px for 90px of content, which needs three columns.
  Page q("<div id=w><div class=c id=s><div id=a></div></div></div>",
      "body{margin:0} #w{display:flex;flex-direction:column;height:60px;width:100px} .c{overflow:hidden;scroll-marker-group:before;columns:2;gap:0;"
      "column-fill:auto;flex:1 1 0;min-height:0} .c::column::scroll-marker{content:'';display:block;height:10px} #a{height:90px}");
  Context cy(q);
  EXPECT_EQ(boxes(cy, q, kIds), "w(s::group(s::col s::col s::col) s(a))");
}

// The number of columns goes to and fro with that of the markers: the container is as high as its group, at one marker 10px, which makes six
// columns, and at six 60px, which makes one. The boxes are made again no more often than a bound, and then none loses its marker.
TEST(ScrollMarker, ColumnsThatNeverSettle) {
  Page p("<div id=w><div id=s><div id=a></div></div></div>",
      "body{margin:0} #w{display:flex;width:200px} #s{overflow:hidden;contain:size;width:100px;columns:1;gap:0;column-fill:auto;scroll-marker-group:after}"
      "#a{height:60px} #s::column::scroll-marker{content:'';display:block;height:10px}");
  {
    Context cx(p);
    EXPECT_EQ(boxes(cx, p, kIds), "w(s(a) s::group(s::col s::col s::col s::col s::col s::col))");
    EXPECT_EQ(boxes(cx, p, kIds), "w(s(a) s::group(s::col s::col s::col s::col s::col s::col))") << "again";
  }
  for (uint32_t most : {3u, 5u}) {
    GLAY_Limits l{};
    l.max_restarts = most;
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = p.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.limits = &l;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    Made m;
    EXPECT_EQ(glay_context_layout(c, &env, &m.result, &e), most == 3 ? GLAY_ERR_LIMIT : GLAY_OK);
    EXPECT_STREQ(e.field ? e.field : "", most == 3 ? "max_restarts" : "");
    glay_layout_result_unref(m.result);
    m.result = nullptr;
    glay_context_destroy(c);
  }
}

// The search for their number begins anew where an answer about a container changes the content: it may then have fewer columns again. Ten markers of
// 10px leave 100px of 200 for 1000px of content, which takes four layouts to find, and with 100px of content one is enough.
TEST(ScrollMarker, ColumnsAfterAContainersAnswer) {
  Page p("<div id=o><div id=w><div id=s><div id=a></div></div></div></div>",
      "body{margin:0} #o{container-type:inline-size;width:100px} #w{display:flex;flex-direction:column;height:200px} #s{overflow:hidden;scroll-marker-group:before;"
      "columns:1;column-fill:auto;flex:1 1 0;min-height:0} #s::column::scroll-marker{content:'';display:block;height:10px} #a{height:1000px}"
      "@container (width > 50px) { #a{height:100px} }");
  Context cx(p);
  EXPECT_EQ(boxes(cx, p, {"w", "s", "a"}), "w(s::group(s::col) s(a))");
}

// A container that no longer has markers costs no layouts for them when its columns change.
TEST(ScrollMarker, ColumnsWithoutMarkersAreNotCounted) {
  const std::string sheet = "body{font:10px/10px Ahem;margin:0} div.x{overflow:hidden;scroll-marker-group:after;width:100px;columns:2;gap:0;column-fill:auto;height:20px}"
                            ".c::column::scroll-marker{content:''} #a{height:50px} #a.l{height:10px}";
  GLAY_Environment env = viewport(800, 600);
  uint64_t layouts[2];
  for (int had = 0; had < 2; had++) {
    Page p(std::string("<div class='x ") + (had ? "c" : "n") + "' id=s><div id=a></div></div><div class='x c'>X</div>", sheet);
    Context cx(p);
    const auto change = [&](const char * id, const char * cls) {
      GLAY_Change ch{p.el(id), GLAY_CHANGE_STYLE};
      ASSERT_EQ(gmark_tree_element_set_attribute(p.el(id), nullptr, nullptr, "class", cls, strlen(cls)), GMARK_TREE_OK);
      p.sync();
      ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
    };
    glay_test_work(cx, env);
    change("#s", "x n");
    glay_test_work(cx, env);
    change("#a", "l");
    layouts[had] = glay_test_work(cx, env).layouts;
  }
  EXPECT_EQ(layouts[1], layouts[0]);
}

// The boxes made again for the markers have as many fragment boxes as were found: they are not looked for again.
TEST(ScrollMarker, TheFragmentBoxesAreKept) {
  uint32_t least[2];
  for (int with = 0; with < 2; with++) {
    Page p("<div id=f><p>1</p><p>2</p><p>3</p><p>4</p><p>5</p><p>6</p></div><div id=s><div id=a></div></div>",
        std::string("body{font:10px/10px Ahem;margin:0} p{margin:0;height:10px} #f{continue:fragments;height:10px;width:100px}"
                    "#s{overflow:hidden;scroll-marker-group:after;width:100px;columns:2;gap:0;column-fill:auto;height:20px} #a{height:50px}") +
            (with ? "#s::column::scroll-marker{content:''}" : ""));
    least[with] = 0;
    for (GLAY_Result r = GLAY_ERR_LIMIT; r == GLAY_ERR_LIMIT && least[with] < 50;) {
      GLAY_Limits l{};
      l.max_restarts = ++least[with];
      GLAY_ContextOptions o = glay_context_options_default();
      o.tree = p.t();
      o.registry = registry();
      o.fonts = glay_test_fonts(true);
      o.limits = &l;
      GLAY_Context * c = nullptr;
      ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
      GLAY_Environment env = viewport(800, 600);
      GLAY_Error e{};
      Made m;
      r = glay_context_layout(c, &env, &m.result, &e);
      ASSERT_TRUE(r == GLAY_OK || r == GLAY_ERR_LIMIT) << e.message;
      glay_layout_result_unref(m.result);
      m.result = nullptr;
      glay_context_destroy(c);
    }
  }
  EXPECT_GT(least[0], 1u);
  EXPECT_EQ(least[1], least[0]);
}

namespace {

size_t column_marker_count(const GLAY_Fragment * from) {
  size_t n = 0;
  std::vector<const GLAY_Fragment *> open{from};
  while (!open.empty()) {
    const GLAY_Fragment * f = open.back();
    open.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    n += b && !glay_box_anonymous(b) && glay_box_pseudo(b) == GLAY_PSEUDO_COLUMN_SCROLL_MARKER;
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      open.push_back(glay_fragment_child(f, i));
    }
  }
  return n;
}

} // namespace

// A container that is divided between pages has the columns of all of them, so the group on its first page has a marker for
// each (Chromium): the count is known after the last page, and the pages are then laid out again. One in an element with
// fragment boxes has those of each.
TEST(ScrollMarker, ColumnsInPieces) {
  const std::string sheet = "body{font:10px/10px Ahem;margin:0;orphans:1;widows:1} #s{overflow:hidden;width:100px;columns:2;gap:0;orphans:1;widows:1}"
                            "#s::scroll-marker-group{height:10px;display:flex} #s::column::scroll-marker{content:'';width:5px}";
  std::string text = "<div id=s>";
  for (int i = 0; i < 30; i++) {
    text += "a<br>a<br>a<br>";
  }
  text += "</div>";
  for (const char * side : {"before", "after"}) {
    Page p(text, sheet + "#s{scroll-marker-group:" + side + "}");
    Context cx(p);
    GLAY_Environment env = viewport(400, 400);
    std::vector<size_t> marks;
    int passes = 0;
    for (; passes < 5 && (!passes || !glay_context_pages_settled(cx.c)); passes++) {
      marks.clear();
      GLAY_BreakToken * after = nullptr;
      for (uint32_t number = 1; number == 1 || after; number++) {
        GLAY_PageInput in{};
        GLAY_Page page{};
        GLAY_Error e{};
        in.size = sizeof in;
        page.size = sizeof page;
        in.number = number;
        in.width = U(400);
        in.height = U(150);
        in.after = after;
        ASSERT_EQ(glay_context_layout_page(cx.c, &in, &env, &page, &e), GLAY_OK) << e.message;
        ASSERT_LT(number, 10u);
        // A page laid out again as it was counts its columns once.
        GLAY_Page again{};
        again.size = sizeof again;
        ASSERT_EQ(glay_context_layout_page(cx.c, &in, &env, &again, &e), GLAY_OK) << e.message;
        glay_page_release(&again);
        marks.push_back(column_marker_count(glay_layout_result_fragment(page.result)));
        glay_break_token_unref(after);
        after = page.next;
        page.next = nullptr;
        glay_page_release(&page);
      }
    }
    EXPECT_EQ(passes, 2) << side;
    ASSERT_GT(marks.size(), 1u) << side;
    // 90 lines: a group before takes a line of each of the first page's columns, and the last lines need an eighth; a
    // group after has a page to itself beyond six full columns.
    EXPECT_EQ(marks.size(), 4u) << side;
    EXPECT_EQ(std::string(side) == "before" ? marks.front() : marks.back(), std::string(side) == "before" ? 8u : 6u) << side;
    EXPECT_TRUE(cx.refused.features.empty());
  }
  // In an element with fragment boxes each has its columns: two boxes of two.
  Page p("<div id=f><div id=s><div id=a></div></div></div>",
      "body{margin:0} #f{continue:fragments;height:40px;width:100px} #s{overflow:hidden;scroll-marker-group:after;columns:2;gap:0;"
      "column-fill:auto;height:40px} #a{height:150px} #s::column::scroll-marker{content:''}");
  Context cx(p, false);
  Made m;
  GLAY_Environment env = viewport(400, 400);
  GLAY_Error e{};
  ASSERT_EQ(glay_context_layout(cx.c, &env, &m.result, &e), GLAY_OK) << e.message;
  EXPECT_EQ(column_marker_count(glay_layout_result_fragment(m.result)), 4u);
  EXPECT_TRUE(cx.refused.features.empty());
}

// The markers of a container's columns are boxes of their own, though they have one element and one pseudo-element: each sticks by itself, and
// an anchor is one of them, the last.
TEST(ScrollMarker, AColumnsMarkerIsABoxByItself) {
  Page p("<div id=w><div id=s><div id=a></div></div><div id=o></div></div>",
      "body{font:10px/10px Ahem;margin:0} #w{position:relative;overflow:hidden;width:40px} #s{overflow:hidden;scroll-marker-group:after;width:100px;columns:2;gap:0;column-fill:auto;"
      "height:20px} #a{height:50px} #s::scroll-marker-group{width:60px;height:10px} #s::column::scroll-marker{content:'x';position:sticky;"
      "left:0;anchor-name:--m} #o{position:absolute;position-anchor:--m;left:anchor(left);width:anchor-size(width);height:5px}");
  Context cx(p);
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  Made m;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &m.result, &e), GLAY_OK) << e.message;
  const GLAY_Fragment * scroller = nullptr;
  std::vector<const GLAY_Fragment *> marks;
  double left = -1, width = -1;
  std::vector<std::pair<const GLAY_Fragment *, double>> todo;
  todo.emplace_back(glay_layout_result_fragment(m.result), 0);
  while (!todo.empty()) {
    const auto [f, x] = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    if (b && !glay_box_anonymous(b)) {
      if (glay_box_node(b) == p.el("#w")) {
        scroller = f;
      }
      if (glay_box_pseudo(b) == GLAY_PSEUDO_COLUMN_SCROLL_MARKER) {
        marks.push_back(f);
      }
      if (glay_box_node(b) == p.el("#o")) {
        left = x;
        width = glay_unit_to_px(glay_fragment_size(f).inline_size);
      }
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      todo.emplace_back(glay_fragment_child(f, i), x + glay_unit_to_px(glay_fragment_child_offset(f, i).inline_offset));
    }
  }
  EXPECT_EQ(left, 20);
  EXPECT_EQ(width, 10);
  ASSERT_NE(scroller, nullptr);
  ASSERT_EQ(marks.size(), 3u);
  GLAY_ScrollState at{};
  at.size = sizeof at;
  at.inline_offset = U(15);
  size_t count = 0;
  ASSERT_EQ(glay_fragment_sticky_shifts(scroller, &at, nullptr, 0, &count, &e), GLAY_OK);
  std::vector<GLAY_StickyShift> shifts(count);
  ASSERT_EQ(glay_fragment_sticky_shifts(scroller, &at, shifts.data(), count, &count, &e), GLAY_OK);
  std::vector<double> by(3, 0);
  for (const GLAY_StickyShift & k : shifts) {
    for (size_t i = 0; i < 3; i++) {
      by[i] += k.fragment == marks[i] ? glay_unit_to_px(k.x) : 0;
    }
  }
  EXPECT_EQ(by, (std::vector<double>{15, 5, 0}));
}

namespace {

// Where the root's marker group and its block-end button are, and the element #a, as "x,y" of each.
std::string root_parts(const std::string & sheet_of_root) {
  Page q("<div id=a></div><div id=b></div>",
      "body{margin:0;width:120px;height:60px} html::scroll-marker-group{width:200px;height:20px;display:flex}"
      " html::scroll-button(down){content:'';display:block;width:40px;height:16px} div{height:30px}"
      " div::scroll-marker{content:'';width:10px;height:10px} " + sheet_of_root);
  Context cx(q);
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  Made m;
  if (glay_context_layout(cx.c, &env, &m.result, &e) != GLAY_OK) {
    return std::string("error: ") + e.message + " " + (e.field ? e.field : "");
  }
  std::string group = "-", button = "-", a = "-";
  struct At {
    const GLAY_Fragment * f;
    double x, y;
  };
  std::vector<At> open{{glay_layout_result_fragment(m.result), 0, 0}};
  while (!open.empty()) {
    const At at = open.back();
    open.pop_back();
    const GLAY_Box * box = glay_fragment_box(at.f);
    if (box && !glay_box_anonymous(box)) {
      const std::string here = std::to_string((int)at.x) + "," + std::to_string((int)at.y);
      if (glay_box_pseudo(box) == GLAY_PSEUDO_SCROLL_MARKER_GROUP) {
        group = here;
      }
      else if (glay_box_pseudo(box) == GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END) {
        button = here;
      }
      else if (glay_box_node(box) == q.el("#a") && glay_box_pseudo(box) == GLAY_PSEUDO_NONE) {
        a = here;
      }
    }
    for (size_t i = 0; i < glay_fragment_child_count(at.f); i++) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, i);
      open.push_back({glay_fragment_child(at.f, i), at.x + glay_unit_to_px(o.inline_offset), at.y + glay_unit_to_px(o.block_offset)});
    }
  }
  return group + " " + button + " " + a;
}

} // namespace

// The root's group and buttons are its boxes, whatever it is: a table takes them into anonymous cells as anything that is
// no part of a table, and a multi-column container flows them in its columns (CSS Overflow 5; Chromium has the group there).
TEST(ScrollMarker, ARootThatIsATableOrHasColumns) {
  const std::string box = "margin:10px;border:4px solid;";
  const std::string table = "html{display:table;" + box + "border-spacing:6px;padding:3px;scroll-marker-group:";
  EXPECT_EQ(root_parts(table + "before}"), "23,23 23,43 23,59");
  EXPECT_EQ(root_parts(table + "after}"), "23,99 23,23 23,39");
  // The parts of the table are between: the group that follows is after them, and the one before is not.
  const std::string rows = "body{display:table-row-group} div{display:table-row} html{display:table;scroll-marker-group:";
  EXPECT_EQ(root_parts(rows + "after}"), "0,76 0,0 0,16");
  EXPECT_EQ(root_parts(rows + "before}"), "0,0 0,20 0,36");
  EXPECT_EQ(root_parts(rows + "after} html::scroll-button(down){content:none}"), "0,60 - 0,0");
  const std::string columns = "body{height:150px} html{columns:2;column-gap:10px;column-fill:auto;height:100px;" + box +
      "scroll-marker-group:";
  EXPECT_EQ(root_parts(columns + "before}"), "14,14 14,34 14,50");
  EXPECT_EQ(root_parts(columns + "after}"), "405,80 14,14 14,30");
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

// A page whose element interface answers layout's scroll states (markup_tree.h, "Scroll state").
struct Stated {
  Page * page = nullptr;
  GMARK_CSS_Markup_Options options{};
  static uint64_t state(void * user, const GMARK_Tree_Node * element) {
    Page * p = static_cast<Stated *>(user)->page;
    return p ? glay_markup_tree_state(p->adapter, element) : 0;
  }
  static uint64_t pseudo(void * user, const GMARK_Tree_Node * element, const GMARK_CSS_Selector_List * list, size_t links) {
    Page * p = static_cast<Stated *>(user)->page;
    return p ? glay_markup_tree_pseudo_state(p->adapter, element, list, links) : 0;
  }
  Stated() {
    options.user = this;
    options.state = &state;
    options.pseudo_state = &pseudo;
  }
};

std::string z_of(const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = s ? gmark_css_computed_root(s, gmark_css_registry_find_property(registry(), "z-index", 7)) : nullptr;
  char * text = nullptr;
  size_t n = 0;
  if (!v || gmark_css_serialize_value_buffer(v, nullptr, &text, &n) != GMARK_CSS_OK) {
    return "-";
  }
  const std::string out(text, n);
  gmark_css_serialize_buffer_free(nullptr, text);
  return out;
}

std::string z(const Page & p, const char * selector, const char * pseudo = nullptr) {
  GMARK_CSS_Computed_Style * s = nullptr;
  EXPECT_EQ(gmark_cssom_document_computed_style(p.doc, gmark_css_markup_handle(p.el(selector)), pseudo,
                pseudo ? std::strlen(pseudo) : 0, &s), GMARK_CSS_OK);
  const std::string out = z_of(s);
  gmark_css_computed_free(s);
  return out;
}

// Where the caller has one element scrolled to, in device px.
struct ScrolledTo {
  const GMARK_Tree_Node * node = nullptr;
  int inline_px = 0, block_px = 0;
  GLAY_ViewSource source{};
  static bool state(void * user, const void * container, int, GLAY_ScrollState * out) {
    const ScrolledTo * s = static_cast<ScrolledTo *>(user);
    if (container != s->node) {
      return false;
    }
    bool clamped = false;
    (void)glay_unit_from_px(s->inline_px, &out->inline_offset, &clamped);
    (void)glay_unit_from_px(s->block_px, &out->block_offset, &clamped);
    return true;
  }
  ScrolledTo() {
    source.size = sizeof source;
    source.user = this;
    source.state = &state;
  }
};

GLAY_Result lay(Context & cx, const ScrolledTo * at = nullptr, GLAY_LayoutResult ** keep = nullptr) {
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  GLAY_LayoutResult * result = nullptr;
  env.view = at ? &at->source : nullptr;
  const GLAY_Result r = glay_context_layout(cx.c, &env, &result, &e);
  EXPECT_EQ(r, GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (keep) {
    *keep = result;
  }
  else {
    glay_layout_result_unref(result);
  }
  return r;
}

// The z-index of each column marker's box, in order.
std::string column_states(GLAY_LayoutResult * r) {
  std::string out;
  std::vector<const GLAY_Box *> open{glay_fragment_box(glay_layout_result_fragment(r))};
  while (!open.empty()) {
    const GLAY_Box * b = open.back();
    open.pop_back();
    if (!glay_box_anonymous(b) && glay_box_pseudo(b) == GLAY_PSEUDO_COLUMN_SCROLL_MARKER) {
      out += z_of(static_cast<const GMARK_CSS_Computed_Style *>(glay_box_style(b)));
    }
    std::vector<const GLAY_Box *> kids;
    for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
      kids.push_back(k);
    }
    open.insert(open.end(), kids.rbegin(), kids.rend());
  }
  return out;
}

const char * const kButtonStates = "::scroll-button(*){content:'b'} ::scroll-button(*):enabled{z-index:2} ::scroll-button(*):disabled{z-index:1}";

} // namespace

// CSS Overflow 5, "Scroll Buttons": ":disabled ... matches a given button when their originating element can't be
// scrolled in their associated direction", each button by its flow-relative direction.
TEST(ScrollState, ButtonsAreEnabledWhereTheirContainerCanScroll) {
  for (const char * dir : {"ltr", "rtl"}) {
    Stated host;
    Page p("<div class=s id=s><div style='width:300px;height:10px'></div></div>",
        std::string(".s{overflow:auto;width:100px;height:40px;direction:") + dir + "}" + kButtonStates, false, false, nullptr,
        &host.options);
    host.page = &p;
    Context cx(p);
    ScrolledTo at;
    at.node = p.el("#s");
    const auto states = [&]() {
      return z(p, "#s", "::scroll-button(block-start)") + z(p, "#s", "::scroll-button(inline-start)") +
          z(p, "#s", "::scroll-button(inline-end)") + z(p, "#s", "::scroll-button(block-end)");
    };
    EXPECT_EQ(states(), "autoautoautoauto") << "nothing is known before a layout";
    lay(cx, &at);
    EXPECT_EQ(states(), "1121") << dir;
    at.inline_px = 100;
    lay(cx, &at);
    EXPECT_EQ(states(), "1221") << dir;
    at.inline_px = 200;
    lay(cx, &at);
    EXPECT_EQ(states(), "1211") << dir;
  }
}

// States that never settle, a disabled button taking the room that would enable it, end after a bounded number of
// layouts.
TEST(ScrollState, StatesThatDoNotSettleEnd) {
  Stated host;
  Page p("<div style='display:flex;width:110px'><div class=s id=s><div style='width:100px;height:10px'></div></div></div>",
      ".s{overflow:hidden;flex:1;min-width:0} ::scroll-button(inline-end){content:'';width:0;flex:none}"
      " ::scroll-button(inline-end):disabled{width:50px}", false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  EXPECT_EQ(lay(cx), GLAY_OK);
  EXPECT_EQ(lay(cx), GLAY_OK);
}

// CSS Overflow 5, "Calculating the Active Scroll Marker", of a ::scroll-marker-group: one marker of the group is
// :target-current, those before it :target-before and those after :target-after.
TEST(ScrollState, TheMarkerOfWhereTheContainerIsScrolledIsCurrent) {
  Stated host;
  Page p("<div class=s id=s><div class=i id=a></div><div class=i id=b></div><div class=i id=c></div><div class=i id=d></div></div>",
      ".s{overflow:auto;width:100px;height:100px;scroll-marker-group:after} .i{height:100px}"
      " .i::scroll-marker{content:'m';z-index:0} .i::scroll-marker:target-before{z-index:1}"
      " .i::scroll-marker:target-current{z-index:2} .i::scroll-marker:target-after{z-index:3}",
      false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  ScrolledTo at;
  at.node = p.el("#s");
  const auto states = [&]() {
    return z(p, "#a", "::scroll-marker") + z(p, "#b", "::scroll-marker") + z(p, "#c", "::scroll-marker") + z(p, "#d", "::scroll-marker");
  };
  lay(cx, &at);
  EXPECT_EQ(states(), "2333");
  at.block_px = 100;
  lay(cx, &at);
  EXPECT_EQ(states(), "1233");
  at.block_px = 300;
  lay(cx, &at);
  EXPECT_EQ(states(), "1112");
}

// "Let primary be the primary scrolling axis, assumed to be the block direction of the container's writing-mode", the
// inline axis deciding what it leaves tied: of two targets, the one first down the page in horizontal-tb and first
// along it in vertical-lr.
TEST(ScrollState, TheBlockAxisDecidesFirst) {
  for (const char * mode : {"horizontal-tb", "vertical-lr"}) {
    Stated host;
    Page p("<div class=s id=s><div class=far></div><div class=i id=a style='left:100px;top:0'></div>"
           "<div class=i id=b style='left:0;top:100px'></div></div>",
        std::string(".s{overflow:scroll;width:200px;height:200px;position:relative;scroll-marker-group:after;writing-mode:") + mode +
            "} .far{position:absolute;width:800px;height:800px} .i{position:absolute;width:50px;height:50px}"
            " .i::scroll-marker{content:'m'} .i::scroll-marker:target-current{z-index:2}",
        false, false, nullptr, &host.options);
    host.page = &p;
    Context cx(p);
    lay(cx);
    EXPECT_EQ(z(p, "#a", "::scroll-marker") + z(p, "#b", "::scroll-marker"),
        std::string(mode) == "horizontal-tb" ? "2auto" : "auto2") << mode;
  }
}

// "scroll-target-group: auto": the links under it whose targets are in the document are its markers, and `a` itself is
// :target-current.
TEST(ScrollState, TheLinksOfAScrollTargetGroup) {
  Stated host;
  Page p("<div id=w><a id=x href='#a'>x</a><a id=y href='#b'>y</a><a id=n href='#nothing'>n</a></div>"
         "<div class=s id=s><div class=i id=a></div><div class=i id=b></div></div>",
      "#w{scroll-target-group:auto} .s{overflow:auto;height:100px} .i{height:100px}"
      " a{z-index:1} a:target-current{z-index:2}",
      false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  ScrolledTo at;
  at.node = p.el("#s");
  lay(cx, &at);
  EXPECT_EQ(z(p, "#x") + z(p, "#y") + z(p, "#n"), "211");
  at.block_px = 100;
  lay(cx, &at);
  EXPECT_EQ(z(p, "#x") + z(p, "#y") + z(p, "#n"), "121");
}

// The ::column::scroll-markers of a container are of one selector, and their boxes differ in style by which is current.
TEST(ScrollState, TheColumnsMarkerThatIsCurrent) {
  Stated host;
  Page p("<div class=s id=s>a<br>a<br>b<br>b<br>c<br>c</div>",
      "body{font:10px/10px Ahem} .s{overflow:hidden;width:100px;height:20px;columns:1;column-gap:0;column-fill:auto;"
      "scroll-marker-group:after} .s::column::scroll-marker{content:'m';z-index:1}"
      " .s::column::scroll-marker:target-current{z-index:2}",
      false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  ScrolledTo at;
  at.node = p.el("#s");
  for (const auto & c : {std::pair<int, const char *>{0, "211"}, {100, "121"}, {200, "112"}, {0, "211"}}) {
    GLAY_LayoutResult * r = nullptr;
    at.inline_px = c.first;
    lay(cx, &at, &r);
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(column_states(r), c.second) << c.first;
    glay_layout_result_unref(r);
  }
}

namespace {

// The states of the markers of four targets in a container 100px high, each 100px high but as `second` and `first`, the
// styles of the second and the first, say; scrolled to `at`. 1 before the current marker, 2 the current, 3 after.
std::string marked(const char * second, int at, const char * first = "") {
  Stated host;
  Page p("<div class=s id=s><div class=i id=a></div><div class=i id=b></div><div class=i id=c></div><div class=i id=d></div></div>",
      std::string(".s{overflow:auto;width:100px;height:100px;scroll-marker-group:after} .i{height:100px}"
      " .i::scroll-marker{content:'m';z-index:1} .i::scroll-marker:target-current{z-index:2} .i::scroll-marker:target-after{z-index:3}"
      " #a{") + first + "} #b{" + second + "}", false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  ScrolledTo to;
  to.node = p.el("#s");
  to.block_px = at;
  lay(cx, &to);
  return z(p, "#a", "::scroll-marker") + z(p, "#b", "::scroll-marker") + z(p, "#c", "::scroll-marker") + z(p, "#d", "::scroll-marker");
}

} // namespace

// A target is brought into view as its `scroll-snap-align` has it, snap container or not (Chromium): after a first of
// 200px, the second, 50px high in a port of 100px, is at 200px for `start`, 175 for `center` and 150 for `end`, and is
// current from 50px before that.
TEST(ScrollState, ATargetIsAlignedAsItSnaps) {
  const char * const first = "height:200px";
  EXPECT_EQ(marked("height:50px", 140, first), "2333");
  EXPECT_EQ(marked("height:50px;scroll-snap-align:start", 140, first), "2333");
  EXPECT_EQ(marked("height:50px;scroll-snap-align:center", 140, first), "1233");
  EXPECT_EQ(marked("height:50px;scroll-snap-align:center", 110, first), "2333");
  EXPECT_EQ(marked("height:50px;scroll-snap-align:end", 110, first), "1233");
  EXPECT_EQ(marked("height:50px;scroll-snap-align:center end", 140, first), "1233") << "the block axis's keyword is first";
  EXPECT_EQ(marked("height:50px;scroll-snap-align:start center", 140, first), "2333");
}

// CSSOM View determines the scroll-into-view position from the target's bounding box, which its transforms move.
TEST(ScrollState, ATargetIsWhereItsTransformsPutIt) {
  EXPECT_EQ(marked("", 40), "2333");
  EXPECT_EQ(marked("transform:translateY(-60px)", 40), "1233");
  EXPECT_EQ(marked("translate:0 -60px", 40), "1233");
  EXPECT_EQ(marked("transform:translateY(60px)", 110), "2333");
}

// The scroll container's "current scroll target", which the caller sets when a marker is activated, chooses the active
// marker whatever the scroll position: that target's, or else the last one before it in tree order.
TEST(ScrollState, TheCurrentScrollTargetIsActive) {
  struct Activated : ScrolledTo {
    const void * target = nullptr;
    static bool current(void * user, const void * container, int, const void ** target, int * pseudo, uint32_t *) {
      const Activated * a = static_cast<Activated *>(static_cast<ScrolledTo *>(user));
      if (container != a->node || !a->target) {
        return false;
      }
      *target = a->target;
      *pseudo = GLAY_PSEUDO_NONE;
      return true;
    }
  } at;
  at.source.current_target = &Activated::current;
  Stated host;
  Page p("<div class=s id=s><div class=i id=a></div><div class=i id=b></div><div id=t></div><div class=i id=c></div><div class=i id=d></div></div>"
         "<div id=o></div>",
      ".s{overflow:auto;width:100px;height:100px;scroll-marker-group:after} .i,#t{height:100px}"
      " .i::scroll-marker{content:'m';z-index:1} .i::scroll-marker:target-current{z-index:2} .i::scroll-marker:target-after{z-index:3}",
      false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  at.node = p.el("#s");
  const auto states = [&]() {
    lay(cx, &at);
    return z(p, "#a", "::scroll-marker") + z(p, "#b", "::scroll-marker") + z(p, "#c", "::scroll-marker") + z(p, "#d", "::scroll-marker");
  };
  EXPECT_EQ(states(), "2333");
  at.target = p.el("#c");
  EXPECT_EQ(states(), "1123");
  at.target = p.el("#t"); // no marker's: the one before it
  EXPECT_EQ(states(), "1233");
  at.target = p.el("#o"); // after them all
  EXPECT_EQ(states(), "1112");
  at.target = nullptr;
  EXPECT_EQ(states(), "2333");
}

// Of columns, the current scroll target says which.
TEST(ScrollState, TheCurrentScrollTargetMayBeAColumn) {
  struct Activated : ScrolledTo {
    static bool current(void * user, const void * container, int, const void ** target, int * pseudo, uint32_t * column) {
      const Activated * a = static_cast<Activated *>(static_cast<ScrolledTo *>(user));
      *target = container;
      *pseudo = GLAY_PSEUDO_COLUMN;
      *column = 1;
      return container == a->node;
    }
  } at;
  at.source.current_target = &Activated::current;
  Stated host;
  Page p("<div class=s id=s>a<br>a<br>b<br>b<br>c<br>c</div>",
      "body{font:10px/10px Ahem} .s{overflow:hidden;width:100px;height:20px;columns:1;column-gap:0;column-fill:auto;"
      "scroll-marker-group:after} .s::column::scroll-marker{content:'m';z-index:1} .s::column::scroll-marker:target-current{z-index:2}",
      false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  at.node = p.el("#s");
  GLAY_LayoutResult * r = nullptr;
  lay(cx, &at, &r);
  ASSERT_NE(r, nullptr);
  EXPECT_EQ(column_states(r), "121");
  glay_layout_result_unref(r);
}

// A column is brought into view as the `scroll-snap-align` of its `::column` has it (CSS Multi-column 2).
TEST(ScrollState, AColumnIsAlignedAsItsPseudoElementSnaps) {
  std::string got[2];
  for (int end = 0; end < 2; end++) {
    Stated host;
    Page p("<div class=s id=s>a<br>a<br>b<br>b<br>c<br>c<br>d<br>d<br>e<br>e</div>",
        std::string("body{font:10px/10px Ahem} .s{overflow:hidden;width:100px;height:20px;columns:2;column-gap:0;column-fill:auto;"
        "scroll-marker-group:after} .s::column::scroll-marker{content:'m';z-index:1} .s::column::scroll-marker:target-current{z-index:2}") +
        (end ? " .s::column{scroll-snap-align:none end}" : ""), false, false, nullptr, &host.options);
    host.page = &p;
    Context cx(p);
    ScrolledTo at;
    at.node = p.el("#s");
    at.inline_px = 60;
    GLAY_LayoutResult * r = nullptr;
    lay(cx, &at, &r);
    ASSERT_NE(r, nullptr);
    got[end] = column_states(r);
    glay_layout_result_unref(r);
  }
  EXPECT_EQ(got[0], "12111");
  EXPECT_EQ(got[1], "11211");
}

// A marker whose `content` only :target-current gives has no box, so it is in no group and is never the current one: so
// Chromium has it too.
TEST(ScrollState, ContentOfTheCurrentStateAloneMakesNoMarker) {
  Stated host;
  Page p("<div class=s id=s><div class=i id=a></div><div class=i id=b></div></div>",
      ".s{overflow:auto;width:100px;height:100px;scroll-marker-group:after} .i{height:100px} #b::scroll-marker{content:'m'}"
      " #a::scroll-marker:target-current{content:'x'}",
      false, false, nullptr, &host.options);
  host.page = &p;
  Context cx(p);
  lay(cx);
  EXPECT_EQ(boxes(cx, p, {"s", "a", "b"}), "s(a b) s::group(b::marker)");
}
