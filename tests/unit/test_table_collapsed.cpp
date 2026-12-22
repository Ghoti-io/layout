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

// The collapsed borders of tables, laid out: the borders the cells and the table are left with, and the record of the
// grid's fragment that a painter reads, against what both browsers place and paint (tests/data/tables/collapsed.txt). The
// arithmetic behind it has its own tests (test_table_border.cpp).

#include "../test_helpers.h"

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/table_internal.h"
}
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/layout/table.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

const char * const kSheet =
    ".t{width:400px}table{border-collapse:collapse;border-spacing:0;box-sizing:content-box}td{padding:0;vertical-align:top}"
    "i{display:block}";

struct Piece {
  Rect at;
  const GLAY_TableBorderPiece * piece;
};

struct Grid {
  const GLAY_FragmentTable * record;
  std::vector<Piece> pieces; // in the page
};

struct Placed {
  std::map<const void *, Rect> rects; // a table's wrapper's
  std::map<const void *, Grid> grids;
};

Rect physical(const GMARK_CSS_Flow * flow, GLAY_LogicalSize own, const GLAY_LogicalRect & lr, int32_t ox, int32_t oy) {
  const bool horizontal = glay_flow_inline_is_horizontal(flow);
  GLAY_PhysicalRect pr{};
  bool c = false;
  EXPECT_EQ(glay_logical_to_physical(flow, horizontal ? own.inline_size : own.block_size,
                horizontal ? own.block_size : own.inline_size, &lr, &pr, &c), GLAY_OK);
  return Rect{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
}

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, Placed & out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  if (const GLAY_FragmentTable * t = glay_fragment_table(f); t && t->collapsed) {
    Grid & g = out.grids[glay_box_node(glay_fragment_box(f))];
    g.record = t;
    for (size_t i = 0; i < t->border_count; i++) {
      g.pieces.push_back({physical(flow, glay_fragment_size(f), t->borders[i].rect, ox, oy), &t->borders[i]});
    }
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const Rect r = physical(flow, glay_fragment_size(f), {glay_fragment_child_offset(f, i), glay_fragment_size_in(k, flow)}, ox, oy);
    if (const GLAY_Box * b = glay_fragment_box(k); b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.rects.emplace(glay_box_node(b), r);
    }
    collect(k, r.x, r.y, out);
  }
}

// A page laid out with tables on.
struct Laid {
  Context context;
  GLAY_Result result = GLAY_OK;
  std::string said;
  GLAY_LayoutResult * res = nullptr;
  Placed at;
  explicit Laid(const Page & page) : context(page, false) {
    again();
  }
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(res);
  }
  void again() {
    GLAY_Error e{};
    const GLAY_Environment env = viewport();
    glay_layout_result_unref(res);
    res = nullptr;
    at = {};
    context.refused = {};
    result = glay_context_layout(context.c, &env, &res, &e);
    said = std::string(e.field ? e.field : "") + ": " + (e.message ? e.message : "");
    if (res) {
      collect(glay_layout_result_fragment(res), 0, 0, at);
    }
  }
};

void by_id(GMARK_Tree_Node * node, std::map<std::string, const void *> & out) {
  for (GMARK_Tree_Node * k = gmark_tree_node_first_child(node); k; k = gmark_tree_node_next_sibling(k)) {
    GMARK_Tree_Attribute at{};
    if (gmark_tree_node_kind(k) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(k, nullptr, "id", &at)) {
      out.emplace(std::string(at.value, at.value_length), k);
    }
    by_id(k, out);
  }
}

// The number of the color of a box's borders, which its style attribute has as rgb(8 * (n % 32), 40 * (n / 32), 120).
int color_of(const GLAY_Box * box) {
  GMARK_Tree_Attribute at{};
  const auto * node = static_cast<const GMARK_Tree_Node *>(glay_box_node(box));
  if (node && gmark_tree_element_get_attribute(node, nullptr, "style", &at)) {
    const std::string s(at.value, at.value_length);
    int r = 0, g = 0;
    const size_t from = s.find("rgb(");
    if (from != std::string::npos && std::sscanf(s.c_str() + from, "rgb(%d,%d", &r, &g) == 2) {
      return r / 8 + g / 40 * 32;
    }
  }
  return -1;
}

std::string with_id(std::string html, const std::string & prefix) {
  for (size_t at = 0; (at = html.find('@', at)) != std::string::npos;) {
    html.replace(at, 1, prefix);
  }
  return html;
}

// Tables laid out a hundred to a page: `see` is given each with the place of its `.t`, its elements by name and its grid.
template <typename F> void lay_out(const std::vector<std::string> & tables, F see) {
  for (size_t from = 0; from < tables.size(); from += 100) {
    const size_t to = std::min(tables.size(), from + 100);
    std::string body;
    for (size_t i = from; i < to; i++) {
      const std::string n = "t" + std::to_string(i);
      body += "<div class=t id=" + n + ">" + with_id(tables[i], n + "-") + "</div>";
    }
    Page page(body, kSheet);
    Laid laid(page);
    ASSERT_EQ(laid.result, GLAY_OK) << laid.said;
    std::map<std::string, const void *> ids;
    by_id(gmark_tree_document_root(page.markup), ids);
    std::map<std::string, std::map<std::string, Rect>> named;
    for (const auto & [id, node] : ids) {
      const size_t dash = id.find('-');
      const auto r = laid.at.rects.find(node);
      if (dash != std::string::npos && r != laid.at.rects.end()) {
        named[id.substr(0, dash)][id.substr(dash + 1)] = r->second;
      }
    }
    for (size_t i = from; i < to; i++) {
      const std::string n = "t" + std::to_string(i);
      see(i, laid.at.rects[ids[n]], named[n], laid.at.grids[ids[n + "-t"]]);
    }
  }
}

// The tables of a fixture file: HTML, geometry and pixels.
struct Fixture {
  std::vector<std::string> html;
  std::vector<std::map<std::string, std::vector<double>>> boxes;
  std::vector<std::vector<std::vector<int>>> pixels; // x, y, color
  explicit Fixture(const std::string & path) {
    std::ifstream file(path);
    EXPECT_TRUE(file.good()) << path;
    for (std::string line; std::getline(file, line);) {
      if (line.empty() || line[0] == '#') {
        continue;
      }
      const size_t a = line.find('\t'), b = line.find('\t', a + 1);
      html.push_back(line.substr(0, a));
      std::istringstream at(line.substr(a + 1, b - a - 1)), px(line.substr(b + 1));
      boxes.emplace_back();
      for (std::string one; at >> one;) {
        double v[4] = {};
        const size_t colon = one.find(':');
        EXPECT_EQ(std::sscanf(one.c_str() + colon, ":%lf,%lf,%lf,%lf", &v[0], &v[1], &v[2], &v[3]), 4) << one;
        boxes.back()[one.substr(0, colon)] = {v, v + 4};
      }
      pixels.emplace_back();
      for (std::string one; px >> one;) {
        int x = 0, y = 0, c = 0;
        EXPECT_EQ(std::sscanf(one.c_str(), "%d,%d=%d", &x, &y, &c), 3) << one;
        pixels.back().push_back({x, y, c});
      }
    }
  }
};

// The number of the color that the pieces, painted in their order, leave in the middle of a pixel.
int painted(const Grid & grid, const Rect & around, int x, int y) {
  int color = 0;
  for (const Piece & p : grid.pieces) {
    const int32_t px = around.x + x * 64 + 32, py = around.y + y * 64 + 32;
    if (px >= p.at.x && px < p.at.x + p.at.w && py >= p.at.y && py < p.at.y + p.at.h) {
      color = color_of(p.piece->box);
    }
  }
  return color;
}

void compare_file(const std::string & path, size_t least) {
  const Fixture want(path);
  ASSERT_GE(want.html.size(), least);
  size_t seen = 0, bad = 0;
  lay_out(want.html, [&](size_t i, const Rect & around, const std::map<std::string, Rect> & named, const Grid & grid) {
    std::ostringstream wrong;
    for (const auto & [name, w] : want.boxes[i]) {
      const auto g = named.find(name);
      if (g == named.end()) {
        wrong << name << " has no box; ";
        continue;
      }
      const double got[4] = {(g->second.x - around.x) / 64.0, (g->second.y - around.y) / 64.0, g->second.w / 64.0, g->second.h / 64.0};
      for (int k = 0; k < 4; k++) {
        if (std::fabs(got[k] - w[k]) > 0.05) {
          wrong << name << "." << "xywh"[k] << " " << got[k] << " and not " << w[k] << "; ";
        }
      }
    }
    for (const std::vector<int> & p : want.pixels[i]) {
      const int got = painted(grid, around, p[0], p[1]);
      if (got != p[2]) {
        wrong << "pixel " << p[0] << "," << p[1] << " " << got << " and not " << p[2] << "; ";
      }
    }
    seen++;
    if (!wrong.str().empty() && ++bad <= 12) {
      ADD_FAILURE() << i << " " << want.html[i] << "\n " << wrong.str();
    }
  });
  EXPECT_EQ(seen, want.html.size());
  EXPECT_EQ(bad, 0u);
}

// One element's box in a page of one table, "x,y,w,h" in pixels.
std::string box(const Page & page, Laid & laid, const char * selector) {
  const Rect r = laid.at.rects[page.el(selector)];
  std::ostringstream out;
  out << r.x / 64.0 << "," << r.y / 64.0 << "," << r.w / 64.0 << "," << r.h / 64.0;
  return out.str();
}

const char * const kSides[] = {"top", "right", "bottom", "left"};

// The pieces of a table, "id.side x,y,w,h" each.
std::vector<std::string> pieces(const Grid & grid) {
  std::vector<std::string> out;
  for (const Piece & p : grid.pieces) {
    GMARK_Tree_Attribute at{};
    std::ostringstream s;
    const auto * node = static_cast<const GMARK_Tree_Node *>(glay_box_node(p.piece->box));
    if (node && gmark_tree_element_get_attribute(node, nullptr, "id", &at)) {
      s << std::string(at.value, at.value_length);
    }
    s << "." << kSides[p.piece->side] << " " << p.at.x / 64.0 << "," << p.at.y / 64.0 << "," << p.at.w / 64.0 << "," << p.at.h / 64.0;
    out.push_back(s.str());
  }
  return out;
}

} // namespace

// Every rule by itself, then random tables, in Chromium: geometry, and which border is where.
TEST(TableCollapsed, AgainstTheBrowsers) {
  compare_file("tests/data/tables/collapsed.txt", 270);
  compare_file("tests/data/tables/collapsed_vertical.txt", 45);
}

// What Chromium does otherwise: the reading taken, which is Firefox's too.
TEST(TableCollapsed, WhereTheBrowsersDiffer) {
  for (const auto & [html, want] : std::vector<std::pair<std::string, std::string>>{
           // The table's half at its end is of the cells at that edge, and not of a row's last cell further in.
           {"<table id=t><tr><td colspan=2><i style='width:20px;height:10px'></i><td><i style='width:20px;height:10px'></i><tr>"
            "<td style='border:8px solid'><i style='width:20px;height:10px'></i><td><i style='width:20px;height:10px'></i></table>",
               "0,0,76,36"},
           {"<table id=t><tr><td><i style='width:20px;height:10px'></i><td><i style='width:20px;height:10px'></i><tr>"
            "<td style='border:8px solid'><i style='width:20px;height:10px'></i></table>", "0,0,52,36"},
           // A column is a column without a cell in it.
           {"<table id=t style='border:6px solid'><col><tr></table>", "0,0,6,6"},
           {"<table id=t style='border:6px solid;width:50px'><col><tr></table>", "0,0,56,6"},
           // And in both: no rows or no columns, no borders.
           {"<table id=t style='border:6px solid'><tr></table>", "0,0,0,0"},
           {"<table id=t style='border:6px solid;width:50px'><col></table>", "0,0,50,0"}}) {
    Page page(html, kSheet);
    Laid laid(page);
    ASSERT_EQ(laid.result, GLAY_OK) << laid.said;
    EXPECT_EQ(box(page, laid, "#t"), want) << html;
  }
}

// Whose border a piece is and which side of it, by the origin of the one that wins, in every writing mode.
TEST(TableCollapsed, ThePiecesNameTheirBorders) {
  const std::string table = "<table id=t style='border-top:5px solid;border-left:1px solid'><colgroup id=g style='border-right:4px "
      "solid'><col id=c style='border-left:3px solid'><col></colgroup><tbody id=b style='border-bottom:6px solid'><tr id=r><td id=x>"
      "<i style='width:20px;height:20px'></i><td id=y style='border-left:2px solid'><i style='width:20px;height:20px'></i></table>";
  Page page(table, kSheet);
  Laid laid(page);
  EXPECT_EQ(pieces(laid.at.grids[page.el("#t")]),
      (std::vector<std::string>{"c.left 0,5,3,20", "t.top 0,0,25,5", "y.left 23,5,2,20", "t.top 25,0,24,5",
          "g.right 45,5,4,20", "b.bottom 0,25,25,6", "b.bottom 25,25,24,6"}));
  // A crossing that reaches back over a merged column is taken off the piece before it: a translucent border is not painted twice.
  Page merged("<table id=t><col id=c style='border:4px solid'><col id=d style='border:10px solid'><col id=e style='border:2px solid'>"
              "<tr><td colspan=2><i style='width:30px;height:10px'></i><td><i style='width:20px;height:10px'></i></table>", kSheet);
  Laid over(merged);
  EXPECT_EQ(pieces(over.at.grids[merged.el("#t")]),
      (std::vector<std::string>{"c.left 0,7,4,16", "c.top 0,3,39,4", "d.right 34,0,10,20", "e.top 44,4,20,2", "e.right 64,4,2,20",
          "c.bottom 0,23,34,4", "d.bottom 34,20,10,10", "e.bottom 44,24,22,2"}));
  // Two sides of one box that tie: how far each would go on through the corners that the other has.
  Page corners("<table id=t><tr><td id=x style='border:4px solid'><i style='width:20px;height:10px'></i></table>", kSheet);
  Laid tied(corners);
  std::string laps;
  for (const Piece & p : tied.at.grids[corners.el("#t")].pieces) {
    laps += std::string(kSides[p.piece->side]) + " " + std::to_string(glay_unit_to_raw(p.piece->start_lap) / 64) + "," +
        std::to_string(glay_unit_to_raw(p.piece->end_lap) / 64) + " ";
  }
  EXPECT_EQ(laps, "left 4,4 top 0,4 right 0,4 bottom 0,0 ");
  for (const char * mode : {"horizontal-tb;direction:rtl", "vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr;direction:rtl"}) {
    Page turned("<div style='writing-mode:" + std::string(mode) + "'>" + table + "</div>", kSheet);
    Laid at(turned);
    ASSERT_EQ(at.result, GLAY_OK) << at.said;
    const Rect all = at.at.rects[turned.el("#t")];
    std::map<std::string, Rect> found;
    for (const Piece & p : at.at.grids[turned.el("#t")].pieces) {
      GMARK_Tree_Attribute id{};
      ASSERT_TRUE(gmark_tree_element_get_attribute(static_cast<const GMARK_Tree_Node *>(glay_box_node(p.piece->box)), nullptr, "id", &id));
      found[std::string(id.value, id.value_length) + "." + kSides[p.piece->side]] = p.at;
    }
    // The table's edges: the pieces of its four physical sides are at them, whatever is start and end there.
    ASSERT_TRUE(found.count("t.top")) << mode;
    EXPECT_EQ(found["t.top"].y, all.y) << mode;
    EXPECT_EQ(found["t.top"].h, 5 * 64) << mode;
  }
}

// Around a collapsed row or column every edge has the border it would have, at the line where the track was: the later over
// the earlier (Chromium).
TEST(TableCollapsed, ThePiecesAroundACollapsedTrack) {
  const std::string i = "<i style='width:14px;height:14px'></i>", gone = "visibility:collapse";
  Page rows("<table id=t><tr><td id=a style='border:4px solid'>" + i + "<tr style='" + gone + "'><td id=b style='border:4px solid'>" + i +
              "<tr><td id=c style='border:4px solid'>" + i + "</table>", kSheet);
  Laid r(rows);
  EXPECT_EQ(pieces(r.at.grids[rows.el("#t")]),
      (std::vector<std::string>{"a.left 0,4,4,14", "a.top 0,0,18,4", "a.right 18,0,4,18", "a.bottom 0,18,22,4", "c.left 0,22,4,14",
          "b.bottom 0,18,22,4", "c.right 18,22,4,14", "c.bottom 0,36,22,4"}));
  Page columns("<table id=t><col><col style='" + gone + "'><col><tr><td id=a style='border:4px solid'>" + i + "<td id=b style='border:8px "
                 "solid'>" + i + "<td id=c style='border:4px solid'>" + i + "</table>", kSheet);
  Laid c(columns);
  EXPECT_EQ(pieces(c.at.grids[columns.el("#t")]),
      (std::vector<std::string>{"a.left 0,6,4,18", "a.top 0,2,18,4", "b.left 18,8,8,14", "b.right 18,0,8,22", "c.top 26,2,14,4",
          "c.right 40,2,4,22", "a.bottom 0,24,18,4", "b.bottom 18,22,8,8", "c.bottom 26,24,18,4"}));
}

// A cell is left with half of each border around it, half a pixel of an odd one too, in every writing mode and direction.
TEST(TableCollapsed, TheHalvesOfACell) {
  const std::string cell = "<td><td id=c style='border-style:solid;border-width:5px 3px 1px 7px'><i id=i style='width:20px;height:20px'></i><td>";
  for (const char * style : {"", "direction:rtl", "writing-mode:vertical-rl", "writing-mode:vertical-lr", "writing-mode:sideways-lr",
           "writing-mode:sideways-rl;direction:rtl"}) {
    Page page("<table id=t style='" + std::string(style) + "'><tr><td><td><td><tr>" + cell + "<tr><td><td><td></table>", kSheet);
    Laid laid(page);
    ASSERT_EQ(laid.result, GLAY_OK) << laid.said;
    const Rect c = laid.at.rects[page.el("#c")], i = laid.at.rects[page.el("#i")];
    const std::vector<double> got = {(i.y - c.y) / 64.0, (c.x + c.w - i.x - i.w) / 64.0, (c.y + c.h - i.y - i.h) / 64.0,
        (i.x - c.x) / 64.0};
    EXPECT_EQ(got, (std::vector<double>{2.5, 1.5, 0.5, 3.5})) << style;
  }
}

// A painter is told of them by an item of the grid, over its background; there is none for a table without a piece.
TEST(TableCollapsed, TheBordersAreInThePaintList) {
  for (const auto & [style, want] : std::vector<std::pair<std::string, size_t>>{
           {"border:2px solid", 1}, {"", 0}, {"border:2px solid;border-collapse:separate", 0}}) {
    Page page("<table id=t style='background:red;" + style + "'><tr><td>x</table>", kSheet);
    Laid laid(page);
    GLAY_PaintList * list = nullptr;
    ASSERT_EQ(glay_context_paint_list(laid.context.c, laid.res, &list, nullptr), GLAY_OK);
    size_t seen = 0, background = 0;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      const bool table = it->box && glay_box_node(it->box) == page.el("#t");
      background += table && it->kind == GLAY_PAINT_DECORATIONS;
      if (it->kind == GLAY_PAINT_TABLE_BORDERS) {
        seen++;
        EXPECT_TRUE(table);
        EXPECT_GT(background, 0u);
        EXPECT_EQ(it->phase, GLAY_PAINT_PHASE_BLOCKS);
        EXPECT_GT(glay_fragment_table(it->fragment)->border_count, 0u);
      }
    }
    EXPECT_EQ(seen, want) << style;
    glay_paint_list_destroy(list);
  }
}

namespace {

// The record of the part or the cell that is the element `id`.
const GLAY_FragmentTable * record_of(const GLAY_Fragment * f, const void * node) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && glay_box_node(b) == node && !glay_box_anonymous(b) && glay_fragment_table(f)) {
    return glay_fragment_table(f);
  }
  const GLAY_FragmentTable * t = nullptr;
  for (size_t i = 0; !t && i < glay_fragment_child_count(f); i++) {
    t = record_of(glay_fragment_child(f, i), node);
  }
  return t;
}

}  // namespace

// What a painter reads of the cells of a part: whose they are, where, their halves of the borders and which are empty.
TEST(TableCollapsed, APartSaysWhatItNeedsOfItsCells) {
  const char * const kTable =
      "<table><col id=k><tbody id=g><tr id=r><td id=a><i style='width:10px;height:10px'></i><td id=b> <!-- --> <tr id=s><td id=c>&nbsp;<td id=d>"
      "<b style='position:absolute'>x</b></table>";
  auto say = [&](const std::string & css, const char * part) {
    Page page(kTable, (std::string(kSheet) + css).c_str());
    Laid laid(page);
    EXPECT_EQ(laid.result, GLAY_OK) << laid.said;
    const GLAY_FragmentTable * t = record_of(glay_layout_result_fragment(laid.res), page.el(part));
    std::ostringstream out;
    if (!t) {
      return std::string("none");
    }
    out << (t->column ? "column" : "row");
    for (size_t i = 0; i < t->cell_count; i++) {
      for (const char * name : {"#a", "#b", "#c", "#d"}) {
        if (glay_box_node(t->cell_parts[i].box) == page.el(name)) {
          out << " " << name + 1;
        }
      }
      out << " " << glay_unit_to_px(t->cells[i].offset.inline_offset) << "," << glay_unit_to_px(t->cells[i].offset.block_offset);
      for (const GLAY_Unit & w : t->cell_parts[i].border) {
        out << "/" << glay_unit_to_px(w);
      }
      out << (t->cell_parts[i].empty ? " empty" : "");
    }
    return out.str();
  };
  const std::string separate = "table{border-collapse:separate}td{width:10px;height:10px}";
  EXPECT_EQ(say(separate, "#g"), "row a 0,0/0/0/0/0 b 16,0/0/0/0/0 empty c 0,10/0/0/0/0 d 16,10/0/0/0/0 empty");
  EXPECT_EQ(say(separate, "#k"), "column a 0,0/0/0/0/0 c 0,10/0/0/0/0");
  EXPECT_EQ(say("td{width:10px;height:10px;border:4px solid}#b{border-top:10px solid}", "#r"), "row a 0,0/2/2/2/2 b 20,0/5/2/2/2");
  // Relative positioning moves a cell with its row and its row group, as seen from a part that is not moved with them.
  const std::string moved = separate + "#a{position:relative;left:1px}#r{position:relative;top:2px}#g{position:relative;top:4px;left:8px}";
  EXPECT_EQ(say(moved, "#r"), "row a 1,0/0/0/0/0 b 16,0/0/0/0/0 empty");
  EXPECT_EQ(say(moved, "#g"), "row a 1,2/0/0/0/0 b 16,2/0/0/0/0 empty c 0,10/0/0/0/0 d 16,10/0/0/0/0 empty");
  EXPECT_EQ(say(moved, "#k"), "column a 9,6/0/0/0/0 c 8,14/0/0/0/0");
}

namespace {

// All that is laid out of a table in the collapsed model: rectangles, pieces and the used widths of the grids' borders.
std::string everything(const Page & page, const Laid & laid) {
  std::map<std::string, const void *> ids;
  by_id(gmark_tree_document_root(page.markup), ids);
  std::ostringstream out;
  for (const auto & [name, node] : ids) {
    const auto at = laid.at.rects.find(node);
    if (at != laid.at.rects.end()) {
      out << name << " " << at->second << "; ";
    }
    if (const auto g = laid.at.grids.find(node); g != laid.at.grids.end()) {
      for (const GLAY_Unit & w : g->second.record->border) {
        out << glay_unit_to_raw(w) << " ";
      }
      for (const std::string & p : pieces(g->second)) {
        out << p << "; ";
      }
    }
  }
  return out.str();
}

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

// Lay a page out once with an allocator and limits of its own.
GLAY_Result lay(const Page & page, Budget & b, const GLAY_Limits * limits, std::string * field) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = page.t();
  o.registry = registry();
  o.allocator = &b.a;
  o.limits = limits;
  Refused ignored;
  o.strict = false;
  o.refused = &Refused::fn;
  o.refused_user = &ignored;
  GLAY_Context * c = nullptr;
  GLAY_Error e{};
  GLAY_Result r = glay_context_create(&o, &c, &e);
  if (r == GLAY_OK) {
    GLAY_LayoutResult * res = nullptr;
    const GLAY_Environment env = viewport();
    r = glay_context_layout(c, &env, &res, &e);
    glay_layout_result_unref(res);
  }
  glay_context_destroy(c);
  if (field) {
    *field = e.field ? e.field : "";
  }
  return r;
}

} // namespace

// Borders, the model and spans change, of any part: after each edit there is what a context that never saw the page before
// makes of it, down to the pieces.
TEST(TableCollapsed, EditsEqualScratch) {
  std::mt19937 rnd(5);
  const char * styles[] = {"", "border:9px solid", "border:4px dotted", "border:4px double", "border:0 hidden", "border-left:12px solid",
      "border-right:7px solid", "border-top:5px solid", "border-bottom:11px solid", "border:3px none", "border-collapse:separate",
      "border:6px solid;border-collapse:separate", "display:none", "padding:3px", "border:2px solid;padding:1px", "border-width:20px"};
  Page live("<div id=o><table id=t style='border:3px solid'><colgroup id=g><col id=c><col id=k></colgroup><col id=l><thead id=h><tr id=r>"
            "<td id=a><i style='width:40px;height:9px'></i><td id=b colspan=2><i style='width:50px;height:9px'></i></thead><tbody id=y>"
            "<tr id=s><td id=d rowspan=2><i style='width:20px;height:9px'></i><td id=e><td id=f><i style='width:33px;height:20px'></i>"
            "<tr id=u><td id=v colspan=2><table id=n><tr><td id=w><i style='width:20px;height:9px'></i><td id=x></table></table></div>", kSheet);
  const char * ids[] = {"#t", "#g", "#c", "#k", "#l", "#h", "#r", "#a", "#b", "#y", "#s", "#d", "#e", "#f", "#u", "#v", "#n", "#w", "#x"};
  Laid inc(live);
  size_t moved = 0;
  std::string was = everything(live, inc);
  for (int step = 0; step < 200; step++) {
    GMARK_Tree_Node * e = live.el(ids[rnd() % (sizeof ids / sizeof *ids)]);
    const std::string style = styles[rnd() % (sizeof styles / sizeof *styles)];
    ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
    live.sync();
    const GLAY_Change ch{e, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.context.c, &ch, 1, nullptr), GLAY_OK);
    inc.again();
    Laid scratch(live);
    ASSERT_EQ(inc.result, GLAY_OK) << inc.said;
    ASSERT_EQ(scratch.result, GLAY_OK) << scratch.said;
    const std::string got = everything(live, inc);
    ASSERT_EQ(got, everything(live, scratch)) << "step " << step << " " << style;
    moved += got != was;
    was = got;
  }
  EXPECT_GT(moved, 70u);
}

// A border of one cell changes its neighbor's half and nothing else of what the neighbor is asked: its contents move all the
// same.
TEST(TableCollapsed, ANeighborsHalfMovesWhatIsInACell) {
  Page live("<table id=t style='table-layout:fixed;width:200px'><tr><td id=a style='border-right:20px solid'>"
            "<td id=b style='border-right:4px solid'><i id=i style='height:10px;width:7px'></i><td id=c></table>", kSheet);
  Laid laid(live);
  EXPECT_EQ(laid.said, ": ");
  const Rect cell = laid.at.rects[live.el("#b")], inside = laid.at.rects[live.el("#i")];
  EXPECT_EQ(inside.x - cell.x, 10 * 64);
  ASSERT_EQ(gmark_tree_element_set_attribute(live.el("#a"), nullptr, nullptr, "style", "border-right:6px solid", 22), GMARK_TREE_OK);
  live.sync();
  const GLAY_Change ch{live.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(laid.context.c, &ch, 1, nullptr), GLAY_OK);
  laid.again();
  EXPECT_EQ(laid.at.rects[live.el("#b")].x, cell.x);
  EXPECT_EQ(laid.at.rects[live.el("#b")].w, cell.w);
  EXPECT_EQ(laid.at.rects[live.el("#i")].x - cell.x, 3 * 64);
}

// The work grows with the cells and not with their square, spans and overlaps too, and past a limit it fails by its name.
TEST(TableCollapsed, HostileTablesAreBounded) {
  auto cells = [](int rows, int columns, const std::string & span) {
    std::string s = "<table style='border:1px solid'><col span=3 style='border:2px solid'>";
    for (int y = 0; y < rows; y++) {
      s += "<tr>";
      for (int x = 0; x < columns; x++) {
        s += "<td " + span + " style='border:" + std::to_string(1 + (x * 7 + y * 3) % 5) + "px solid'>";
      }
    }
    return s + "</table>";
  };
  auto allocations = [&](const std::string & body) {
    Page page(body, kSheet);
    Budget b;
    EXPECT_EQ(lay(page, b, nullptr, nullptr), GLAY_OK);
    EXPECT_EQ(b.live, 0);
    return static_cast<double>(b.count);
  };
  EXPECT_LT(allocations(cells(80, 10, "")), 4.4 * allocations(cells(20, 10, "")));
  EXPECT_LT(allocations(cells(80, 10, "rowspan=9 colspan=2")), 4.4 * allocations(cells(20, 10, "rowspan=9 colspan=2")));

  Page page(cells(30, 30, ""), kSheet);
  for (const auto & [steps, pieces, want] : std::vector<std::tuple<uint64_t, uint64_t, std::string>>{
           {0, 0, ""}, {300, 0, "max_table_steps"}, {0, 1000, "max_table_cells"}}) {
    GLAY_Limits limits = {};
    limits.max_table_steps = steps;
    limits.max_table_cells = pieces;
    Budget b;
    std::string field;
    EXPECT_EQ(lay(page, b, &limits, &field), want.empty() ? GLAY_OK : GLAY_ERR_LIMIT) << want;
    EXPECT_EQ(field, want);
    EXPECT_EQ(b.live, 0);
  }
}

// Widths as large as the unit has them are clamped and overflow nothing.
TEST(TableCollapsed, HugeBordersClamp) {
  for (const char * style : {"border:9e30px solid", "border-left:9e30px solid", "border-top:9e30px solid;height:9e30px"}) {
    for (const char * layout : {"", "table-layout:fixed;width:300px", "writing-mode:vertical-rl;direction:rtl"}) {
      const std::string s = style;
      Page page("<table style='" + s + ";" + layout + "'><col style='" + s + "'><tr><td style='" + s + "'><td colspan=3 style='" + s +
              "'><tr><td><td><td></table>", kSheet);
      Laid laid(page);
      EXPECT_EQ(laid.result, GLAY_OK) << s << layout << laid.said;
    }
  }
}

// Every allocation failed in its turn: the failure is said and nothing leaks. A merged column has allocations of its own.
TEST(TableCollapsed, EveryAllocationMayFail) {
  Page page("<table style='border:4px solid'><colgroup style='border:2px solid'><col><col style='border:5px solid'></colgroup><col><tr>"
            "<td colspan=2 style='border:3px solid'><i style='width:30px'></i><td style='writing-mode:vertical-rl;border:1px solid'>"
            "<tr><td><td></table>", kSheet);
  long made = 0, kept = 0;
  for (long at = 0;; at++) {
    Budget b;
    b.fail_at = at;
    const GLAY_Result r = lay(page, b, nullptr, nullptr);
    ASSERT_EQ(b.live, 0) << "allocation " << at;
    if (b.count <= at) {
      ASSERT_EQ(r, GLAY_OK);
      made = at;
      break;
    }
    kept += r == GLAY_OK; // (a second answer that a box could keep is not kept, which is no failure)
    ASSERT_TRUE(r == GLAY_ERR_OOM || r == GLAY_OK) << "allocation " << at;
  }
  EXPECT_GT(made, 100);
  EXPECT_LT(kept, made / 20);
}

// GLAY_COLLAPSED names a file of tables, a line each, and GLAY_COLLAPSED_SAID where to write what is made of them.
TEST(TableCollapsed, ManyTables) {
  const char * in = std::getenv("GLAY_COLLAPSED"), * said = std::getenv("GLAY_COLLAPSED_SAID");
  if (in && said) {
    std::ifstream file(in);
    std::ofstream out(said);
    out.precision(12);
    std::vector<std::string> tables;
    for (std::string line; std::getline(file, line);) {
      tables.push_back(line);
    }
    lay_out(tables, [&](size_t i, const Rect & around, const std::map<std::string, Rect> & named, const Grid & grid) {
      auto put = [&](const Rect & r) {
        out << (r.x - around.x) / 64.0 << "," << (r.y - around.y) / 64.0 << "," << r.w / 64.0 << "," << r.h / 64.0;
      };
      out << i << "\t";
      for (const auto & [name, r] : named) {
        out << name << ":";
        put(r);
        out << " ";
      }
      out << "\t";
      for (const Piece & p : grid.pieces) {
        out << color_of(p.piece->box) << ":";
        put(p.at);
        out << " ";
      }
      out << "\n";
    });
    return;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
