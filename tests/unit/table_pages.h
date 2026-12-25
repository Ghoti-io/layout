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

// Pages of many small tables, laid out and compared with where the browsers put their elements.

#ifndef GHOTI_IO_GLAY_TEST_TABLE_PAGES_H
#define GHOTI_IO_GLAY_TEST_TABLE_PAGES_H

#include "../test_helpers.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace table_pages {

inline void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, std::map<const void *, Rect> & out) {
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
    // Clamped heights are as large as the unit has them: the sum is taken wide, so that it wraps and does not overflow.
    const auto at = [](int32_t o, int32_t d) { return static_cast<int32_t>(static_cast<int64_t>(o) + d); };
    const Rect r{at(ox, glay_unit_to_raw(pr.x)), at(oy, glay_unit_to_raw(pr.y)), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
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
  explicit Laid(const Page & page, GLAY_DocumentMode mode = GLAY_DOCUMENT_NO_QUIRKS) : context(page, false, mode) {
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
  bool both = false; // and across it:
  double across = 0, thick = 0;
};

inline std::string text(const Range & r) {
  std::ostringstream s;
  s << r.at << "+" << r.size;
  if (r.both) {
    s << "," << r.across << "+" << r.thick;
  }
  return s.str();
}

inline std::string with_id(std::string html, const std::string & prefix) {
  for (size_t at = 0; (at = html.find('@', at)) != std::string::npos;) {
    html.replace(at, 1, prefix);
  }
  return html;
}

// "a:0+100 b:100+60": where the elements lie along the inline axis (x, or y in a `vertical` page), in the element `.t` around.
// "a:0+100,5+20" has the other axis too.
inline std::map<std::string, Range> parse(const std::string & s) {
  std::map<std::string, Range> out;
  std::istringstream in(s);
  for (std::string one; in >> one;) {
    const size_t colon = one.find(':');
    char * end = nullptr;
    const double at = std::strtod(one.c_str() + colon + 1, &end);
    Range r{at, std::strtod(end + 1, &end)};
    if (*end == ',') {
      r.both = true;
      r.across = std::strtod(end + 1, &end);
      r.thick = std::strtod(end + 1, nullptr);
    }
    out[one.substr(0, colon)] = r;
  }
  return out;
}

struct Table {
  std::string html, want;
};

// The elements of a page by their ids.
inline void by_id(GMARK_Tree_Node * node, std::map<std::string, const void *> & out) {
  for (GMARK_Tree_Node * k = gmark_tree_node_first_child(node); k; k = gmark_tree_node_next_sibling(k)) {
    GMARK_Tree_Attribute at{};
    if (gmark_tree_node_kind(k) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(k, nullptr, "id", &at)) {
      out.emplace(std::string(at.value, at.value_length), k);
    }
    by_id(k, out);
  }
}

// Lay `tables` out, a hundred to a page, and compare. A browser's layout unit is not ours, and it rounds each share down to
// its own (1/64 and 1/60 of a pixel; Firefox a column to 1/8): a quarter of a pixel is let pass. A sheet that begins with
// `/*quirks*/` is of documents in quirks mode.
inline size_t compare(const std::vector<Table> & tables, const std::string & sheet, bool vertical, size_t report = 12) {
  size_t bad = 0;
  const bool quirks = sheet.rfind("/*quirks*/", 0) == 0;
  for (size_t from = 0; from < tables.size(); from += 100) {
    const size_t to = std::min(tables.size(), from + 100);
    std::string body;
    for (size_t i = from; i < to; i++) {
      const std::string n = "t" + std::to_string(i);
      body += "<div class='t" + std::string(vertical ? " v" : "") + "' id=" + n + ">" + with_id(tables[i].html, n + "-") + "</div>";
    }
    Page page(body, sheet, quirks);
    Laid laid(page, quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS);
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
        const Range g{((vertical ? r.y - around.y : r.x - around.x)) / 64.0, (vertical ? r.h : r.w) / 64.0, w.both,
            ((vertical ? r.x - around.x : r.y - around.y)) / 64.0, (vertical ? r.w : r.h) / 64.0};
        const double slack = 0.26;
        same = same && std::fabs(g.at - w.at) <= slack && std::fabs(g.size - w.size) <= slack &&
               (!w.both || (std::fabs(g.across - w.across) <= slack && std::fabs(g.thick - w.thick) <= slack));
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
inline void compare_file(const std::string & path, const char * usual, bool vertical, size_t least) {
  std::ifstream file(path);
  ASSERT_TRUE(file.good()) << path;
  std::vector<Table> tables;
  std::string sheet = usual;
  for (std::string line; std::getline(file, line);) {
    if (line[0] == '!') {
      sheet = line.substr(1);
    }
    else if (!line.empty() && line[0] != '#') {
      tables.push_back({line.substr(0, line.find('\t')), line.substr(line.find('\t') + 1)});
    }
  }
  ASSERT_GE(tables.size(), least);
  EXPECT_EQ(compare(tables, sheet, vertical, std::getenv("GLAY_REPORT") ? std::strtoul(std::getenv("GLAY_REPORT"), nullptr, 10) : 12), 0u) << "of " << tables.size();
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

// The rectangles of a page's elements by their ids.
inline std::string placed(const Page & page, Laid & laid) {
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

// How many allocations a page takes to lay out, which counts its work: no box is laid out without one.
inline double work(const std::string & body, const char * sheet) {
  Page page(body, sheet);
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
  GLAY_LayoutResult * res = nullptr;
  const GLAY_Environment env = viewport();
  EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  EXPECT_EQ(b.live, 0);
  return static_cast<double>(b.count);
}

} // namespace table_pages

#endif
