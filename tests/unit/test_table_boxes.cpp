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

// The boxes of tables: what CSS Tables 3's fix-up makes of parts out of place, spans, what is generated and what is
// replaced, and the list and slots a table's layout reads. Layout refuses tables still, so boxes are what is compared.

#include "../test_helpers.h"

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/table_internal.h"
}

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

const std::pair<char, const char *> kDisplay[] = {{'B', "block"}, {'I', "inline"}, {'J', "inline-block"}, {'T', "table"},
    {'U', "inline-table"}, {'G', "table-row-group"}, {'H', "table-header-group"}, {'F', "table-footer-group"}, {'R', "table-row"},
    {'D', "table-cell"}, {'P', "table-column-group"}, {'C', "table-column"}, {'Q', "table-caption"},
    {'A', "block;position:absolute"}, {'L', "block;float:left"}, {'N', "contents"}, {'Z', "none"}};

// The tree written in `s` from `at` on, as HTML; the elements' ids are `prefix` and their numbers.
std::string html(const std::string & s, size_t & at, const std::string & prefix) {
  std::string out;
  while (at < s.size() && s[at] != ']') {
    if (s[at] == '\'') {
      for (at++; s[at] != '\''; at++) {
        out += s[at] == '_' ? ' ' : s[at] == '/' ? '\n' : s[at];
      }
      at++;
      continue;
    }
    const char code = s[at++];
    std::string id, display;
    for (const auto & d : kDisplay) {
      if (d.first == std::toupper(code)) {
        display = d.second;
      }
    }
    EXPECT_NE(display, "") << code << " in " << s;
    while (at < s.size() && std::isdigit(static_cast<unsigned char>(s[at]))) {
      id += s[at++];
    }
    out += "<x-y" + (id.empty() ? "" : " id=" + prefix + id) + " style='display:" + display;
    if (at < s.size() && s[at] == '!') {
      out += ";white-space:pre";
      at++;
    }
    out += "'>";
    if (at < s.size() && s[at] == '[') {
      out += html(s, ++at, prefix);
      EXPECT_EQ(s[at], ']') << s;
      at++;
    }
    out += "</x-y>";
  }
  return out;
}

char letter(const GLAY_Box * b, const GLAY_ContextView & v) {
  switch (glay__box_table(b)->part) {
  case GLAY_TABLE_BOX_WRAPPER: return std::strcmp(glay_box_mode(b)->name, "inline-table") == 0 ? 'U' : 'T';
  case GLAY_TABLE_BOX_GRID: return '?'; // it is not written: what it holds is in the wrapper's place
  case GLAY_TABLE_BOX_ROW_GROUP: return 'G';
  case GLAY_TABLE_BOX_HEADER_GROUP: return 'H';
  case GLAY_TABLE_BOX_FOOTER_GROUP: return 'F';
  case GLAY_TABLE_BOX_ROW: return 'R';
  case GLAY_TABLE_BOX_CELL: return 'D';
  case GLAY_TABLE_BOX_COLUMN_GROUP: return 'P';
  case GLAY_TABLE_BOX_COLUMN: return 'C';
  case GLAY_TABLE_BOX_CAPTION: return 'Q';
  case GLAY_TABLE_BOX_NONE: break;
  }
  return glay_box_mode(b) == v.inline_mode ? 'I' : std::strncmp(glay_box_mode(b)->name, "inline", 6) == 0 ? 'J' : 'B';
}

// The children of a box: text in quotes, one run after another joined, and a letter for a box, in lower case for one of no
// element, with its element's id, its pseudo-element's name, and its spans where they are not 1. The modes of an anonymous
// box and the element's are told apart, and a table's two boxes are looked at here.
std::string kids(const GLAY_Box * parent, const GLAY_ContextView & v) {
  std::string out;
  for (const GLAY_Box * b = glay_box_first_child(parent); b; b = glay_box_next_sibling(b)) {
    size_t len = 0;
    if (glay_box_mode(b) == v.text_mode) {
      const char * s = glay_box_text(b, &len);
      std::string t = "'";
      for (size_t i = 0; i < len; i++) {
        t += s[i] == ' ' ? '_' : s[i] == '\n' ? '/' : s[i];
      }
      if (!len) {
        continue;
      }
      if (!out.empty() && out.back() == '\'') {
        out.pop_back();
        t.erase(0, 1);
      }
      out += t + "'";
      continue;
    }
    if (glay_box_mode(b) == v.break_mode) {
      out += "|";
      continue;
    }
    const GLAY_BoxTable * t = glay__box_table(b);
    if (t->part == GLAY_TABLE_BOX_GRID) {
      EXPECT_EQ(b, glay_box_first_child(parent));
      EXPECT_EQ(glay_box_node(b), glay_box_node(parent));
      EXPECT_EQ(glay_box_style(b), glay_box_style(parent));
      EXPECT_EQ(glay_box_anonymous(b), glay_box_anonymous(parent));
      EXPECT_EQ(glay__box_table(parent)->part, GLAY_TABLE_BOX_WRAPPER);
      out += kids(b, v);
      continue;
    }
    if (t->part != GLAY_TABLE_BOX_NONE && glay_box_anonymous(b)) {
      EXPECT_EQ(glay_box_node(b), nullptr);
      EXPECT_EQ(glay_box_style(b), glay_box_style(parent)); // the style it is made with, and after an edit too
    }
    char c = letter(b, v);
    const char * id = nullptr;
    size_t id_len = 0;
    const GMARK_Tree_Node * n = static_cast<const GMARK_Tree_Node *>(glay_box_node(b));
    const bool pseudo = glay_box_pseudo(b) != GLAY_PSEUDO_NONE;
    if (n && !pseudo) {
      GMARK_Tree_Attribute at{};
      if (gmark_tree_element_get_attribute(n, nullptr, "id", &at)) {
        id = at.value;
        id_len = at.value_length;
      }
      if (gmark_tree_element_get_attribute(n, nullptr, "src", nullptr)) {
        c = 'M'; // the test's image
      }
    }
    out += id || pseudo ? c : static_cast<char>(std::tolower(c));
    if (id) {
      const std::string name(id, id_len);
      out += name.substr(name.find('-') == std::string::npos ? 0 : name.find('-') + 1);
    }
    if (pseudo) {
      size_t pl = 0;
      const char * p = glay__pseudo_selector(glay_box_pseudo(b), &pl);
      out += std::string(p, pl);
    }
    if (t->part == GLAY_TABLE_BOX_CELL && (t->columns != 1 || t->rows != 1)) {
      out += "(" + std::to_string(t->columns) + "," + std::to_string(t->rows) + ")";
    }
    else if ((t->part == GLAY_TABLE_BOX_COLUMN || t->part == GLAY_TABLE_BOX_COLUMN_GROUP) && t->columns != 1) {
      out += "(" + std::to_string(t->columns) + ")";
    }
    std::string in = kids(b, v);
    if (const char * own = glay_box_text(b, &len); own && len) {
      in = "'" + std::string(own, len) + "'" + in; // the text of generated content that is its box's own
      if (size_t join = in.find("''"); join != std::string::npos) {
        in.erase(join, 2);
      }
    }
    out += in.empty() ? "" : "[" + in + "]";
  }
  return out;
}

const GLAY_Box * find(const GLAY_Box * b, const void * node) {
  if (glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
    return b;
  }
  for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
    if (const GLAY_Box * f = find(k, node)) {
      return f;
    }
  }
  return nullptr;
}

// Whether a refusal is of what a table is not laid out with yet, which is no matter here.
bool of_table(const std::string & said) {
  for (const char * f : {"visibility: collapse of a row or a column", "layout of the caption of a table",
           "layout of an absolutely positioned table"}) {
    if (said.rfind(f, 0) == 0) {
      return true;
    }
  }
  return false;
}

// The boxes of a page, those of tables too. A layout is asked for, which makes them, and may refuse what it cannot place.
struct Boxes {
  Context context;
  GLAY_ContextView view{};
  GLAY_Result result = GLAY_OK;
  std::string said;
  explicit Boxes(const Page & page) : context(page, false) {
    again();
  }
  void again() {
    context.refused = {};
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const GLAY_Environment env = viewport();
    result = glay_context_layout(context.c, &env, &res, &e);
    said = e.field ? e.field : "";
    glay_layout_result_unref(res);
    glay__context_view(context.c, &view);
    EXPECT_NE(view.boxes, nullptr) << said << ": " << (e.message ? e.message : "");
  }
  const GLAY_Box * root() const {
    return view.boxes ? glay_box_tree_root(view.boxes) : nullptr;
  }
  const GLAY_Box * of(const void * node) const {
    return root() ? find(root(), node) : nullptr;
  }
  std::string in(const void * node) const {
    const GLAY_Box * b = of(node);
    return b ? kids(b, view) : "no box";
  }
  // Whether the page has a table: its layout ended at one, or went on past what it could not place of it.
  bool table() const {
    const std::vector<std::string> & f = context.refused.features;
    return of_table(said) || std::any_of(f.begin(), f.end(), of_table);
  }
};

// What is in `<div id=r>` of a page.
std::string boxes(const std::string & body, const std::string & sheet = "") {
  Page page("<div id=r>" + body + "</div>", sheet + "#r{display:block}");
  Boxes b(page);
  EXPECT_TRUE(b.result == GLAY_OK || of_table(b.said)) << b.said;
  for (const std::string & f : b.context.refused.features) {
    EXPECT_TRUE(of_table(f)) << f;
  }
  return b.in(page.el("#r"));
}

const char * const kParts =
    ".t{display:table}.u{display:inline-table}.g{display:table-row-group}.h{display:table-header-group}"
    ".f{display:table-footer-group}.r{display:table-row}.d{display:table-cell}.p{display:table-column-group}"
    ".c{display:table-column}.q{display:table-caption}.b{display:block}.n{display:contents}.a{position:absolute}";

struct Case {
  const char * body;
  const char * want;
  const char * sheet = "";
};

void check(const std::vector<Case> & cases) {
  for (const Case & k : cases) {
    EXPECT_EQ(boxes(k.body, std::string(kParts) + k.sheet), k.want) << k.body << "  " << k.sheet;
  }
}

} // namespace

// A tree with parts out of place has the boxes of the tree the fix-up makes of it, which both browsers were asked about
// (GLAY_TABLE_TREES names another file of such trees).
TEST(TableBoxes, FixUpOfManyTrees) {
  const char * other = std::getenv("GLAY_TABLE_TREES");
  std::ifstream file(other ? other : "tests/data/tables/fixup.txt");
  ASSERT_TRUE(file.good());
  std::vector<std::pair<std::string, std::string>> trees;
  for (std::string line; std::getline(file, line);) {
    if (!line.empty() && line[0] != '#') {
      trees.emplace_back(line.substr(0, line.find('\t')), line.substr(line.find('\t') + 1));
    }
  }
  ASSERT_GE(trees.size(), 600u);
  size_t bad = 0;
  for (size_t from = 0; from < trees.size(); from += 100) {
    std::string bodies[2];
    const size_t to = std::min(trees.size(), from + 100);
    for (size_t i = from; i < to; i++) {
      for (int side = 0; side < 2; side++) {
        size_t at = 0;
        const std::string n = std::to_string(i);
        bodies[side] += "<div id=t" + n + ">" + html(side ? trees[i].second : trees[i].first, at, "t" + n + "-") + "</div>";
      }
    }
    Page a(bodies[0]), b(bodies[1]);
    Boxes got(a), want(b);
    for (size_t i = from; i < to; i++) {
      const std::string id = "#t" + std::to_string(i), g = got.in(a.el(id.c_str())), w = want.in(b.el(id.c_str()));
      if (g != w && ++bad <= 10) {
        ADD_FAILURE() << trees[i].first << "\n fixed: " << trees[i].second << "\n got:   " << g << "\n want:  " << w;
      }
    }
  }
  EXPECT_EQ(bad, 0u) << "of " << trees.size();
}

// CSS Tables 3, "Fixup", rule by rule, each with its boxes written out.
TEST(TableBoxes, MissingWrappers) {
  check({
      // A whole table needs nothing, and white space between its parts makes no box.
      {"<div id=A class=t> <div id=Q class=q>x</div> <div id=H class=h> <div id=R class=r> <div id=D class=d>y</div> </div> </div> </div>",
          "TA[HH[RR[DD['y']]]QQ['x']]"},
      // Children of a table that are not proper: one anonymous row round each run, a cell in it.
      {"<div class=t id=A>x<span id=S>y</span><div id=B>z</div></div>", "TA[r[d[b['x'IS['y']]BB['z']]]]"},
      {"<div class=t id=A>x<div class=r id=R></div>y</div>", "TA[r[d['x']]RRr[d['y']]]"},
      {"<div class=t id=A><div class=d id=D>x</div>y<div class=d id=E></div></div>", "TA[r[DD['x']d['y']DE]]"},
      {"<div class=g id=G>x<div class=d id=D></div><div class=r id=R></div></div>", "t[GG[r[d['x']DD]RR]]"},
      {"<div class=r id=R>x<div class=d id=D></div>y <div class=d id=E></div></div>", "t[RR[d['x']DDd['y_']DE]]"},
      // Parts in a cell of their own when they may not be where they are.
      {"<div class=r id=R><div class=r id=S></div> <div class=g id=G></div></div>", "t[RR[d[t[RSGG]]]]"},
      {"<div class=g id=G><div class=q id=Q></div></div>", "t[GG[r[d[t[QQ]]]]]"},
      // Misparented parts: a table round each run, a row round each run of cells in it.
      {"<div class=d id=D></div> <div class=d id=E></div><div class=r id=R></div><div class=d id=F></div>", "t[r[DDDE]RRr[DF]]"},
      {"x<div class=d id=D></div>y", "b['x']t[r[DD]]b['y']"},
      {"<div class=d id=D></div><div class=b id=B></div><div class=q id=Q></div>", "t[r[DD]]BBt[QQ]"},
      // An inline box gets an inline-table.
      {"<span id=S>x <span class=d id=D>y</span> <span class=r id=R></span> z</span>", "IS['x_'u[r[DD['y']]RR]'_z']"},
      // The last white space is dropped in a part, and kept beside what is none.
      {"<div class=r id=R> x </div>", "t[RR[d['_x_']]]"},
      {"<div class=r id=R> </div>", "t[RR]"},
      {"<div class=r id=R>\xC2\xA0</div>", "t[RR[d['\xC2\xA0']]]"},
      {"<div class=r id=R> </div>", "t[RR]", ".r{white-space:pre}"},
      // `display: contents` is looked through, both ways.
      {"<div class=r id=R><div class=n>x<div class=d id=D></div></div>y</div>", "t[RR[d['x']DDd['y']]]"},
      {"<div class=d id=D></div><div class=n> <div class=d id=E></div> </div><div class=d id=F></div>", "t[r[DDDEDF]]"},
      {"<div class=r id=R>x<div class=n><div class=b id=B></div></div></div>", "t[RR[d[b['x']BB]]]"},
      // A box out of flow is no part, whatever its display was.
      {"<div class=r id=R><div class='d a' id=D></div></div>", "t[RR[d[BD]]]"},
      {"<div class=r id=R><div class=d id=D style='float:left'></div></div>", "t[RR[d[BD]]]"},
  });
}

TEST(TableBoxes, ColumnsAndGroups) {
  check({
      // A column group holds columns alone, and a column nothing.
      {"<div class=t id=A><div class=p id=P>x<div class=c id=C>y<div class=d id=D></div></div> <div class=d id=E></div><div class=n>z<div class=c id=K></div></div></div></div>",
          "TA[PP[CCCK]]"},
      {"<div class=p id=P></div>x", "t[PP[C::after]]b['x']", ".p::before{content:'z'}.p::after{content:'z';display:table-column}"},
      {"<div class=c id=C></div>x", "t[CC]b['x']", ".c::before{content:'z'}"},
      // The first header group and the first footer group of a table are its header and footer; the others are row groups.
      {"<div class=t id=A><div class=f id=F></div><div class=h id=H></div><div class=h id=I></div><div class=f id=K></div></div>", "TA[FFHHGIGK]"},
      {"<div class=h id=H></div><div class=h id=I></div>x<div class=h id=K></div>", "t[HHGI]b['x']t[HK]"},
      // Captions follow the grid, in their own order, and end no anonymous row's table.
      {"<div class=t id=A><div class=q id=Q></div><div class=r id=R></div><div class=q id=S></div></div>", "TA[RRQQQS]"},
  });
}

TEST(TableBoxes, Spans) {
  check({
      {"<table id=A><colgroup id=P span=2></colgroup><colgroup id=O><col id=C span=3></colgroup><tr id=R><td id=D colspan=2 rowspan=0><th id=E rowspan=4></table>",
          "TA[PP(2)PO[CC(3)]g[RR[DD(2,0)DE(1,4)]]]"},
      // HTML's limits.
      {"<table id=A><tr id=R><td id=D colspan=0 rowspan=70000><td id=E colspan=2000></table>", "TA[g[RR[DD(1,65534)DE(1000,1)]]]"},
      // They count where the box is what the element is: either span on either column box.
      {"<table id=A><colgroup class=n><col id=C span=2 class=p></colgroup><colgroup id=P span=3 class=c></table>", "TA[PC(2)CP(3)]"},
      {"<div class=d id=D colspan=3></div>", "t[r[DD]]"},
      {"<table id=A><tr id=R><td id=D class=q colspan=3></table>", "TA[g[RR[d[t[QD]]]]]"},
      {"<table id=A><colgroup id=P span=3 class=d></table>", "TA[r[DP]]"},
  });
}

// Generated content: a pseudo-element with a table's display takes its place as a child does, and its content is in an
// anonymous cell (one image as its content replaces it: the corpus's table-pseudo-image).
TEST(TableBoxes, PseudoElements) {
  check({
      {"<div class=r id=R>y</div>", "t[RR[D::before['x']d['y']]]", ".r::before{content:'x';display:table-cell}"},
      {"<div class=r id=R>y</div>", "t[RR[d[I::before['x']'y']]]", ".r::before{content:'x'}"},
      {"<div class=b id=B>y</div>", "BB[T::before[r[d['x']]]b['y']]", ".b::before{content:'x';display:table}"},
      {"<div class=b id=B>y</div>", "BB[b['y']t[R::after[d['x']]]]", ".b::after{content:'x';display:table-row}"},
      {"<div class=b id=B>y</div>", "BB[b['y']t[G::after[r[d['x']]]]]", ".b::after{content:'x';display:table-row-group}"},
      {"<span id=S>y</span>", "IS[U::before[r[d['x']]]'y']", "span::before{content:'x';display:inline-table}"},
      // The element's clearfix, and what an empty string and a space make.
      {"<div class=b id=B></div>", "BB[T::after]", ".b::after{content:'';display:table}"},
      {"<div class=b id=B></div>", "BB[T::after[r[d['_']]]]", ".b::after{content:' ';display:table}"},
      {"<div class=r id=R></div>", "t[RR]", ".r::before{content:'';display:contents}"},
      {"<div class=r id=R></div>", "t[RR[d['_']]]", ".r::before{content:' ';display:contents}"},
      {"<div class=r id=R><div class=d id=D></div></div>", "t[RR[DDd['x']]]", ".r::after{content:'x';display:contents}"},
      {"<div class=b id=B></div>", "BB[t[C::before]]", ".b::before{content:'x';display:table-column}"},
      {"<div class=t id=A></div>", "TA[Q::before['x']]", ".t::before{content:'x';display:table-caption}"},
  });
}

// Where the two ways of keeping white space for what follows it meet, in a legacy box, whose children are not blockified: a
// part among its children is an item in an anonymous table. White space alone beside a part or a table is gone, preserved or
// not, and what begins a sequence of text is of that text's item, past a comment. Both browsers were asked about each; where
// they disagree the text is an item of its own after the table, as Firefox and CSS Flexbox 1, 4 have it.
TEST(TableBoxes, PartsAmongTheItemsOfALegacyBox) {
  const char * const cases[][2] = {
      {"<x-y class=d id=A>a</x-y>  <x-y class=d id=B>b</x-y>", "t[r[DA['a']DB['b']]]"},
      {"<x-y class=d id=A>a</x-y>  <x-y class=d id=B>b</x-y>x", "t[r[DA['a']DB['b']]]b['x']"},
      {"<x-y class=d id=A>a</x-y>  <!-- -->  <x-y class=d id=B>b</x-y>x", "t[r[DA['a']DB['b']]]b['x']"},
      {"<x-y class=d id=A>a</x-y>  x", "t[r[DA['a']]]b['__x']"},
      {"<x-y class=d id=A>a</x-y>  <!-- -->x", "t[r[DA['a']]]b['__x']"},
      {"  <!-- --><x-y class=d id=A>a</x-y>x", "t[r[DA['a']]]b['x']"},
      {"  <!-- -->x  <x-y class=d id=A>a</x-y>  ", "b['__x__']t[r[DA['a']]]"},
      {"<x-y class=d id=A>a</x-y>  <x-y class=b id=C>c</x-y>x", "t[r[DA['a']]]BC['c']b['x']"},
      {"<x-y class=d id=A>a</x-y>  <x-y class='n p'></x-y>x", "t[r[DA['a']D::before['p']]]b['x']"},
      {"<x-y class=n><x-y class=d id=A>a</x-y>  </x-y><x-y class='n p'></x-y>  <!-- -->x",
          "t[r[DA['a']D::before['p']]]b['__x']"},
      {"<x-y class=t id=T><x-y class=d id=A>a</x-y></x-y>  <!-- -->x", "TT[r[DA['a']]]b['__x']"},
      {"  <x-y class=t id=T>  <x-y class=d id=A>a</x-y>  <!-- --><x-y class=d id=B>b</x-y>  </x-y>  ",
          "TT[r[DA['a']DB['b']]]"},
      // A table in an inline box is held by the item its run makes, between the blocks of what is before and after it.
      {"<x-y id=I>x<x-y class=t id=T></x-y>y</x-y>", "b[b[II['x']]TTb[II['y']]]"},
      {"<x-y id=I>x  <x-y class=t id=T></x-y>  y</x-y>z", "b[b[II['x__']]TTb[II['__y']'z']]"},
      {"<x-y id=I>x<x-y class=t id=T></x-y>y</x-y><x-y class=d id=A>a</x-y>", "b[b[II['x']]TTb[II['y']]]t[r[DA['a']]]"},
      {"<x-y id=I>x<x-y class=t id=T></x-y>y</x-y><x-y class=b id=C>c</x-y>", "b[b[II['x']]TTb[II['y']]]BC['c']"},
      // Parts there are in an inline-table, and the white space between two of them is gone.
      {"<x-y id=I>x  <x-y class=d id=A>a</x-y>  <x-y class=d id=B>b</x-y>  y</x-y>",
          "b[II['x__'u[r[DA['a']DB['b']]]'__y']]"},
      {"<x-y id=I>x<x-y class=t id=T></x-y>  <x-y class=d id=A>a</x-y>  y</x-y>",
          "b[b[II['x']]TTb[II['__'u[r[DA['a']]]'__y']]]"},
  };
  const std::string sheet = std::string(kParts) + ".p::before{content:'p';display:table-cell}#r>div{white-space:pre}";
  for (const auto & k : cases) {
    EXPECT_EQ(boxes("<div id=X>" + std::string(k[0]) + "</div>", sheet + "#X{display:-webkit-box}"),
        "BX[" + std::string(k[1]) + "]")
        << k[0];
  }
  // White space that collapses makes no box where it begins an item, and none between parts.
  EXPECT_EQ(boxes("<div id=X><x-y class=d id=A>a</x-y>  <x-y class=d id=B>b</x-y>  <!-- -->x</div>",
                std::string(kParts) + "#X{display:-webkit-box}"),
      "BX[t[r[DA['a']DB['b']]]b['x']]");
  // The same in a flex container, whose child that is a table is an item.
  EXPECT_EQ(boxes("<div id=X>  <x-y class=t id=T>  <x-y class=d id=A>a</x-y>  </x-y>  <!-- -->x</div>", sheet + "#X{display:flex}"),
      "BX[TT[r[DA['a']]]b['__x']]");
}

TEST(TableBoxes, FirstLetters) {
  check({
      // A cell and a caption are block containers; a table and what is around its anonymous boxes are not.
      {"<div class=d id=D>xy</div>", "t[r[DD[I::first-letter['x']'y']]]", ".d::first-letter{color:red}"},
      {"<div class=t id=A>xy</div>", "TA[r[d['xy']]]", ".t::first-letter{color:red}"},
      {"<div class=b id=B><div class=d id=D>xy</div>z</div>", "BB[t[r[DD['xy']]]b['z']]", ".b::first-letter{color:red}"},
      {"<div class=b id=B><div class=t id=A>xy</div>z</div>", "BB[TA[r[d['xy']]]b['z']]", ".b::first-letter{color:red}"},
  });
}

static const char * const kBare = "input{appearance:none}";

TEST(TableBoxes, WhatHasNoTableBox) {
  check({
      // A break is a break. A button is a block or an inline-block.
      {"x<br id=N class=r>y", "'x'|'y'"},
      {"<button id=K class=r>x</button>", "JK['x']"},
      {"<button id=K class=t>x</button>", "BK['x']"},
      {"<button id=K class=u>x</button>", "JK['x']", "button{appearance:none}"},
      {"<button id=K class=r>x</button>", "BK['x']", "button{appearance:none}"},
      {"<input id=K class=d><textarea id=L class=g></textarea><select id=M class=c></select>", "BKBLBM"},
      // A checkbox and a radio button are ordinary elements without their native appearance, whatever the display.
      {"<div class=r id=R><input type=checkbox id=K class=d>x</div>", "t[RR[DKd['x']]]", kBare},
      {"x<input type=RADIO id=K class=r>y", "b['x']t[RK]b['y']", kBare},
      {"<input type=checkbox id=K class=g><input type=radio id=L class=c>", "t[GKCL]", kBare},
      {"<input type=radio id=K class=t><input type=checkbox id=L class=u>", "TKb[UL]", kBare},
      {"<input type=radio id=K class=d>", "JK"},
      {"<input type=checkbox id=K class=t>", "BK"},
      // An image button without its image, too; HTML's rule leaves it out.
      {"<div class=r id=R><input type=image id=K class=d></div>", "t[RR[DK]]"},
      {"<div class=r id=R><input type=text id=K class=d></div>", "t[RR[d[BK]]]", kBare},
      {"<div class=r id=R><br></div>", "t[RR[d[|]]]"},
      // Items are blockified: a table is a table there, and its part none. In a legacy box a part is wrapped.
      {"<div id=X><div class=d id=D>x</div><div class=u id=U></div></div>", "BX[BD['x']TU]", "#X{display:flex}"},
      {"<div id=X></div>", "BX[B::before['x']]", "#X{display:grid}#X::before{content:'x';display:table-cell}"},
      {"<div id=X></div>", "BX[T::before[r[d['x']]]]", "#X{display:flex}#X::before{content:'x';display:inline-table}"},
      {"<div id=X><div class=d id=D>x</div></div>", "BX[t[r[DD['x']]]]", "#X{display:-webkit-box}"},
      {"<fieldset id=X><legend id=L class=r>x</legend></fieldset>", "BX[BL['x']]"},
      {"<fieldset id=X><legend id=L class=u></legend></fieldset>", "BX[TL]"},
      // Parts in a flex container's `display: contents` are items too.
      {"<div id=X><div class=n><div class=r id=R></div></div></div>", "BX[BR]", "#X{display:flex}"},
  });
}

// Inlinification has no effect on a part of a table, so markup leaves such a display as it is; a control and a fieldset are
// no parts, and in a ruby box or a run-in one, at any depth of inline boxes, they are inline-blocks (both pinned browsers in a
// ruby; Firefox makes a line of its own after a fieldset). Elsewhere they are blocks.
TEST(TableBoxes, ControlsWithTheDisplayOfAPartAreInlinified) {
  const char * const around[][2] = {
      {"<ruby id=Y>x@y</ruby>", "IY['x'J'y']"},
      {"<ruby id=Y><rb id=B>x@y</rb></ruby>", "IY[IB['x'J'y']]"},
      {"<ruby id=Y><rb id=B><span id=S>x@y</span></rb></ruby>", "IY[IB[IS['x'J'y']]]"},
      {"<ruby id=Y>b<rt id=T>x@y</rt></ruby>", "IY['b'IT['x'J'y']]"},
      {"<ruby id=Y>b<rtc id=C><rt id=T><span id=S>x@y</span></rt></rtc></ruby>", "IY['b'IC[IT[IS['x'J'y']]]]"},
      {"<ruby id=Y><x-y class=n>x@y</x-y></ruby>", "IY['x'J'y']"},
      {"<x-y id=Y style='display:block ruby'>x@y</x-y>", "BY['x'J'y']"},
      {"<x-y id=Y style='display:run-in'>x@y</x-y><x-y class=b id=B>z</x-y>", "BB[IY['x'J'y']'z']"},
      {"<x-y id=Y style='display:run-in'><span id=S>x@y</span></x-y><x-y class=b id=B>z</x-y>", "BB[IY[IS['x'J'y']]'z']"},
      {"<x-y id=Y class=b>x@y</x-y>", "BY[b['x']Bb['y']]"},
  };
  for (const char * element : {"input", "button", "select", "textarea", "fieldset"}) {
    for (const char * part : {"g", "h", "f", "r", "d", "p", "c", "q"}) {
      for (const auto & k : around) {
        std::string body = k[0], want = k[1];
        const std::string name = element, end = name == "input" ? "" : "</" + name + ">";
        body.replace(body.find('@'), 1, "<" + name + " id=K class=" + part + ">" + end);
        for (size_t at = 0; (at = want.find_first_of("JB", at)) != std::string::npos; at++) {
          if (want[at] == 'J' || want[at + 1] == 'b') {
            want.insert(at + 1, "K");
          }
        }
        EXPECT_EQ(boxes(body, std::string(kParts) + "input,button,select,textarea{appearance:none}rt{display:ruby-text}"), want) << body;
      }
    }
  }
}

// "The inner display type is always 'flow-root'" (HTML, "Form controls"): what is in one is in a box of its own.
TEST(TableBoxes, ControlsAreFlowRoots) {
  for (const char * element : {"input", "button", "select", "textarea"}) {
    const std::string name = element, open = "x<" + name + " id=K", end = std::string(name == "input" ? "" : "</" + name + ">") + "y";
    for (const char * display : {"inline", "inline-block", "ruby", "inline list-item", "ruby-text"}) {
      const std::string got = boxes(open + " style='appearance:none;display:" + display + "'>" + end);
      EXPECT_EQ(got.substr(0, 5), "'x'JK") << element << " " << display << " " << got;
    }
    EXPECT_EQ(boxes(open + " style='appearance:none;display:block'>" + end), "b['x']BKb['y']") << element;
  }
  // A checkbox and a radio button are ordinary elements (both pinned browsers).
  for (const char * type : {"checkbox", "radio"}) {
    const std::string open = std::string("x<input type=") + type + " id=K style='appearance:none;display:";
    EXPECT_EQ(boxes(open + "inline'>y"), "'x'IK'y'") << type;
    EXPECT_EQ(boxes("<ruby id=Y>" + open + "inline'>y</ruby>"), "IY['x'IK'y']") << type;
    EXPECT_EQ(boxes("<ruby id=Y>" + open + "block'>y</ruby>"), "IY['x'JK'y']") << type;
  }
  EXPECT_EQ(boxes("<ruby id=Y>x<select id=K style='appearance:none'><option id=O>o</select>y</ruby>"), "IY['x'JK[BO['o']]'y']");
}

// A marker group and scroll buttons go beside their scroll container: in a ruby box or a run-in one they are inlinified with
// it, whatever markup, which knows no box between, computes for them (Chromium).
TEST(TableBoxes, BoxesBesideAScrollContainerAreInlinified) {
  for (const char * display : {"block", "flow-root", "inline", "inline-block", "flex", "grid", "table"}) {
    const std::string sheet = std::string(kParts) + "#S{display:block;overflow:auto;height:10px;scroll-marker-group:after}" +
        "#S::scroll-marker-group,#S::scroll-button(down){display:" + display + "}#S::scroll-button(down){content:'v'}";
    for (const char * body : {"<ruby>x<x-y id=S></x-y>y</ruby>", "<ruby><rb><span>x<x-y id=S></x-y>y</span></rb></ruby>",
             "<ruby>b<rt>x<x-y id=S></x-y>y</rt></ruby>", "<x-y style='display:run-in'>x<x-y id=S></x-y>y</x-y><x-y class=b>z</x-y>"}) {
      Page page("<div id=r>" + std::string(body) + "</div>", sheet);
      Boxes b(page);
      EXPECT_TRUE(b.result == GLAY_OK || of_table(b.said)) << display << " " << body << ": " << b.said;
      const std::string got = b.in(page.el("#r"));
      EXPECT_NE(got.find("JS"), std::string::npos) << got;
      EXPECT_NE(got.find(std::string(display) == "table" ? "U::scroll-marker-group" : "J::scroll-marker-group"), std::string::npos)
          << display << " " << body << ": " << got;
    }
  }
}

// Such a box is beside its scroll container in a line too, and in none of its white space: the container is no `display:
// contents` element around it.
TEST(TableBoxes, ABoxBesideAScrollContainerIsNotInItsWhiteSpace) {
  for (const char * space : {"normal", "pre", "pre-wrap", "pre-line", "break-spaces"}) {
    for (const char * group : {"none", "before", "after"}) {
      for (const char * display : {"inline", "inline-block", "ruby-base", "ruby-text"}) {
        const std::string sheet = std::string("#S{display:inline-block;overflow:auto;height:10px;white-space:") + space +
            ";scroll-marker-group:" + group + "}#S::scroll-button(down){content:'v';display:" + display + "}";
        for (const char * body : {"<ruby>x<x-y id=S>a</x-y>y<rt>t</rt></ruby>", "<ruby><rb>x<x-y id=S>a</x-y>y</rb><rt>t</rt></ruby>",
                 "x<x-y id=S>a</x-y>y", "x<x-y style='display:contents;white-space:pre'><x-y id=S>a</x-y></x-y>y"}) {
          Page page(body, sheet, false, true);
          EXPECT_EQ(Boxes(page).result, GLAY_OK) << space << " " << group << " " << display << " " << body;
        }
      }
    }
  }
}

// A formula's boxes are inlinified through a `math` that is an inline box, which markup does not take it through (both
// pinned browsers).
TEST(TableBoxes, AFormulaInAnInlineMathInARuby) {
  for (const char * display : {"inline", "inline list-item", "run-in", "math"}) {
    for (const char * body : {"<ruby>x<math><mi>q</mi></math>y</ruby>", "<ruby><rb><span>x<math><mi>q</mi></math>y</span></rb></ruby>",
             "<x-y style='display:run-in'>x<math><mi>q</mi></math>y</x-y><x-y class=b>z</x-y>"}) {
      Page page(body, std::string(kParts) + "math{display:" + display + "}", false, true);
      EXPECT_EQ(Boxes(page).result, GLAY_OK) << display << " " << body;
    }
  }
}

// A `br` or `wbr` out of flow is a box and no break, a table's display too, which blockification leaves as it is.
TEST(TableBoxes, ABreakOutOfFlowIsABox) {
  for (const char * tag : {"br", "wbr"}) {
    for (const char * out : {"position:absolute", "position:fixed", "float:left"}) {
      for (const std::string around : {"<x-y class=b>", "<x-y class=n>", "<ruby>"}) {
        const std::string body = around + "x<" + tag + " id=K>y</" + around.substr(1, around.find_first_of(" >") - 1) + ">", sheet = std::string(kParts) + "#K{" + out + ";display:";
        const std::string block = boxes(body, sheet + "block}");
        EXPECT_NE(block.find("K"), std::string::npos) << body << ": " << block;
        for (const char * display : {"table", "inline-table", "table-cell", "table-row", "inline"}) {
          EXPECT_EQ(boxes(body, sheet + display + "}"), block) << body << " " << out << " " << display;
        }
      }
    }
  }
}

// What a run-in box and a ruby one hold is inlinified, through each inline box in them (CSS Display 3, 2.7 and 5; CSS Ruby 1, 2.2),
// and what is in another box there is as it is: in a details' ::details-content, a control or a fieldset, whatever their own
// display. The boxes that no element is for count, not the elements around: `P` is the block box asked about.
TEST(TableBoxes, WhatIsInlinifiedInARunInAndARuby) {
  const struct {
    const char * open;
    const char * close;
    char p; // B: a block box, J: an inline-block
    bool held; // by the box of `K`, where that is one, and not by one in it
    const char * sheet = "";
  } all[] = {
      {"<x-y id=K>", "</x-y>", 'J', true},
      {"<x-y id=K><x-y class=n>", "</x-y></x-y>", 'J', true},
      {"<slot id=K>", "</slot>", 'J', true},
      {"<object id=K>", "</object>", 'J', true},
      {"<ruby id=K>", "</ruby>", 'J', false},
      {"<details open id=K>x", "</details>", 'B', true},
      {"<details open id=K><summary id=S>s</summary>x", "</details>", 'B', true},
      {"<details open id=K>x", "</details>", 'J', false, "#K::details-content{display:inline}"},
      {"<details open id=K>x", "</details>", 'J', false, "#K::details-content{display:contents}"},
      {"<details open id=K><summary id=S class=i>", "</summary></details>", 'J', false},
      {"<fieldset id=K>", "</fieldset>", 'B', true},
      {"<fieldset id=K><legend id=L class=i>", "</legend></fieldset>", 'B', false},
      {"<fieldset id=K><legend id=L>l</legend><x-y>", "</x-y></fieldset>", 'B', true},
      {"<fieldset class=n>", "</fieldset>", 'J', true},
      {"<button id=K>", "</button>", 'B', true},
      {"<button id=K><x-y>", "</x-y></button>", 'B', true},
      {"<button class=n>", "</button>", 'J', true},
  };
  const std::string z = "<x-y class=b id=Z>z</x-y>";
  for (const auto & k : all) {
    const std::string body = std::string(k.open) + "<x-y class=b id=P>p</x-y>" + k.close, sheet = std::string(kParts) + "button{appearance:none}.i{display:inline}" + k.sheet;
    const std::string want = std::string(1, k.p) + "P['p']";
    for (const char * display : {"inline", "block", "inline-block", "run-in"}) {
      const std::string own = sheet + "#K{display:" + display + "}";
      const bool own_box = std::string(k.open).find("id=K") != std::string::npos;
      const bool block = std::string(display) == "block" || std::string(display) == "inline-block"; // it is an inline-block, and what is in it a block
      const std::string held = k.held && own_box && block ? "BP['p']" : want;
      if (!k.held && block) {
        continue; /* (the box between has a display of its own) */
      }
      for (const std::string & around : {"<x-y id=Y style='display:run-in'>x" + body + "</x-y>" + z, "<x-y id=Y style='display:run-in'><x-y id=I>x" + body + "</x-y></x-y>" + z,
               "<ruby id=Y>x" + body + "</ruby>" + z}) {
        const std::string got = boxes(around, own);
        EXPECT_NE(got.find(held), std::string::npos) << display << " " << around << ": " << got;
      }
      if (own_box && std::string(display) == "run-in") {
        const std::string got = boxes(body + z, own);
        EXPECT_NE(got.find(want), std::string::npos) << "itself " << body << ": " << got;
      }
    }
  }
  // A pseudo-element is a box like another, and has none in it.
  for (const char * display : {"block", "flow-root", "list-item"}) {
    const std::string sheet = std::string(kParts) + ".x::before,.x::after{content:'v';display:" + display + "}";
    const std::string got = boxes("<x-y class=x id=Y style='display:run-in'><x-y class=x id=I>x</x-y></x-y>" + z, sheet);
    size_t count = 0;
    for (size_t at = 0; (at = got.find("J::", at)) != std::string::npos; at++) {
      count++;
    }
    EXPECT_EQ(count, 4u) << display << ": " << got;
  }
}

// The legend of a fieldset is in no ruby box, though the fieldset's display names one.
TEST(TableBoxes, TheLegendOfABlockRubyFieldset) {
  EXPECT_EQ(boxes("<fieldset id=F style='display:block ruby'><legend id=L>l</legend>x</fieldset>"), "BF[BL['l']b['x']]");
}

// A replaced element's part is `inline` and a table's display its outer one (CSS Tables 3, "Table structure").
// An element of MathML that is a table or its part has the boxes of one, and a row in the cell of an `mtd` alone.
TEST(TableBoxes, ThoseOfAFormulaAreTheSame) {
  const struct {
    const char * body;
    const char * want;
  } cases[] = {
      {"<math id=M style='display:block'><mtable><mtr><mtd>x</mtd></mtr></mtable></math>", "BM[u[r[d[b]]]]"},
      {"<math style='display:block'><mtr><mtd>x</mtd></mtr></math>", "b[t[r[d[b]]]]"},
      {"<math style='display:block'><mrow style='display:table'><mi>x</mi></mrow></math>", "b[t[r[d[b['x']]]]]"},
      {"<math style='display:table-cell'><mi>x</mi></math>", "t[r[d[b['x']]]]"},
      {"<div class=t id=T><math><mi>x</mi></math></div>", "TT[r[d[j[b['x']]]]]"},
      {"<div class=r id=R>x<math display=block><mi>x</mi></math><div class=d id=D></div></div>", "t[RR[d[b['x']b[b['x']]]DD]]"},
      {"<div class=r id=R><math><mtable></mtable></math></div>", "t[RR[d[j[t]]]]"},
  };
  for (const auto & k : cases) {
    Page page(std::string("<div id=r>") + k.body + "</div>", std::string(kParts) + "#r{display:block}mtd{padding:0}", false, true);
    Boxes b(page);
    EXPECT_EQ(b.in(page.el("#r")), k.want) << k.body;
    EXPECT_EQ(b.result, GLAY_OK) << b.said;
    EXPECT_EQ(b.context.refused.features, std::vector<std::string>()) << k.body;
  }
}

TEST(TableBoxes, ReplacedElements) {
  static const void * image;
  for (const auto & [cls, want] : std::vector<std::pair<const char *, const char *>>{
           {"d", "'x'MI'y'"}, {"r", "'x'MI'y'"}, {"c", "'x'MI'y'"}, {"u", "'x'MI'y'"}, {"t", "b['x']MIb['y']"}}) {
    Page p("<div id=r>x<img src=x id=I class=" + std::string(cls) + ">y</div>", kParts);
    GLAY_StyledTree table = *p.t();
    image = p.el("#I");
    table.replaced = [](void *, GLAY_Node node, bool * is, GLAY_Replaced * out, GLAY_Error *) {
      *is = node == image;
      if (*is) {
        out->has_natural_width = out->has_natural_height = true;
        out->natural_width = out->natural_height = U(20);
      }
      return GLAY_OK;
    };
    p.tree = &table;
    Boxes b(p);
    EXPECT_EQ(b.result, GLAY_OK) << b.said; // no table is in the page
    EXPECT_EQ(b.in(p.el("#r")), want) << cls;
  }
}

// Containment, `overflow` and `content-visibility: hidden` do not reach a table's own boxes; a caption and a cell are
// block containers, but only the caption skips what it holds.
TEST(TableBoxes, SkippedContents) {
  check({
      {"<div class=t id=A><div class=r id=R><div class=d id=D>x</div></div></div>", "TA[RR[DD['x']]]", ".t,.r,.d{content-visibility:hidden}"},
      {"<div class=t id=A><div class=q id=Q>x</div></div>", "TA[QQ]", ".q{content-visibility:hidden}"},
      {"<div class=t id=A><div class=r id=R>x</div></div>", "TA[RR[d['x']]]", ".r{overflow:scroll;contain:strict;container-type:size}"},
  });
}

TEST(TableBoxes, TheRootElement) {
  Page page("x<div id=B></div>", "html{display:table}body{display:table-row}");
  Boxes b(page);
  EXPECT_EQ(b.result, GLAY_OK) << b.said;
  EXPECT_EQ(kids(b.root(), b.view), "t[r[d[b['x']BB]]]");
  EXPECT_NE(b.of(page.el("html")), nullptr);
}

// A context as an embedder makes it lays a cell out in the boxes made around it.
TEST(TableBoxes, AContextMakesThem) {
  Page page("<div id=r>x<div class=d>y</div></div>", kParts);
  Context context(page, false);
  GLAY_LayoutResult * res = nullptr;
  const GLAY_Environment env = viewport();
  EXPECT_EQ(glay_context_layout(context.c, &env, &res, nullptr), GLAY_OK);
  glay_layout_result_unref(res);
  EXPECT_EQ(context.refused.features, std::vector<std::string>());
  GLAY_ContextView v;
  glay__context_view(context.c, &v);
  EXPECT_EQ(kids(find(glay_box_tree_root(v.boxes), page.el("#r")), v), "b['x']t[r[d['y']]]");
}

// ---- the list of a table's boxes, and its slots ----

namespace {

const GLAY_Box * grid_of(const Boxes & b, const void * node) {
  const GLAY_Box * w = b.of(node);
  return w ? glay_box_first_child(w) : nullptr;
}

struct Listed {
  GLAY_TableBoxes t{};
  GLAY_TableGrid g{};
  GLAY_Error e{};
  GLAY_Result r;
  explicit Listed(const GLAY_Box * grid, uint64_t cells = 100000, uint64_t span = 65534, bool fixed = false) {
    const GLAY_Allocator * a = glay_allocator_default();
    r = glay__table_boxes(a, grid, cells, &t, &e);
    if (r == GLAY_OK) {
      r = glay__table_boxes_grid(a, &t, fixed, cells, span, &g, &e);
    }
  }
  Listed(const Listed &) = delete;
  Listed & operator=(const Listed &) = delete;
  ~Listed() {
    glay__table_boxes_free(glay_allocator_default(), &t);
    glay__table_grid_free(glay_allocator_default(), &g);
  }
};

} // namespace

TEST(TableBoxes, ListedInTheOrderTheyAreLaidOut) {
  Page page("<table id=A><tfoot id=F><tr id=1><td></tfoot><tr id=2><td rowspan=2><td></tr></tbody>"
            "<thead id=H><tr id=3><td colspan=2></thead><tbody id=E></tbody><colgroup id=P span=2></colgroup><colgroup id=O><col id=C><col id=K></colgroup></table>"
            "<div class=t id=B><div class=r id=4>x</div>y<div class=g id=G></div><div class=r id=5></div></div>",
      kParts);
  Boxes b(page);
  auto names = [](const GLAY_Box * const * list, size_t n) {
    std::string out;
    for (size_t i = 0; i < n; i++) {
      GMARK_Tree_Attribute at{};
      const void * node = list[i] ? glay_box_node(list[i]) : nullptr;
      out += node && gmark_tree_element_get_attribute(static_cast<const GMARK_Tree_Node *>(node), nullptr, "id", &at)
          ? std::string(at.value, at.value_length)
          : list[i] ? "-" : "0";
    }
    return out;
  };
  {
    Listed l(grid_of(b, page.el("#A")));
    ASSERT_EQ(l.r, GLAY_OK) << l.e.message;
    EXPECT_EQ(names(l.t.columns, l.t.column_count), "PCK");
    EXPECT_EQ(names(l.t.groups, l.t.group_count), "H-EF"); // the parser's own tbody, and one without rows
    EXPECT_EQ(names(l.t.rows, l.t.row_count), "321");
    EXPECT_EQ(std::vector<uint32_t>(l.t.group_of_row, l.t.group_of_row + 3), std::vector<uint32_t>({0, 1, 3}));
    EXPECT_EQ(l.t.cell_count, 4u);
    EXPECT_EQ(l.g.rows, 3u);
    EXPECT_EQ(l.g.columns, 2u); // no cell is in the column boxes' other two, which have no width
    EXPECT_EQ(l.g.areas[1].rows, 1u); // `rowspan` ends with the group
    EXPECT_TRUE(glay__table_cell_empty(l.t.cells[0]));
  }
  {
    Listed l(grid_of(b, page.el("#A")), 100000, 65534, true);
    ASSERT_EQ(l.r, GLAY_OK) << l.e.message;
    EXPECT_EQ(l.g.columns, 4u); // all count where the layout is fixed
  }
  {
    // Rows that are the table's own children: a run of them is a group of no box.
    Listed l(grid_of(b, page.el("#B")));
    ASSERT_EQ(l.r, GLAY_OK) << l.e.message;
    EXPECT_EQ(names(l.t.groups, l.t.group_count), "0G0");
    EXPECT_EQ(names(l.t.rows, l.t.row_count), "4-5");
    EXPECT_EQ(std::vector<uint32_t>(l.t.group_of_row, l.t.group_of_row + 3), std::vector<uint32_t>({0, 0, 2}));
    EXPECT_FALSE(glay__table_cell_empty(l.t.cells[0]));
  }
}

// What makes a cell empty: white space that collapsed away, and not that which is kept, nor a box of any kind.
TEST(TableBoxes, EmptyCells) {
  for (const auto & [cell, empty] : std::vector<std::pair<std::string, bool>>{{"<td id=D>", true}, {"<td id=D> \n ", true},
           {"<td id=D style='white-space:pre'> ", false}, {"<td id=D><b></b>", false}, {"<td id=D><i class=a></i>", true},
           {"<td id=D><i class=a></i> ", true}, {"<td id=D><b><i class=a></i></b>", false}, {"<td id=D><i style=float:left></i>", false},
           {"<td id=D>x", false}}) {
    Page page("<table>" + cell + "</table>", kParts);
    Boxes b(page);
    ASSERT_NE(b.of(page.el("#D")), nullptr);
    EXPECT_EQ(glay__table_cell_empty(b.of(page.el("#D"))), empty) << cell;
  }
}

// Spans as large as HTML has them, in many cells: the slots are runs, and what is over a limit fails by its name.
TEST(TableBoxes, HostileSpansAreBounded) {
  std::string body = "<table id=A>";
  for (int r = 0; r < 60; r++) {
    body += "<tr>";
    for (int d = 0; d < 20; d++) {
      body += "<td colspan=1000 rowspan=65534>";
    }
  }
  Page page(body + "</table>");
  Boxes b(page);
  const GLAY_Box * grid = grid_of(b, page.el("#A"));
  ASSERT_NE(grid, nullptr);
  {
    // Each row's cells begin past those that reach down from above: 1,200,000 columns, merged to one for each cell.
    Listed l(grid, 10000000);
    ASSERT_EQ(l.r, GLAY_OK);
    EXPECT_EQ(l.g.columns, 1200u);
    EXPECT_EQ(l.t.cell_count, 1200u);
  }
  EXPECT_EQ(Listed(grid).r, GLAY_ERR_LIMIT); // as many columns are over the limit of a hundred thousand
  {
    Listed l(grid, 1199);
    EXPECT_EQ(l.r, GLAY_ERR_LIMIT);
    EXPECT_STREQ(l.e.field, "max_table_cells");
  }
  {
    Listed l(grid, 10000000, 999);
    EXPECT_EQ(l.r, GLAY_ERR_LIMIT);
  }
}

// A deep nest of parts, each in the anonymous boxes of the one around it, is stopped by the depth limit.
TEST(TableBoxes, DepthIsBounded) {
  std::string body;
  for (int i = 0; i < 60; i++) {
    body += "<i class=r>";
  }
  Page page(body, kParts);
  for (uint64_t depth : {100, 1000}) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    GLAY_Limits limits = {};
    limits.max_depth = depth;
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const GLAY_Environment env = viewport();
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e) == GLAY_OK, depth == 1000);
    EXPECT_STREQ(e.field ? e.field : "", depth == 100 ? "max_depth" : "");
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

namespace {

// An allocator that fails its `fail_at`th allocation, and knows how many blocks are not freed.
struct Budget {
  long count = 0, fail_at = -1, live = 0;
  GLAY_Allocator a{};
  Budget() {
    a.ctx = this;
    a.malloc_fn = [](void * c, size_t n) { return static_cast<Budget *>(c)->given(std::malloc, n ? n : 1); };
    a.calloc_fn = [](void * c, size_t n, size_t size) {
      return static_cast<Budget *>(c)->given([](size_t all) { return std::calloc(1, all); }, n * size + 1);
    };
    a.realloc_fn = [](void * c, void * old, size_t n) {
      Budget * b = static_cast<Budget *>(c);
      b->live -= old != nullptr;
      void * p = b->given([old](size_t all) { return std::realloc(old, all); }, n ? n : 1);
      b->live += old && !p;
      return p;
    };
    a.free_fn = [](void * c, void * p) {
      static_cast<Budget *>(c)->live -= p != nullptr;
      std::free(p);
    };
  }
  template <typename F> void * given(F make, size_t n) {
    void * p = count++ == fail_at ? nullptr : make(n);
    live += p != nullptr;
    return p;
  }
};

} // namespace

// Every allocation of making a table's boxes and listing them, failed in its turn: the failure is said and nothing leaks.
TEST(TableBoxes, EveryAllocationMayFail) {
  Page page("<div id=r> <i class=d id=D>x</i> <i class=n> <i class=r>y<b>z</b><i class=q></i></i> </i><span><i class=g> <i class=c></i></i> w</span></div>",
      std::string(kParts) + ".d::before{content:'a';display:table-row}.r::after{content:' ';display:contents}");
  long made = 0;
  for (long at = 0;; at++) {
    Budget b;
    b.fail_at = at;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    o.allocator = &b.a;
    GLAY_Context * c = nullptr;
    GLAY_Result r = glay_context_create(&o, &c, nullptr);
    if (r == GLAY_OK) {
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Environment env = viewport();
      r = glay_context_layout(c, &env, &res, nullptr);
      glay_layout_result_unref(res);
      if (r == GLAY_OK) {
        GLAY_ContextView v;
        glay__context_view(c, &v);
        const GLAY_Box * in = find(glay_box_tree_root(v.boxes), page.el("#r"));
        const std::string all = kids(in, v);
        EXPECT_EQ(all, "t[r[DD[t[R::before[d['a']]]b['x']]]r[d[b['y'i['z']]t[q]b['_']]]]b[i[u[g[r[d[t[c]]]]]'_w']]");
        GLAY_TableBoxes t{};
        r = glay__table_boxes(&b.a, glay_box_first_child(glay_box_first_child(in)), 100, &t, nullptr);
        if (r == GLAY_OK) {
          GLAY_TableGrid g{};
          r = glay__table_boxes_grid(&b.a, &t, false, 100, 100, &g, nullptr);
          glay__table_grid_free(&b.a, &g);
        }
        glay__table_boxes_free(&b.a, &t);
      }
    }
    glay_context_destroy(c);
    ASSERT_EQ(b.live, 0) << "allocation " << at;
    if (b.count <= at) {
      ASSERT_EQ(r, GLAY_OK);
      made = at;
      break;
    }
    ASSERT_EQ(r, GLAY_ERR_OOM) << "allocation " << at;
  }
  EXPECT_GT(made, 50);
}

// ---- edits ----

// Elements become parts of tables and stop being them, and text between them comes and goes: the boxes after each edit are
// those of a context that never saw the page before.
TEST(TableBoxes, EditsEqualScratch) {
  std::mt19937 rnd(7);
  const char * classes[] = {"t", "u", "g", "h", "f", "r", "r", "d", "d", "p", "c", "q", "b", "n", "a", "", "d a", "z", "r x", "d x", "t x"};
  const char * texts[] = {" ", "\n", "x", "", " x "};
  const std::string sheet = std::string(kParts) + ".y{width:50px}.z{display:none}.x::before{content:'x';display:table-cell}.x::after{content:' '}";
  size_t edits = 0, tables = 0;
  for (int doc = 0; doc < 12; doc++) {
    std::string body;
    std::vector<int> open;
    int n = 0;
    while (n < 12) {
      if (!open.empty() && rnd() % 3 == 0) {
        body += "</i> ";
        open.pop_back();
        continue;
      }
      body += "<i id=e" + std::to_string(n) + ">" + texts[rnd() % 5];
      open.push_back(n++);
    }
    Page live("<div id=r>" + body, sheet + "i{display:block}");
    Boxes inc(live);
    for (int step = 0; step < 20; step++, edits++) {
      GMARK_Tree_Node * e = live.el(("#e" + std::to_string(rnd() % 12)).c_str());
      GMARK_Tree_Node * text = gmark_tree_node_first_child(e);
      GLAY_Change ch{e, GLAY_CHANGE_STYLE};
      std::string what;
      if (rnd() % 3 == 0 && text && gmark_tree_node_kind(text) == GMARK_TREE_KIND_TEXT) {
        what = texts[rnd() % 5];
        ASSERT_EQ(gmark_tree_node_set_data(text, what.data(), what.size()), GMARK_TREE_OK);
        ch = GLAY_Change{text, GLAY_CHANGE_TEXT};
      }
      else {
        GMARK_Tree_Attribute was{};
        if (rnd() % 3 == 0 && gmark_tree_element_get_attribute(e, nullptr, "class", &was)) {
          what = std::string(was.value, was.value_length) + " y"; // the same boxes, of another style
        }
        else {
          what = classes[rnd() % (sizeof classes / sizeof *classes)];
        }
        ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "class", what.data(), what.size()), GMARK_TREE_OK);
      }
      live.sync();
      ASSERT_EQ(glay_context_changed(inc.context.c, &ch, 1, nullptr), GLAY_OK);
      inc.again();
      Boxes scratch(live);
      const std::string got = inc.in(live.el("#r"));
      ASSERT_EQ(got, scratch.in(live.el("#r"))) << "document " << doc << " step " << step << " '" << what << "'";
      EXPECT_EQ(inc.said, scratch.said);
      tables += got.find("t[") != std::string::npos;
    }
  }
  EXPECT_GT(tables, edits / 2);
}

// A change that leaves every box as it is reaches both boxes of a table, and the anonymous boxes in a part.
TEST(TableBoxes, ARestyleReachesEveryBoxOfTheStyle) {
  for (const char * id : {"#A", "#R", "#D"}) {
    Page live("<div id=r><div id=A class=t><div id=R class=r><div id=D class=d></div></div></div></div>",
        std::string(kParts) + "[title]{width:50px}");
    Boxes b(live);
    GMARK_Tree_Node * e = live.el(id);
    const void * was = glay_box_style(b.of(e));
    ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "title", "x", 1), GMARK_TREE_OK);
    live.sync();
    const GLAY_Change ch{e, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(b.context.c, &ch, 1, nullptr), GLAY_OK);
    b.again();
    EXPECT_NE(glay_box_style(b.of(e)), was);
    EXPECT_EQ(b.in(live.el("#r")), "TA[RR[DD]]") << id; // kids() compares the styles
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
