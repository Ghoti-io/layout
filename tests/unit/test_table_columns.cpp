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

// The widths of tables and their columns, laid out: what the cells ask for, `table-layout`, `border-spacing`, the table's
// own width in what holds it, and the tables of many shapes that both browsers were asked about. The arithmetic behind it
// has its own tests (test_table_width.cpp). Rows are not laid out yet, so no height is looked at.

#include "../test_helpers.h"

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/table_internal.h"
}

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace {

const char * const kSheet =
    "body{margin:0}.t{width:400px}table{border-spacing:0;box-sizing:content-box}td{padding:0;vertical-align:top}"
    ".f{display:flex;flex-wrap:wrap}i{display:block;height:5px}.v i{height:auto;width:5px}";

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, std::map<const void *, Rect> & out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const GLAY_LogicalSize own = glay_fragment_size(f);
  const bool horizontal = glay_flow_inline_is_horizontal(flow);
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_LogicalRect lr = {glay_fragment_child_offset(f, i), glay_fragment_size_in(k, flow)};
    GLAY_PhysicalRect pr{};
    bool c = false;
    EXPECT_EQ(glay_logical_to_physical(flow, horizontal ? own.inline_size : own.block_size,
                  horizontal ? own.block_size : own.inline_size, &lr, &pr, &c), GLAY_OK);
    const Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
    if (const GLAY_Box * b = glay_fragment_box(k); b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.emplace(glay_box_node(b), r); // a table's wrapper, which is before its grid
    }
    collect(k, r.x, r.y, out);
  }
}

// A page laid out with tables on.
struct Laid {
  Context context;
  GLAY_Result result = GLAY_OK;
  std::string said;
  std::map<const void *, Rect> rects;
  std::vector<std::string> refused; // by the layout
  explicit Laid(const Page & page) : context(page, false) {
    glay__context_make_tables(context.c, true);
    again();
  }
  void again() {
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const GLAY_Environment env = viewport();
    rects.clear();
    refused.clear();
    context.refused = {};
    result = glay_context_layout(context.c, &env, &res, &e);
    said = std::string(e.field ? e.field : "") + ": " + (e.message ? e.message : "");
    if (res) {
      collect(glay_layout_result_fragment(res), 0, 0, rects);
    }
    for (const std::string & f : context.refused.features) {
      refused.push_back(f);
    }
    glay_layout_result_unref(res);
  }
};

struct Range {
  double at, size;
};

std::string text(const Range & r) {
  std::ostringstream s;
  s << r.at << "+" << r.size;
  return s.str();
}

std::string with_id(std::string html, const std::string & prefix) {
  for (size_t at = 0; (at = html.find('@', at)) != std::string::npos;) {
    html.replace(at, 1, prefix);
  }
  return html;
}

// "a:0+100 b:100+60": where the elements lie along the inline axis (x, or y in a `vertical` page), in the element `.t` around.
std::map<std::string, Range> parse(const std::string & s) {
  std::map<std::string, Range> out;
  std::istringstream in(s);
  for (std::string one; in >> one;) {
    const size_t colon = one.find(':');
    char * end = nullptr;
    const double at = std::strtod(one.c_str() + colon + 1, &end);
    out[one.substr(0, colon)] = Range{at, std::strtod(end + 1, nullptr)};
  }
  return out;
}

struct Table {
  std::string html, want;
};

// The elements of a page by their ids.
void by_id(GMARK_Tree_Node * node, std::map<std::string, const void *> & out) {
  for (GMARK_Tree_Node * k = gmark_tree_node_first_child(node); k; k = gmark_tree_node_next_sibling(k)) {
    GMARK_Tree_Attribute at{};
    if (gmark_tree_node_kind(k) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(k, nullptr, "id", &at)) {
      out.emplace(std::string(at.value, at.value_length), k);
    }
    by_id(k, out);
  }
}

// Lay `tables` out, a hundred to a page, and compare. A browser's layout unit is not ours, and it rounds each share down to
// its own (1/64 and 1/60 of a pixel; Firefox a column to 1/8): a quarter of a pixel is let pass.
size_t compare(const std::vector<Table> & tables, const std::string & sheet, bool vertical, size_t report = 12) {
  size_t bad = 0;
  for (size_t from = 0; from < tables.size(); from += 100) {
    const size_t to = std::min(tables.size(), from + 100);
    std::string body;
    for (size_t i = from; i < to; i++) {
      const std::string n = "t" + std::to_string(i);
      body += "<div class='t" + std::string(vertical ? " v" : "") + "' id=" + n + ">" + with_id(tables[i].html, n + "-") + "</div>";
    }
    Page page(body, sheet);
    Laid laid(page);
    EXPECT_EQ(laid.result, GLAY_OK) << laid.said;
    if (laid.result != GLAY_OK) {
      return tables.size();
    }
    std::map<std::string, const void *> ids;
    by_id(gmark_tree_document_root(page.markup), ids);
    for (size_t i = from; i < to; i++) {
      const std::string n = "t" + std::to_string(i);
      const Rect around = laid.rects[ids[n]];
      std::string got;
      bool same = true;
      for (const auto & [name, w] : parse(tables[i].want)) {
        const auto at = laid.rects.find(ids[n + "-" + name]);
        if (at == laid.rects.end()) {
          got += name + ":none ";
          same = false;
          continue;
        }
        const Rect & r = at->second;
        const Range g{((vertical ? r.y - around.y : r.x - around.x)) / 64.0, (vertical ? r.h : r.w) / 64.0};
        const double slack = 0.26;
        same = same && std::fabs(g.at - w.at) <= slack && std::fabs(g.size - w.size) <= slack;
        got += name + ":" + text(g) + " ";
      }
      if (!same && ++bad <= report) {
        ADD_FAILURE() << i << " " << tables[i].html << "\n got:  " << got << "\n want: " << tables[i].want;
      }
    }
  }
  return bad;
}

// The tables of a file, a line each: the HTML and where its elements are to lie. A line `!` has the style sheet.
void compare_file(const std::string & path, bool vertical, size_t least) {
  std::ifstream file(path);
  ASSERT_TRUE(file.good()) << path;
  std::vector<Table> tables;
  std::string sheet = kSheet;
  for (std::string line; std::getline(file, line);) {
    if (line[0] == '!') {
      sheet = line.substr(1);
    }
    else if (!line.empty() && line[0] != '#') {
      tables.push_back({line.substr(0, line.find('\t')), line.substr(line.find('\t') + 1)});
    }
  }
  ASSERT_GE(tables.size(), least);
  EXPECT_EQ(compare(tables, sheet, vertical), 0u) << "of " << tables.size();
}

} // namespace

// One thing at a time: what each property, keyword and percentage does to a cell, a column, a column group and a table, and
// the browsers' answers, or where they differ the reading that was chosen.
TEST(TableColumns, OneThingAtATime) {
  compare_file("tests/data/tables/rules.txt", false, 600);
  compare_file("tests/data/tables/rules_vertical.txt", true, 60);
}

// Many things at once (GLAY_TABLES names another file of such tables, and GLAY_TABLES_VERTICAL says they are vertical).
TEST(TableColumns, ManyTables) {
  if (const char * other = std::getenv("GLAY_TABLES")) {
    compare_file(other, std::getenv("GLAY_TABLES_VERTICAL") != nullptr, 1);
    return;
  }
  compare_file("tests/data/tables/widths.txt", false, 120);
  compare_file("tests/data/tables/widths_vertical.txt", true, 60);
}

// The size of an element of a page, in pixels.
static std::pair<double, double> size_of(const Page & page, Laid & laid, const char * selector) {
  const Rect r = laid.rects[page.el(selector)];
  return {r.w / 64.0, r.h / 64.0};
}

// In fixed mode a percentage width asks for as much as there is: the size around it is without a bound, which is Chromium's
// million pixels here, and the table then has its percentage of that.
TEST(TableColumns, AFixedPercentageTakesAllItIsGiven) {
  for (const auto & [around, width, w, t] : std::vector<std::tuple<std::string, std::string, double, double>>{
           {"max-content", "100%", 1000000, 1000000}, {"max-content", "50%", 1000000, 500000}, {"max-content", "0%", 1000000, 0},
           {"max-content", "calc(50% + 10px)", 1000000, 500010}, {"fit-content", "50%", 400, 200}, {"min-content", "50%", 0, 0},
           {"max-content", "30px", 30, 30}}) {
    Page page("<div class=t><div id=w style='width:" + around + "'><table id=t style='table-layout:fixed;width:" + width +
            "'><tr><td><td></table></div></div>", kSheet);
    Laid laid(page);
    EXPECT_EQ(size_of(page, laid, "#w").first, w) << around << " " << width;
    EXPECT_EQ(size_of(page, laid, "#t").first, t) << around << " " << width;
  }
}

// A cell across its table has an inline size of its own to find, in fixed mode too, where no other cell is measured.
TEST(TableColumns, CellsAcrossTheTableHaveTheirOwnInlineSize) {
  for (const char * mode : {"auto", "fixed"}) {
    Page page("<table style='width:200px;table-layout:" + std::string(mode) + "'><tr>"
              "<td id=a style='writing-mode:vertical-rl;height:60px;width:50px'><i id=i></i><td id=b style='writing-mode:vertical-rl'>"
              "<i style='width:20px;height:35px'></i></table>", kSheet);
    Laid laid(page);
    EXPECT_EQ(size_of(page, laid, "#a"), (std::pair<double, double>(50, 60))) << mode;
    EXPECT_EQ(size_of(page, laid, "#b"), (std::pair<double, double>(150, 35))) << mode;
  }
}

// A table whose own style and percentages are as they were is laid out again where its container gives it another width.
TEST(TableColumns, AnotherWidthFromItsContainer) {
  Page page("<div id=w><table id=t><tr><td><i style='width:30px'></i></table></div>", kSheet);
  Laid laid(page);
  EXPECT_EQ(size_of(page, laid, "#t").first, 30);
  GMARK_Tree_Node * w = page.el("#w");
  for (const auto & [style, want] : std::vector<std::pair<std::string, double>>{{"justify-items:stretch", 1280}, {"", 30}}) {
    ASSERT_EQ(gmark_tree_element_set_attribute(w, nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
    page.sync();
    const GLAY_Change ch{w, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(laid.context.c, &ch, 1, nullptr), GLAY_OK);
    laid.again();
    EXPECT_EQ(size_of(page, laid, "#t").first, want) << style;
  }
}

// What is not built is refused by its name, and nothing else is.
TEST(TableColumns, RefusesWhatIsNotBuilt) {
  for (const auto & [body, want] : std::vector<std::pair<std::string, std::string>>{
           {"<table></table>", ""},
           {"<table><tr><td>x</table>", "the rows of a table"},
           {"<table><caption>c</caption></table>", "layout of the caption of a table"},
           {"<table><col style='visibility:collapse'><tr><td>x</table>", "visibility: collapse of a row or a column"},
           {"<table><colgroup style='visibility:collapse'><tr><td>x</table>", "visibility: collapse of a row or a column"},
           {"<table><tr style='visibility:collapse'><td>x</table>", "visibility: collapse of a row or a column"},
           {"<table><tbody style='visibility:collapse'><tr><td>x</table>", "visibility: collapse of a row or a column"},
           {"<table style='position:absolute'><tr><td>x</table>", "layout of an absolutely positioned table"},
           {"<table style='position:fixed'><tr><td>x</table>", "layout of an absolutely positioned table"},
           {"<table style='float:left'><tr><td>x</table>", "layout of a table that is not a block in flow"},
           {"<div style='display:flex'><table><tr><td>x</table></div>", "layout of a table that is not a block in flow"},
           {"<div style='display:grid'><table><tr><td>x</table></div>", "layout of a table that is not a block in flow"},
           {"a<table style='display:inline-table'><tr><td>x</table>", "layout of a table that is not a block in flow"}}) {
    Page page(body, kSheet);
    Laid laid(page);
    std::string said = laid.said;
    for (const std::string & f : laid.refused) {
      said += " " + f;
    }
    if (want.empty()) {
      EXPECT_EQ(laid.result, GLAY_OK) << laid.said;
      EXPECT_TRUE(laid.refused.empty()) << body << said;
    }
    else {
      EXPECT_NE(said.find(want), std::string::npos) << body << said;
    }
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

// The rectangles of a page's elements by their ids.
std::string placed(const Page & page, Laid & laid) {
  std::map<std::string, const void *> ids;
  by_id(gmark_tree_document_root(page.markup), ids);
  std::ostringstream out;
  for (const auto & [name, node] : ids) {
    const auto at = laid.rects.find(node);
    if (at == laid.rects.end()) {
      out << name << " none; ";
    }
    else {
      out << name << " " << at->second << "; ";
    }
  }
  return out.str();
}

} // namespace

// The columns of a table of many rows are found in time that grows with the table and not with its square, and a table in a
// table in a table is measured a bounded number of times: allocations count both.
TEST(TableColumns, TheWorkGrowsWithTheTable) {
  auto work = [](const std::string & body) {
    Page page(body, kSheet);
    Budget b;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    o.allocator = &b.a;
    Refused ignored;
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &ignored;
    GLAY_Context * c = nullptr;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    glay__context_make_tables(c, true);
    GLAY_LayoutResult * res = nullptr;
    const GLAY_Environment env = viewport();
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
    glay_layout_result_unref(res);
    glay_context_destroy(c);
    EXPECT_EQ(b.live, 0);
    return static_cast<double>(b.count);
  };
  auto rows = [](int n) {
    std::string s = "<table>";
    for (int i = 0; i < n; i++) {
      s += "<tr><td colspan=2><i style='width:9px'></i><td style='width:10%'><td>";
    }
    return s + "</table>";
  };
  auto nested = [](int n) {
    std::string s, e;
    for (int i = 0; i < n; i++) {
      s += "<table><tr><td>";
      e += "</table>";
    }
    return s + "<i style='width:9px'></i>" + e;
  };
  EXPECT_LT(work(rows(400)), 4.4 * work(rows(100)));
  EXPECT_LT(work(nested(24)), 2.6 * work(nested(12)));
}

// A few hundred cells that each span another range of many columns: the steps are counted, and past the limit it fails by
// name.
TEST(TableColumns, HostileSpansAreBounded) {
  std::string body = "<table>";
  for (int i = 0; i < 20; i++) {
    body += "<tr>";
    for (int k = 0; k < 20; k++) {
      body += "<td>";
    }
  }
  for (int i = 1; i < 20; i++) {
    body += "<tr><td colspan=" + std::to_string(i) + "><td colspan=" + std::to_string(20 - i) + ">";
  }
  Page page(body + "</table>", kSheet);
  for (const uint64_t steps : {uint64_t{100}, uint64_t{100000}}) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    Refused ignored;
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &ignored;
    GLAY_Limits limits = {};
    limits.max_table_steps = steps;
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    glay__context_make_tables(c, true);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const GLAY_Environment env = viewport();
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e), steps == 100 ? GLAY_ERR_LIMIT : GLAY_OK);
    if (steps == 100) {
      EXPECT_STREQ(e.field, "max_table_steps");
    }
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// Widths as large as the unit has them are clamped and overflow nothing.
TEST(TableColumns, HugeWidthsClamp) {
  for (const char * style : {"width:9e30px", "min-width:9e30px", "padding:0 9e30px", "width:9e30%", "border-spacing:9e30px"}) {
    for (const char * layout : {"", "table-layout:fixed;width:300px", "table-layout:fixed;width:9e30px"}) {
      const std::string s = style;
      Page page("<table style='" + s + ";" + layout + "'><col style='" + s + "'><tr><td style='" + s + "'><td colspan=3 style='" + s +
              "'><tr><td><td><td></table>", kSheet);
      Laid laid(page);
      EXPECT_EQ(laid.result, GLAY_OK) << s << layout << laid.said;
    }
  }
}

// Every allocation of a table's layout, failed in its turn: the failure is said and nothing leaks.
TEST(TableColumns, EveryAllocationMayFail) {
  Page page("<div style='width:max-content'><table style='width:50%;border-spacing:3px'><col style='width:20%'><tr><td colspan=2>"
            "<i style='width:30px'></i><td style='writing-mode:vertical-rl;max-height:50px'><i></i><tr><td><table style='table-layout:fixed;"
            "width:90px'><tr><td><td style='position:relative'><i style='position:absolute'></i></table><td></table></div>", kSheet);
  long made = 0, kept = 0;
  for (long at = 0;; at++) {
    Budget b;
    b.fail_at = at;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    o.allocator = &b.a;
    Refused ignored;
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &ignored;
    GLAY_Context * c = nullptr;
    GLAY_Result r = glay_context_create(&o, &c, nullptr);
    if (r == GLAY_OK) {
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Environment env = viewport();
      glay__context_make_tables(c, true);
      r = glay_context_layout(c, &env, &res, nullptr);
      glay_layout_result_unref(res);
    }
    glay_context_destroy(c);
    ASSERT_EQ(b.live, 0) << "allocation " << at;
    if (b.count <= at) {
      ASSERT_EQ(r, GLAY_OK);
      made = at;
      break;
    }
    // (a second answer that a box could keep is not kept, which is no failure)
    kept += r == GLAY_OK;
    ASSERT_TRUE(r == GLAY_ERR_OOM || r == GLAY_OK) << "allocation " << at;
  }
  EXPECT_GT(made, 100);
  EXPECT_LT(kept, made / 20);
}

// Styles of a table, its columns, its cells and what is around it change: what is laid out after each edit is what a context
// that never saw the page before lays out.
TEST(TableColumns, EditsEqualScratch) {
  std::mt19937 rnd(11);
  const char * styles[] = {"", "width:50%", "width:120px", "min-width:90px", "max-width:30px", "padding:0 10%", "width:min-content",
      "writing-mode:vertical-rl", "table-layout:fixed;width:200px", "border-spacing:7px 3px", "border:4px solid", "margin:0 auto",
      "box-sizing:border-box;width:100px;padding:0 8px", "direction:rtl", "width:calc(10% + 20px)", "display:none", "width:max-content"};
  Page live("<div id=o><div id=w><table id=t><colgroup id=g><col id=c><col></colgroup><col id=k><tr id=r><td id=a><i style='width:40px'>"
            "</i><td id=b colspan=2><i style='width:90px'></i><tr><td id=d colspan=2><table id=n><tr><td id=e><i style='width:20px'></i>"
            "<td id=f></table><td id=h><i style='width:33px'></i></table></div></div>", kSheet);
  const char * ids[] = {"#o", "#w", "#t", "#g", "#c", "#k", "#r", "#a", "#b", "#d", "#n", "#e", "#f", "#h"};
  Laid inc(live);
  size_t moved = 0;
  std::string was = placed(live, inc);
  for (int step = 0; step < 120; step++) {
    GMARK_Tree_Node * e = live.el(ids[rnd() % (sizeof ids / sizeof *ids)]);
    const std::string style = styles[rnd() % (sizeof styles / sizeof *styles)];
    ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
    live.sync();
    const GLAY_Change ch{e, GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(inc.context.c, &ch, 1, nullptr), GLAY_OK);
    inc.again();
    Laid scratch(live);
    const std::string got = placed(live, inc);
    ASSERT_EQ(inc.result, scratch.result) << inc.said << scratch.said;
    ASSERT_EQ(got, placed(live, scratch)) << "step " << step << " " << style;
    moved += got != was;
    was = got;
  }
  EXPECT_GT(moved, 40u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
