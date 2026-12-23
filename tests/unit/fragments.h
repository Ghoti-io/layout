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

// Boxes laid out in one fragmentainer after another until there is no break token, of any kind and size, which the test gives.

#ifndef GHOTI_IO_LAYOUT_TESTS_FRAGMENTS_H
#define GHOTI_IO_LAYOUT_TESTS_FRAGMENTS_H

#include "../recycler.h"
#include "../test_helpers.h"

#include "../../src/flow/break_internal.h"

extern "C" { // (box_internal.h has a flexible array member, which C++ has none of)
GLAY_BoxTree * glay__box_tree(const GLAY_Box * box);
void glay__box_tree_set_caching(GLAY_BoxTree * tree, bool caching);
uint64_t glay__box_resumes(const GLAY_Box * box);
}

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fragments {

const char * const kSheet = "body{font:20px/1 Ahem} #t{display:flow-root;width:100px} .m{contain:size}";

// Counts allocations, the measure of work here, and fails the `fail`th.
struct Counter {
  size_t count = 0, fail = SIZE_MAX, live = 0;
  GLAY_Allocator a{};
  Counter() {
    a.ctx = this;
    a.malloc_fn = [](void * c, size_t n) -> void * { return static_cast<Counter *>(c)->take(std::malloc(n ? n : 1)); };
    a.calloc_fn = [](void * c, size_t n, size_t m) -> void * {
      return static_cast<Counter *>(c)->take(std::calloc(n ? n : 1, m ? m : 1));
    };
    a.realloc_fn = [](void * c, void * p, size_t n) -> void * {
      Counter * k = static_cast<Counter *>(c);
      if (k->count++ == k->fail) {
        return nullptr;
      }
      k->live += p == nullptr;
      return std::realloc(p, n ? n : 1);
    };
    a.free_fn = [](void * c, void * p) {
      static_cast<Counter *>(c)->live -= p != nullptr;
      std::free(p);
    };
  }
  void * take(void * p) {
    if (count++ == fail) {
      std::free(p);
      return nullptr;
    }
    live++;
    return p;
  }
};

inline std::string px(int32_t raw) {
  std::ostringstream o;
  o.precision(12);
  o << raw / 64.0;
  return o.str();
}

// A page with the box `#t`, which is what is broken.
struct Flow {
  Page p;
  Context cx;
  GLAY_LayoutResult * whole = nullptr;
  const GLAY_Box * root = nullptr;
  explicit Flow(const std::string & body, const std::string & sheet = "", const std::string & style = "", const GLAY_Allocator * allocator = nullptr,
      uint32_t math_extensions = 0)
      : p("<div id=t style=\"" + style + "\">" + body + "</div>", std::string(kSheet) + sheet), cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, math_extensions, allocator ? allocator : recycled()) {
    refresh();
  }
  // Lay the page out, and find the box again: a change may have made the boxes anew.
  void refresh() {
    GLAY_Environment env = viewport();
    GLAY_Error e{};
    glay_layout_result_unref(whole);
    whole = nullptr;
    root = nullptr;
    EXPECT_EQ(glay_context_layout(cx.c, &env, &whole, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
    std::vector<const GLAY_Fragment *> todo;
    if (whole) {
      todo.push_back(glay_layout_result_fragment(whole));
    }
    while (!todo.empty() && !root) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      if (glay_fragment_box(f) && glay_box_node(glay_fragment_box(f)) == p.el("#t")) {
        root = glay_fragment_box(f);
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    EXPECT_NE(root, nullptr);
  }
  Flow(const Flow &) = delete;
  Flow & operator=(const Flow &) = delete;
  ~Flow() {
    glay_layout_result_unref(whole);
  }
  std::string id(const void * node) const {
    for (const char * n = kIds; *n; n++) {
      if (p.el((std::string("#") + *n).c_str()) == node) {
        return std::string(1, *n);
      }
    }
    return "";
  }
  static constexpr const char * kIds = "sabcdefpyzghqrw";
};

struct Broken {
  std::vector<GLAY_LayoutResult *> pieces;
  std::vector<std::string> refused;
  GLAY_Result result = GLAY_OK;
  std::string field, message;
  int back = 0; // fragmentainers laid out again to end at a better break
  int passes = 1; // layouts of the flow, or of its end, for positioned boxes that begin before where they are found
  Broken() = default;
  Broken(const Broken &) = delete;
  Broken & operator=(const Broken &) = delete;
  Broken(Broken && o) noexcept : pieces(std::move(o.pieces)), refused(std::move(o.refused)), result(o.result), field(o.field), message(o.message), back(o.back) {
    o.pieces.clear();
  }
  ~Broken() {
    for (GLAY_LayoutResult * r : pieces) {
      glay_layout_result_unref(r);
    }
  }
};

struct Rooms {
  std::function<int32_t(size_t)> high = [](size_t) { return 100 * 64; };
  GLAY_FragmentationKind kind = GLAY_FRAGMENTATION_COLUMN;
  uint8_t enclosing = 0;
  uint64_t most = 0; // `max_fragmentainers`, 0 the default
  const GLAY_Allocator * allocator = nullptr;
  int32_t wide = 100 * 64;
  std::function<int32_t(size_t)> width = nullptr;
  int32_t bar = 0; // the thickness of a scrollbar
  int32_t axis = -1; // GLAY_ConstraintSpace::character_axis, where it is not negative
  GLAY_LineGrid grid{}; // the line grid each starts in, if any
};

inline GLAY_ConstraintSpace space_of(int32_t wide) {
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  s.available_inline = {GLAY_SIZE_DEFINITE, glay_unit_from_raw(wide, nullptr)};
  s.percent_inline = s.fixed_inline = s.available_inline;
  return s;
}

inline Broken lay(const Flow & f, const Rooms & in = Rooms()) {
  GLAY_Environment env = viewport();
  env.scrollbar_thickness = glay_unit_from_raw(in.bar, nullptr);
  const GLAY_Allocator * const allocator = in.allocator ? in.allocator : recycled();
  Broken out;
  GLAY_Limits asked{}, limits{};
  asked.max_fragmentainers = in.most;
  EXPECT_EQ(glay_limits_resolve(&asked, &limits, nullptr), GLAY_OK);
  const GLAY_BreakToken * from = nullptr;
  std::unique_ptr<GLAY_PlacedBoxes, void (*)(GLAY_PlacedBoxes *)> placed(nullptr, glay__placed_unref);
  for (size_t i = 0;; i++) {
    GLAY_ConstraintSpace s = space_of(in.width ? in.width(i) : in.wide);
    s.placed = placed.get();
    GLAY_Error e{};
    GLAY_LayoutResult * r = nullptr;
    s.environment = &env;
    if (const void * around = glay_box_parent(f.root) ? glay_box_style(glay_box_parent(f.root)) : nullptr) {
      s.flow = gmark_css_computed_flow(static_cast<const GMARK_CSS_Computed_Style *>(around)); // a space is in the flow of the containing block
    }
    s.line_grid = in.grid;
    if (in.axis >= 0) {
      s.character_axis = {true, glay_unit_from_raw(in.axis, nullptr)};
    }
    out.result = in.kind == GLAY_FRAGMENTATION_NONE ? GLAY_OK
        : glay__fragmentainer_enter(&s, in.kind, glay_unit_from_raw(in.high(i), nullptr), in.enclosing, i, from, &limits, &e);
    if (out.result == GLAY_OK) {
      out.result = from ? glay_resume(f.root, &s, from, &limits, allocator, &r, &e) : glay_layout(f.root, &s, &limits, allocator, &r, &e);
    }
    if (out.result != GLAY_OK) {
      out.field = e.field ? e.field : e.message ? e.message : "";
      out.message = e.message ? e.message : "";
      return out;
    }
    if (GLAY_BreakPoint * better = in.kind == GLAY_FRAGMENTATION_NONE ? nullptr : glay__fragmentainer_better(r)) {
      GLAY_LayoutResult * first = r;
      s.stop_at = better;
      r = nullptr;
      out.result = from ? glay_resume(f.root, &s, from, &limits, allocator, &r, &e) : glay_layout(f.root, &s, &limits, allocator, &r, &e);
      glay_layout_result_unref(first);
      if (out.result != GLAY_OK) {
        out.field = e.field ? e.field : e.message ? e.message : "";
        out.message = e.message ? e.message : "";
        return out;
      }
      out.back++;
    }
    out.pieces.push_back(r);
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(r);
    for (size_t k = 0; k < o->refusal_count; k++) {
      std::string what = std::string(o->refusals[k].feature) + " " + o->refusals[k].step;
      if (std::find(out.refused.begin(), out.refused.end(), what) == out.refused.end()) {
        out.refused.push_back(what);
      }
    }
    from = glay_fragment_break_token(glay_layout_result_fragment(r));
    if (!from && in.kind != GLAY_FRAGMENTATION_NONE) {
      // A positioned box may begin in an earlier fragmentainer than the one that found where: from there it is all laid out again.
      size_t again = SIZE_MAX;
      GLAY_PlacedBoxes * all = placed.release();
      for (size_t k = 0; k < out.pieces.size() && out.result == GLAY_OK; k++) {
        out.result = glay__fragmentainer_placed(allocator ? allocator : glay_allocator_default(), out.pieces[k], k, &all, &again, &e);
      }
      placed.reset(all);
      if (out.result != GLAY_OK) {
        out.message = e.message ? e.message : "";
        return out;
      }
      if (again != SIZE_MAX) {
        for (; out.pieces.size() > again; out.pieces.pop_back()) {
          glay_layout_result_unref(out.pieces.back());
        }
        from = again ? glay_fragment_break_token(glay_layout_result_fragment(out.pieces.back())) : nullptr;
        i = again - 1;
        out.passes++;
        continue;
      }
    }
    if (!from) {
      return out;
    }
    if (i > 5000) {
      ADD_FAILURE() << "no end";
      return out;
    }
  }
}

// Every element's rectangles, as `fragmentainer:start+height`, in the order `kIds` has them.
inline std::map<std::string, std::string> rects(const Flow & f, const Broken & b) {
  std::map<std::string, std::string> out;
  std::map<const void *, std::string> ids;
  for (const char * n = Flow::kIds; *n; n++) {
    if (const void * el = f.p.el((std::string("#") + *n).c_str())) {
      ids[el] = std::string(1, *n);
    }
  }
  for (size_t i = 0; i < b.pieces.size(); i++) {
    std::vector<std::pair<const GLAY_Fragment *, int32_t>> todo{{glay_layout_result_fragment(b.pieces[i]), 0}};
    while (!todo.empty()) {
      auto [g, y] = todo.back();
      todo.pop_back();
      auto it = glay_fragment_box(g) ? ids.find(glay_box_node(glay_fragment_box(g))) : ids.end();
      if (it != ids.end()) {
        std::string & s = out[it->second];
        s += (s.empty() ? "" : " ") + std::to_string(i) + ":" + px(y) + "+" + px(glay_unit_to_raw(glay_fragment_size(g).block_size));
      }
      for (size_t k = 0; k < glay_fragment_child_count(g); k++) {
        todo.push_back({glay_fragment_child(g, k), y + glay_unit_to_raw(glay_fragment_child_offset(g, k).block_offset)});
      }
    }
  }
  return out;
}

// In the order of `like`, which is written the same way.
inline std::string shown(const Flow & f, const Broken & b, const std::string & like) {
  auto all = rects(f, b);
  std::string out;
  std::istringstream in(like);
  std::string word;
  bool first = true;
  while (in >> word) {
    if (first) {
      out += (out.empty() ? "" : " | ") + word + " " + all[word];
    }
    first = word == "|";
  }
  return out;
}

// Where each box that `like` names is, as `fragmentainer:start+height`. A table's is its wrapper box's.
inline std::string places_of(const Flow & f, const Broken & b, const std::string & like) {
  std::map<const void *, std::string> ids;
  std::map<std::string, std::string> at;
  std::vector<std::string> names;
  std::istringstream in(like);
  for (std::string word; in >> word;) {
    if (names.empty() || names.back().empty()) {
      if (names.empty()) {
        names.emplace_back();
      }
      names.back() = word;
      ids[f.p.el(("#" + word).c_str())] = word;
    }
    else if (word == "|") {
      names.emplace_back();
    }
  }
  for (size_t i = 0; i < b.pieces.size(); i++) {
    struct At { const GLAY_Fragment * f; int32_t y; const void * parent; };
    std::vector<At> todo{{glay_layout_result_fragment(b.pieces[i]), 0, nullptr}};
    while (!todo.empty()) {
      const At g = todo.back();
      todo.pop_back();
      const void * node = glay_fragment_box(g.f) ? glay_box_node(glay_fragment_box(g.f)) : nullptr;
      auto it = node && node != g.parent ? ids.find(node) : ids.end();
      if (it != ids.end()) {
        std::string & s = at[it->second];
        const GMARK_CSS_Flow * flow = glay_fragment_flow(g.f);
        const GLAY_LogicalSize size = glay_fragment_size(g.f);
        s += (s.empty() ? "" : " ") + std::to_string(i) + ":" + px(g.y) + "+" +
            px(glay_unit_to_raw(flow->writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB ? size.block_size : size.inline_size));
      }
      for (size_t k = 0; k < glay_fragment_child_count(g.f); k++) {
        todo.push_back({glay_fragment_child(g.f, k), g.y + glay_unit_to_raw(glay_fragment_child_offset(g.f, k).block_offset), node});
      }
    }
  }
  std::string out;
  for (const std::string & n : names) {
    out += (out.empty() ? "" : " | ") + n + " " + at[n];
  }
  return out;
}

// How many boxes were laid out from a break token to lay `body` out in columns `high` px high, and in how many columns.
struct Resumes {
  uint64_t layouts;
  size_t columns;
};

inline Resumes resumes_of(const std::string & body, const std::string & css, int32_t high) {
  Flow f(body, css);
  Rooms in;
  in.high = [high](size_t) { return high * 64; };
  glay__box_tree_set_caching(glay__box_tree(f.root), true);
  const Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_OK) << b.field;
  EXPECT_TRUE(b.refused.empty()) << b.refused[0];
  return {glay__box_resumes(f.root), b.pieces.size()};
}

inline Rooms high_of(int32_t raw) {
  Rooms s;
  s.high = [raw](size_t) { return raw; };
  return s;
}

inline const GLAY_BreakToken * token_of(const Broken & b, size_t i) {
  return glay_fragment_break_token(glay_layout_result_fragment(b.pieces.at(i)));
}

inline std::string times(const std::string & s, size_t n) {
  std::string out;
  while (n--) {
    out += s;
  }
  return out;
}

// Ten boxes, each with a class list and a text of its own, of what a block container that breaks may have.
struct Parts {
  std::string cls[10], text[10];
  static std::string a_class(std::mt19937 & rng) {
    static const char * const classes[] = {"", "h", "hh", "mh", "xh", "b", "p", "m", "m1", "av", "bb", "ab", "fr", "cl b", "cl p", "lc", "lc xh",
        "ac hh", "tf", "il", "bk"};
    return classes[rng() % (sizeof classes / sizeof *classes)];
  }
  static std::string a_text(std::mt19937 & rng) {
    static const char * const words[] = {"X", "XX XX", "XX XXX XX X XX XXX XX X XX XXX XX X", "XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX"};
    return words[rng() % (sizeof words / sizeof *words)];
  }
  static std::string sheet() {
    return ".h{height:35px} .hh{height:170px} .mh{min-height:120px} .xh{max-height:90px} .b{border:5px solid} .p{padding:8px 0}"
           ".m{margin:12px 0} .m1{margin-top:-9px} .av{break-inside:avoid} .bb{break-before:avoid} .ab{break-after:column} .fr{display:flow-root}"
           ".cl{box-decoration-break:clone} .lc{continue:collapse;max-lines:7} .ac{align-content:end} .tf{text-fit:grow} .bk{orphans:1;widows:4}"
           ".il::first-letter{initial-letter:3}";
  }
  explicit Parts(std::mt19937 & rng) {
    for (int i = 0; i < 10; i++) {
      cls[i] = a_class(rng);
      text[i] = a_text(rng);
    }
  }
  std::string body() const {
    const char * const ids = "sabcdefpyz";
    const int parent[10] = {-1, 0, 0, 2, -1, 4, 4, -1, 7, -1};
    std::function<std::string(int)> box = [&](int i) {
      std::string out = std::string("<div id=") + ids[i] + " class=\"" + cls[i] + "\">" + text[i];
      for (int k = i + 1; k < 10; k++) {
        if (parent[k] == i) {
          out += box(k);
        }
      }
      return out + "</div>";
    };
    std::string out;
    for (int i = 0; i < 10; i++) {
      if (parent[i] < 0) {
        out += box(i);
      }
    }
    return out;
  }
};

// Lay `body` out in columns of 100px with each allocation of each layout of a fragment failing in turn, and go on from the same token
// after it: nothing is left behind, and `read` finds `want` in the end. The layouts are those of lay(), a second time through among them.
inline void fail_each(const std::string & body, const std::function<std::string(const Flow &, const Broken &)> & read, const std::string & want) {
  static const GLAY_Environment env = viewport();
  GLAY_Limits limits{};
  ASSERT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
  size_t layouts = 1;
  for (size_t i = 0; i < layouts; i++) {
    size_t failed = 0;
    bool reached = true;
    for (size_t at = 0; reached; at++) {
      Counter c;
      {
        Flow f(body, "", "", &c.a); // new boxes, which keep nothing yet; and what a context keeps is of its own allocator
        Broken all;
        std::vector<GLAY_LayoutResult *> & laid = all.pieces;
        std::unique_ptr<GLAY_PlacedBoxes, void (*)(GLAY_PlacedBoxes *)> placed(nullptr, glay__placed_unref);
        auto ask = [&](GLAY_LayoutResult ** r) {
          GLAY_Error e{};
          GLAY_ConstraintSpace s = space_of(100 * 64);
          const GLAY_BreakToken * from = laid.empty() ? nullptr : glay_fragment_break_token(glay_layout_result_fragment(laid.back()));
          s.environment = &env;
          s.placed = placed.get();
          EXPECT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(100 * 64, nullptr), 0, laid.size(), from, &limits, &e),
              GLAY_OK);
          return from ? glay_resume(f.root, &s, from, &limits, &c.a, r, &e) : glay_layout(f.root, &s, &limits, &c.a, r, &e);
        };
        size_t n = 0;
        for (bool more = true; more; n++) {
          GLAY_LayoutResult * r = nullptr;
          const size_t from = c.count;
          c.fail = n == i ? from + at : SIZE_MAX;
          GLAY_Result got = ask(&r);
          c.fail = SIZE_MAX;
          if (n == i) {
            reached = c.count > from + at;
          }
          if (got != GLAY_OK) {
            ASSERT_EQ(n, i) << at;
            EXPECT_EQ(got, GLAY_ERR_OOM) << i << " " << at;
            EXPECT_EQ(r, nullptr);
            failed++;
            got = ask(&r); // the same token again
          }
          ASSERT_EQ(got, GLAY_OK) << i << " " << at;
          laid.push_back(r);
          more = glay_fragment_break_token(glay_layout_result_fragment(r)) != nullptr;
          if (!more) {
            size_t again = SIZE_MAX;
            GLAY_Error e{};
            GLAY_PlacedBoxes * known = placed.release();
            for (size_t k = 0; k < laid.size() && got == GLAY_OK; k++) {
              got = glay__fragmentainer_placed(&c.a, laid[k], k, &known, &again, &e);
            }
            placed.reset(known);
            ASSERT_EQ(got, GLAY_OK) << i << " " << at;
            for (more = again != SIZE_MAX; more && laid.size() > again; laid.pop_back()) {
              glay_layout_result_unref(laid.back());
            }
          }
        }
        EXPECT_EQ(read(f, all), want) << i << " " << at;
        layouts = n;
      }
      EXPECT_EQ(c.live, 0u) << i << " " << at;
    }
    EXPECT_GT(failed, 0u) << i;
  }
}

}  // namespace fragments

#endif
