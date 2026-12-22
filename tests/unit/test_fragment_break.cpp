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

// Block boxes broken across fragmentainers (CSS Fragmentation 3 and 4; design.md section 16). Nothing in the library makes a
// fragmentainer yet, so the test does: it lays a box out in one after another until there is no break token.

#include "../test_helpers.h"

#include "../../src/flow/break_internal.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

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

std::string px(int32_t raw) {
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
  explicit Flow(const std::string & body, const std::string & sheet = "", const std::string & style = "")
      : p("<div id=t style=\"" + style + "\">" + body + "</div>", std::string(kSheet) + sheet), cx(p) {
    GLAY_Environment env = viewport();
    GLAY_Error e{};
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
  static constexpr const char * kIds = "sabcdefpyz";
};

struct Broken {
  std::vector<GLAY_LayoutResult *> pieces;
  std::vector<std::string> refused;
  GLAY_Result result = GLAY_OK;
  std::string field;
  Broken() = default;
  Broken(const Broken &) = delete;
  Broken & operator=(const Broken &) = delete;
  Broken(Broken && o) noexcept : pieces(std::move(o.pieces)), refused(std::move(o.refused)), result(o.result), field(o.field) {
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
};

GLAY_ConstraintSpace space_of(int32_t wide) {
  GLAY_ConstraintSpace s;
  glay_space_init(&s);
  s.available_inline = {GLAY_SIZE_DEFINITE, glay_unit_from_raw(wide, nullptr)};
  s.percent_inline = s.fixed_inline = s.available_inline;
  return s;
}

Broken lay(const Flow & f, const Rooms & in = Rooms()) {
  static const GLAY_Environment env = viewport();
  Broken out;
  GLAY_Limits asked{}, limits{};
  asked.max_fragmentainers = in.most;
  EXPECT_EQ(glay_limits_resolve(&asked, &limits, nullptr), GLAY_OK);
  const GLAY_BreakToken * from = nullptr;
  for (size_t i = 0;; i++) {
    GLAY_ConstraintSpace s = space_of(in.width ? in.width(i) : in.wide);
    GLAY_Error e{};
    GLAY_LayoutResult * r = nullptr;
    s.environment = &env;
    out.result = in.kind == GLAY_FRAGMENTATION_NONE ? GLAY_OK
        : glay__fragmentainer_enter(&s, in.kind, glay_unit_from_raw(in.high(i), nullptr), in.enclosing, i, from, &limits, &e);
    if (out.result == GLAY_OK) {
      out.result = from ? glay_resume(f.root, &s, from, &limits, in.allocator, &r, &e) : glay_layout(f.root, &s, &limits, in.allocator, &r, &e);
    }
    if (out.result != GLAY_OK) {
      out.field = e.field ? e.field : e.message ? e.message : "";
      return out;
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
std::map<std::string, std::string> rects(const Flow & f, const Broken & b) {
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
std::string shown(const Flow & f, const Broken & b, const std::string & like) {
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

struct Probe {
  const char * name, * body, * want;
};

// What Chromium lays out in columns 100px wide and high, which is the text where the browsers differ. Boxes of class
// `m` are monolithic. The `#t` of its page is the multi-column container.
const Probe kProbes[] = {
    {"pulled up to the start, border-top 10, kid 100",
     R"(<div id=s class=m style="height:20px;"></div><div id=d style="margin-top:-20px;border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+20 | d 0:0+100 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"pulled up to 5 under it",
     R"(<div id=s class=m style="height:20px;"></div><div id=d style="margin-top:-15px;border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+20 | d 1:0+100 2:0+100 | a 2:0+100 | z 3:0+10"},
    {"kid as tall as the column under a border-top 10",
     R"(<div id=d style="border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"the same 60 down",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="border-top:10px solid"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 1:0+100 2:0+100 | a 2:0+100 | z 3:0+10"},
    {"padding-top 60 after 20, kid 50",
     R"(<div id=s class=m style="height:20px;"></div><div id=d style="padding-top:60px"><div id=a class=m style="height:50px;"></div></div>)",
     "s 0:0+20 | d 1:0+100 2:0+50 | a 2:0+50"},
    {"padding-top 60 at start, kid 50",
     R"(<div id=d style="padding-top:60px"><div id=a class=m style="height:50px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+50 | a 1:0+50 | z 1:50+10"},
    {"padding-bottom 40 past the end after kid 10",
     R"(<div id=s class=m style="height:80px;"></div><div id=d style="padding-bottom:40px"><div id=a class=m style="height:10px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | d 1:0+50 | a 1:0+10 | z 1:50+10"},
    {"padding-bottom 20, kid fills column",
     R"(<div id=d style="padding-bottom:20px"><div id=a class=m style="height:100px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+20 | a 0:0+100 | z 1:20+10"},
    {"empty box 150 high at 60",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:150px"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+40 1:0+100 2:0+10 | z 2:10+10"},
    {"empty box with border 20s and height 100 at 60",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:100px;border:20px solid"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+40 1:0+100 | z 2:0+10"},
    {"empty box with padding-top 150",
     R"(<div id=d style="padding-top:150px"></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+150 | z 1:0+10"},
    {"height 50 with kids 40x4, sibling after",
     R"(<div id=d style="height:50px"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div><div id=z class=m style="height:10px;"></div><div id=y class=m style="height:90px;"></div>)",
     "d 0:0+50 1:0+0 | a 0:0+40 | b 0:40+40 | c 1:0+40 | e 1:40+40 | z 0:50+10 | y 1:0+90"},
    {"max-height 50 the same",
     R"(<div id=d style="max-height:50px"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div><div id=e class=m style="height:40px;"></div></div><div id=z class=m style="height:10px;"></div><div id=y class=m style="height:90px;"></div>)",
     "d 0:0+50 1:0+0 | a 0:0+40 | b 0:40+40 | c 1:0+40 | e 1:40+40 | z 0:50+10 | y 1:0+90"},
    {"height 50 in a parent with a border",
     R"(<div id=p style="border-bottom:5px solid"><div id=d style="height:50px"><div id=a class=m style="height:40px;"></div><div id=b class=m style="height:40px;"></div><div id=c class=m style="height:40px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "p 0:0+55 1:0+0 | d 0:0+50 1:0+0 | a 0:0+40 | b 0:40+40 | c 1:0+40 | z 0:55+10"},
    {"min-height 150, kids 60 60",
     R"(<div id=d style="min-height:150px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+60 | a 0:0+60 | b 1:0+60 | z 1:60+10"},
    {"height 150, kids 60 60 (gap is progress)",
     R"(<div id=d style="height:150px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+50 | a 0:0+60 | b 1:0+60 | z 1:50+10"},
    {"height 110, kids 60 60",
     R"(<div id=d style="height:110px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+10 | a 0:0+60 | b 1:0+60 | z 1:10+10"},
    {"height 100, kids 60 60",
     R"(<div id=d style="height:100px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+0 | a 0:0+60 | b 1:0+60 | z 1:0+10"},
    {"zero-high at the exact end",
     R"(<div id=a class=m style="height:100px;"></div><div id=d></div><div id=e></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+100 | d 0:100+0 | e 0:100+0 | z 1:0+10"},
    {"zero-high after an overflow",
     R"(<div id=a class=m style="height:130px;"></div><div id=d></div><div id=e></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+130 | d 1:0+0 | e 1:0+0 | z 1:0+10"},
    {"sibling after an overflow",
     R"(<div id=a class=m style="height:130px;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+130 | z 1:0+10"},
    {"nested first kids, none fits",
     R"(<div id=s class=m style="height:60px;"></div><div id=c><div id=d><div id=a class=m style="height:50px;"></div></div></div>)",
     "s 0:0+60 | c 1:0+50 | d 1:0+50 | a 1:0+50"},
    {"kid after an empty one",
     R"(<div id=s class=m style="height:60px;"></div><div id=d><div id=e></div><div id=a class=m style="height:50px;"></div></div>)",
     "s 0:0+60 | d 0:60+40 1:0+50 | e 0:60+0 | a 1:0+50"},
    {"kid after an empty one with margin 10",
     R"(<div id=s class=m style="height:60px;"></div><div id=d><div id=e style="margin-top:10px"></div><div id=a class=m style="height:50px;"></div></div>)",
     "s 0:0+60 | d 0:70+30 1:0+50 | e 0:70+0 | a 1:0+50"},
    {"zero kid then height",
     R"(<div id=s class=m style="height:100px;"></div><div id=d style="height:30px"></div>)",
     "s 0:0+100 | d 1:0+30"},
    {"forced before b",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div>)",
     "a 0:0+20 | b 1:0+20"},
    {"forced after a",
     R"(<div id=a class=m style="height:20px;break-after:column;"></div><div id=b class=m style="height:20px;"></div>)",
     "a 0:0+20 | b 1:0+20"},
    {"forced after a and before b: one break",
     R"(<div id=a class=m style="height:20px;break-after:column;"></div><div id=b class=m style="height:20px;break-before:column;"></div>)",
     "a 0:0+20 | b 1:0+20"},
    {"forced on the first kid of the column",
     R"(<div id=a class=m style="height:20px;break-before:column;"></div><div id=b class=m style="height:20px;"></div>)",
     "a 0:0+20 | b 0:20+20"},
    {"forced on the last kid",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-after:column;"></div>)",
     "a 0:0+20 | b 0:20+20"},
    {"first kid of d",
     R"(<div id=a class=m style="height:20px;"></div><div id=d><div id=b class=m style="height:20px;break-before:column;"></div></div>)",
     "a 0:0+20 | d 1:0+20 | b 1:0+20"},
    {"first kid of d, d has border and padding",
     R"(<div id=a class=m style="height:20px;"></div><div id=d style="border:5px solid;padding:5px"><div id=b class=m style="height:20px;break-before:column;"></div></div>)",
     "a 0:0+20 | d 1:0+40 | b 1:10+20"},
    {"first kid of first kid",
     R"(<div id=a class=m style="height:20px;"></div><div id=c><div id=d><div id=b class=m style="height:20px;break-before:column;"></div></div></div>)",
     "a 0:0+20 | c 1:0+20 | d 1:0+20 | b 1:0+20"},
    {"last kid of d, z after",
     R"(<div id=d><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-after:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+40 | a 0:0+20 | b 0:20+20 | z 1:0+10"},
    {"last of d with height 80",
     R"(<div id=d style="height:80px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-after:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+80 | a 0:0+20 | b 0:20+20 | z 1:0+10"},
    {"forced inside height 30, z after",
     R"(<div id=d style="height:30px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+30 1:0+0 | a 0:0+20 | b 1:0+20 | z 0:30+10"},
    {"forced inside height 80, z after",
     R"(<div id=d style="height:80px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+80 1:0+0 | a 0:0+20 | b 1:0+20 | z 0:80+10"},
    {"empty box forced before",
     R"(<div id=a class=m style="height:20px;"></div><div id=e style="break-before:column;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+20 | e 1:0+0 | z 1:0+10"},
    {"empty box forced after",
     R"(<div id=a class=m style="height:20px;"></div><div id=e style="break-after:column;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+20 | e 0:20+0 | z 1:0+10"},
    {"empty box forced both",
     R"(<div id=a class=m style="height:20px;"></div><div id=e style="break-before:column;break-after:column;"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+20 | e 1:0+0 | z 2:0+10"},
    {"page in a column on screen; `always`, which Chromium does not know",
     R"(<div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:page"></div><div id=z class=m style="height:10px;break-before:always"></div>)",
     "a 0:0+20 | b 0:20+20 | z 1:0+10"},
    {"margin after forced",
     R"(<div id=a class=m style="height:20px;margin-bottom:15px"></div><div id=b class=m style="height:20px;break-before:column;margin-top:25px"></div>)",
     "a 0:0+20 | b 1:25+20"},
    {"margins through d after forced",
     R"(<div id=a class=m style="height:20px;"></div><div id=d style="margin-top:10px"><div id=b class=m style="height:20px;break-before:column;margin-top:25px"></div></div>)",
     "a 0:0+20 | d 1:25+20 | b 1:25+20"},
    {"margins after forced after",
     R"(<div id=a class=m style="height:20px;break-after:column;"></div><div id=d style="margin-top:10px"><div id=b class=m style="height:20px;margin-top:25px"></div></div>)",
     "a 0:0+20 | d 1:25+20 | b 1:25+20"},
    {"margin before unforced",
     R"(<div id=a class=m style="height:80px;"></div><div id=b class=m style="height:40px;margin-top:25px"></div>)",
     "a 0:0+80 | b 1:0+40"},
    {"margins through d at unforced",
     R"(<div id=a class=m style="height:80px;"></div><div id=d style="margin-top:10px"><div id=b class=m style="height:40px;margin-top:25px"></div></div>)",
     "a 0:0+80 | d 1:0+40 | b 1:0+40"},
    {"margin larger than the rest",
     R"(<div id=a class=m style="height:80px;margin-bottom:50px"></div><div id=b class=m style="height:40px;"></div>)",
     "a 0:0+80 | b 1:0+40"},
    {"margin larger than the rest, zero box",
     R"(<div id=a class=m style="height:80px;margin-bottom:50px"></div><div id=e></div><div id=b class=m style="height:40px;"></div>)",
     "a 0:0+80 | e 1:0+0 | b 1:0+40"},
    {"margin fills exactly",
     R"(<div id=a class=m style="height:80px;margin-bottom:20px"></div><div id=b class=m style="height:40px;"></div>)",
     "a 0:0+80 | b 1:0+40"},
    {"empty box with margins then kid, unforced",
     R"(<div id=a class=m style="height:90px;"></div><div id=e style="margin:15px 0"></div><div id=b class=m style="height:40px;margin-top:20px"></div>)",
     "a 0:0+90 | e 1:0+0 | b 1:0+40"},
    {"empty margined box after break",
     R"(<div id=a class=m style="height:100px;"></div><div id=e style="margin:15px 0"></div><div id=b class=m style="height:40px;margin-top:20px"></div>)",
     "a 0:0+100 | e 1:0+0 | b 1:0+40"},
    {"last margin of d over the end, z after",
     R"(<div id=d><div id=a class=m style="height:80px;margin-bottom:50px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+80 | a 0:0+80 | z 1:0+10"},
    {"last margin of d inside its border, z after",
     R"(<div id=d style="border-bottom:5px solid"><div id=a class=m style="height:80px;margin-bottom:50px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+5 | a 0:0+80 | z 1:5+10"},
    {"first kid with margin 50 moves d, kid not fitting",
     R"(<div id=a class=m style="height:20px;"></div><div id=d><div id=b class=m style="height:40px;margin-top:50px"></div></div>)",
     "a 0:0+20 | d 1:0+40 | b 1:0+40"},
    {"negative margin after break",
     R"(<div id=a class=m style="height:100px;"></div><div id=b class=m style="height:40px;margin-top:-10px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+100 | b 1:0+40 | z 1:40+10"},
    {"negative margin pulls back in",
     R"(<div id=a class=m style="height:110px;"></div><div id=b class=m style="height:5px;margin-top:-20px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+110 | b 0:90+5 | z 1:0+10"},
    {"orphan padding: d pads 30 at end, kid 60, z",
     R"(<div id=d style="padding-bottom:30px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:20px;"></div>)",
     "d 0:0+90 | a 0:0+60 | z 1:0+20"},
    {"relative kid over a break",
     R"(<div id=a class=m style="height:60px;"></div><div id=d style="height:80px;position:relative;top:10px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+60 | d 0:70+40 1:10+40 | z 1:40+10"},
    {"flow-root broken",
     R"(<div id=a class=m style="height:60px;"></div><div id=d style="display:flow-root;margin-top:10px"><div id=b class=m style="height:20px;"></div><div id=c class=m style="height:20px;margin-bottom:15px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+60 | d 0:70+30 1:0+35 | b 0:70+20 | c 1:0+20 | z 1:35+10"},
    {"percentage kid of a broken box",
     R"(<div id=a class=m style="height:60px;"></div><div id=d style="height:80px"><div id=b class=m style="height:0px;height:50%"></div><div id=c class=m style="height:0px;height:50%"></div></div><div id=z class=m style="height:10px;"></div>)",
     "a 0:0+60 | d 0:60+40 1:0+40 | b 0:60+40 | c 1:0+40 | z 1:40+10"},
    {"margin 25 on a full-column first kid",
     R"(<div id=a class=m style="height:100px;margin-top:25px"></div><div id=z class=m style="height:10px;"></div>)",
     "a 1:0+100 | z 2:0+10"},
    {"forced, margin 25, full column",
     R"(<div id=s class=m style="height:10px;"></div><div id=a class=m style="height:100px;break-before:column;margin-top:25px"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+10 | a 2:0+100 | z 3:0+10"},
    {"border 10 > plain > full column",
     R"(<div id=d style="border-top:10px solid"><div id=e><div id=a class=m style="height:100px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+100 | e 0:10+90 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"at 60: height 30, border-bottom 20, empty",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:30px;border-bottom:20px solid"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+30 1:0+20 | z 1:20+10"},
    {"at 60: height 30, border-bottom 20, kid 30",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:30px;border-bottom:20px solid"><div id=a class=m style="height:30px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 1:0+50 | a 1:0+30 | z 1:50+10"},
    {"at 60: height 30, border-bottom 20, kid 10",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:30px;border-bottom:20px solid"><div id=a class=m style="height:10px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+30 1:0+20 | a 0:60+10 | z 1:20+10"},
    {"at 60: height 38, border-bottom 20, empty",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="height:38px;border-bottom:20px solid"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+38 1:0+20 | z 1:20+10"},
    {"kid 50, padding-bottom 170",
     R"(<div id=d style="padding-bottom:170px"><div id=a class=m style="height:50px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+50 1:0+170 | a 0:0+50 | z 2:0+10"},
    {"empty then 110",
     R"(<div id=e></div><div id=a class=m style="height:110px;"></div><div id=z class=m style="height:10px;"></div>)",
     "e 0:0+0 | a 0:0+110 | z 1:0+10"},
    {"d > empty then 110, at 50",
     R"(<div id=s class=m style="height:50px;"></div><div id=d><div id=e></div><div id=a class=m style="height:110px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+50 | d 0:50+50 1:0+110 | e 0:50+0 | a 1:0+110 | z 2:0+10"},
    {"border-top 20 at 90, height 50",
     R"(<div id=s class=m style="height:90px;"></div><div id=d style="border-top:20px solid;height:50px"></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+90 | d 1:0+70 | z 1:70+10"},
    {"border-top 120 height 30",
     R"(<div id=d style="border-top:120px solid;height:30px"></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+120 1:0+30 | z 1:30+10"},
    {"border-top 120 kid 30",
     R"(<div id=d style="border-top:120px solid"><div id=a class=m style="height:30px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+120 1:0+30 | a 1:0+30 | z 1:30+10"},
    {"border-top 10 at exact 90, kid 30",
     R"(<div id=s class=m style="height:90px;"></div><div id=d style="border-top:10px solid"><div id=a class=m style="height:30px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+90 | d 1:0+40 | a 1:10+30 | z 1:40+10"},
    {"nested ended boxes",
     R"(<div id=c style="height:40px"><div id=d style="height:20px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div><div id=e class=m style="height:60px;"></div></div><div id=f class=m style="height:70px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "c 0:0+40 1:0+0 2:0+0 | d 0:0+20 1:0+0 2:0+0 | a 0:0+60 | b 1:0+60 | e 2:0+60 | f 0:20+70 | z 0:40+10"},
    {"two overflowing boxes side by side in flow",
     R"(<div id=c style="height:20px"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=d style="height:20px"><div id=e class=m style="height:70px;"></div><div id=f class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "c 0:0+20 1:0+0 | a 0:0+60 | b 1:0+60 | d 0:20+20 1:0+0 | e 0:20+70 | f 1:0+60 | z 0:40+10"},
    {"overflow past the end, all fits before",
     R"(<div id=s class=m style="height:90px;"></div><div id=c style="height:10px"><div id=a class=m style="height:10px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+90 | c 0:90+10 1:0+0 | a 0:90+10 | b 1:0+60 | z 1:0+10"},
    {"overflow kid not fitting beside the end",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | a 0:80+60 | z 0:90+10"},
    {"height 0 with kid not fitting",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:0"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+0 | a 0:80+60 | z 0:80+10"},
    {"height 10, kid not first",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=y class=m style="height:5px;"></div><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | y 0:80+5 | a 1:0+60 | z 0:90+10"},
    {"margin-bottom in flow-root over the end",
     R"(<div id=d style="display:flow-root"><div id=a class=m style="height:80px;margin-bottom:50px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 | a 0:0+80 | z 1:0+10"},
    {"min-height 60 at 60, kid 10",
     R"(<div id=s class=m style="height:60px;"></div><div id=d style="min-height:60px"><div id=a class=m style="height:10px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+60 | d 0:60+40 1:0+20 | a 0:60+10 | z 1:20+10"},
    {"forced after border in d first kid alone",
     R"(<div id=d style="border-top:10px solid"><div id=a class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+30 | a 0:10+20 | z 0:30+10"},
    {"height 10 > plain > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e><div id=a class=m style="height:60px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | e 0:80+60 | a 0:80+60 | z 0:90+10"},
    {"height 10 > plain > plain > 60, then more",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e><div id=f><div id=a class=m style="height:60px;"></div></div><div id=b class=m style="height:10px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | e 0:80+60 1:0+10 | f 0:80+60 | a 0:80+60 | b 1:0+10 | z 0:90+10"},
    {"height 10 > plain with border > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e style="border-top:5px solid"><div id=a class=m style="height:60px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | e 0:80+65 | a 0:85+60 | z 0:90+10"},
    {"height 10 at 80 with border 5, kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px;border-top:5px solid"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+15 | a 0:85+60 | z 1:0+10"},
    {"height 10 at 80, kid with margin 10",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px;border-top:5px solid"><div id=a class=m style="height:60px;margin-top:10px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+15 | a 0:95+60 | z 1:0+10"},
    {"max-height 10 at 80, kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="max-height:10px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | a 0:80+60 | z 0:90+10"},
    {"height 10 at 80 > height 5 > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e style="height:5px"><div id=a class=m style="height:60px;"></div></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | e 0:80+5 | a 0:80+60 | b 1:0+60 | z 0:90+10"},
    {"height 30 at 80 (breaks), kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:30px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 1:0+30 | a 1:0+60 | z 1:30+10"},
    {"height 20 at 80 (fits exactly), kid 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:20px"><div id=a class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+20 | a 0:80+60 | z 1:0+10"},
    {"plain > height 10 > 60",
     R"(<div id=s class=m style="height:80px;"></div><div id=e><div id=c style="height:10px"><div id=a class=m style="height:60px;"></div></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | e 0:80+10 | c 0:80+10 | a 0:80+60 | z 0:90+10"},
    {"height 10 at 80, kid 120",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=a class=m style="height:120px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 | a 0:80+120 | z 0:90+10"},
    {"d holds 130 then more",
     R"(<div id=d><div id=a class=m style="height:130px;"></div><div id=b class=m style="height:20px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+20 | a 0:0+130 | b 1:0+20 | z 1:20+10"},
    {"d height 200 holds 130 then more",
     R"(<div id=d style="height:200px"><div id=a class=m style="height:130px;"></div><div id=b class=m style="height:20px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+70 | a 0:0+130 | b 1:0+20 | z 1:70+10"},
    {"d height 200 holds 130 alone",
     R"(<div id=d style="height:200px"><div id=a class=m style="height:130px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+70 | a 0:0+130 | z 1:70+10"},
    {"d with border-bottom 20 holds 130",
     R"(<div id=d style="border-bottom:20px solid"><div id=a class=m style="height:130px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+20 | a 0:0+130 | z 1:20+10"},
    {"d height 130 border-bottom 20 holds 130",
     R"(<div id=d style="border-bottom:20px solid;height:130px"><div id=a class=m style="height:130px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+130 1:0+20 | a 0:0+130 | z 1:20+10"},
    {"d plain, margin 25, full column",
     R"(<div id=d><div id=a class=m style="height:100px;margin-top:25px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:25+75 1:0+100 | a 1:0+100 | z 2:0+10"},
    {"min-height 200, forced",
     R"(<div id=d style="min-height:200px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+100 | a 0:0+20 | b 1:0+20 | z 2:0+10"},
    {"max-height 150, forced twice",
     R"(<div id=d style="max-height:150px"><div id=a class=m style="height:20px;"></div><div id=b class=m style="height:20px;break-before:column;"></div><div id=c class=m style="height:20px;break-before:column;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+50 2:0+0 | a 0:0+20 | b 1:0+20 | c 2:0+20 | z 1:50+10"},
    {"border both, auto, 60 60",
     R"(<div id=d style="border:10px solid"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+70 | a 0:10+60 | b 1:0+60 | z 1:70+10"},
    {"height 120 border 10 border-box, 60 60",
     R"(<div id=d style="border:10px solid;height:120px;box-sizing:border-box"><div id=a class=m style="height:60px;"></div><div id=b class=m style="height:60px;"></div></div><div id=z class=m style="height:10px;"></div>)",
     "d 0:0+100 1:0+20 | a 0:10+60 | b 1:0+60 | z 1:20+10"},
    {"empty height 60 in height 10 at 80",
     R"(<div id=s class=m style="height:80px;"></div><div id=c style="height:10px"><div id=e style="height:60px"></div></div><div id=z class=m style="height:10px;"></div>)",
     "s 0:0+80 | c 0:80+10 1:0+0 | e 0:80+20 1:0+40 | z 0:90+10"},
    {"forced, d ends exactly",
     R"(<div id=d><div id=a class=m style="height:100px;"></div></div><div id=b class=m style="height:20px;break-before:column;"></div>)",
     "d 0:0+100 | a 0:0+100 | b 1:0+20"},
};

// Where a box's end edges have no room after several children, the break goes back to between the last two (Chromium). Nothing
// goes back into a box yet (7.B3): the break is before the box, as Firefox has it.
TEST(FragmentBreak, EndEdgesWithNoRoomMoveTheBox) {
  Flow f(R"(<div id=s class=m style="height:60px"></div><div id=d style="border-bottom:20px solid"><div id=a class=m
      style="height:20px"></div><div id=b class=m style="height:10px"></div></div><div id=z class=m style="height:10px"></div>)");
  Broken b = lay(f);
  const char * want = "s 0:0+60 | d 1:0+50 | a 1:0+20 | b 1:20+10 | z 1:50+10";
  EXPECT_EQ(shown(f, b, want), want);
  // A box that has begun before cannot be moved: the edges alone go on, after all of its content.
  Flow g(R"(<div id=d style="border-bottom:20px solid"><div id=a class=m style="height:60px"></div><div id=b class=m
      style="height:60px"></div><div id=c class=m style="height:30px"></div></div><div id=z class=m style="height:10px"></div>)");
  Broken h = lay(g);
  want = "d 0:0+100 1:0+90 2:0+20 | a 0:0+60 | b 1:0+60 | c 1:60+30 | z 2:20+10";
  EXPECT_EQ(shown(g, h, want), want);
}

TEST(FragmentBreak, BoxesAreBrokenAsChromiumBreaksThem) {
  for (const Probe & k : kProbes) {
    Flow f(k.body);
    ASSERT_NE(f.root, nullptr) << k.name;
    Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << k.name << ": " << b.field;
    EXPECT_EQ(shown(f, b, k.want), k.want) << k.name << "\n  " << k.body;
    EXPECT_TRUE(b.refused.empty()) << k.name << ": " << b.refused[0];
  }
}

// ---- pages by the hundred ----

// A page of nested boxes with heights, margins and borders; with `forced`, breaks.
std::string page_of(std::mt19937 & rng, bool forced, bool fractions = false) {
  auto one = [&](std::initializer_list<const char *> of) { return std::string(*(of.begin() + rng() % of.size())); };
  auto chance = [&](unsigned percent) { return rng() % 100 < percent; };
  const char * next = Flow::kIds;
  std::function<std::string(int)> box = [&](int depth) -> std::string {
    if (!*next) {
      return "";
    }
    std::string out = std::string("<div id=") + *next++, style, tail = fractions ? ".3px" : "px";
    for (const char * side : {"top", "bottom"}) {
      if (chance(25)) {
        style += std::string("margin-") + side + ":" + one({"-10", "5", "10", "25", "40"}) + "px;";
      }
    }
    if (forced && chance(12)) {
      style += one({"break-before:column;", "break-after:column;"});
    }
    if (depth < 3 && chance(50)) {
      for (const char * side : {"top", "bottom"}) {
        if (chance(30)) {
          style += std::string("border-") + side + ":" + one({"5", "10", "20"}) + "px solid;";
        }
      }
      if (chance(35)) {
        style += "height:" + one({"10", "30", "50", "80", "120", "160", "260"}) + tail + ";";
      }
      else if (chance(20)) {
        style += "max-height:" + one({"10", "50", "120"}) + tail + ";";
      }
      else if (chance(20)) {
        style += "min-height:" + one({"10", "50", "120"}) + tail + ";";
      }
      if (chance(10)) {
        style += "display:flow-root;";
      }
      out += " style=\"" + style + "\">";
      for (unsigned k = rng() % 4; k; k--) {
        out += box(depth + 1);
      }
      return out + "</div>";
    }
    return out + " class=m style=\"" + style + "height:" + one({"0", "5", "10", "20", "30", "40", "50", "60", "70", "90", "100"}) + tail +
        "\"></div>";
  };
  std::string all;
  while (*next) {
    all += box(0);
  }
  return all;
}

std::string all_of(const Flow & f, const Broken & b) {
  std::string out;
  for (const auto & [id, where] : rects(f, b)) {
    out += id + " " + where + " | ";
  }
  return out + std::to_string(b.pieces.size());
}

Rooms high_of(int32_t raw) {
  Rooms s;
  s.high = [raw](size_t) { return raw; };
  return s;
}

// Self-check: with room for all of it, being in a fragmentainer changes nothing.
TEST(FragmentBreak, OneFragmentainerTallEnoughEqualsNone) {
  Rooms none;
  none.kind = GLAY_FRAGMENTATION_NONE;
  for (unsigned seed = 0; seed < 120; seed++) {
    std::mt19937 rng(seed);
    const std::string body = page_of(rng, false, seed % 2);
    Flow f(body), g(body);
    const Broken a = lay(f, none), b = lay(g, high_of(100000 * 64));
    ASSERT_EQ(all_of(f, a), all_of(g, b)) << seed << " " << body;
    // And exactly enough, for whatever overflows and the last margins too.
    int32_t high = glay_unit_to_raw(glay_fragment_size(glay_layout_result_fragment(a.pieces[0])).block_size);
    for (const auto & [id, where] : rects(f, a)) {
      const size_t plus = where.find('+');
      high = std::max(high, static_cast<int32_t>((std::stod(where.substr(2)) + std::stod(where.substr(plus + 1))) * 64));
    }
    const Broken c = lay(g, high_of(high));
    ASSERT_EQ(all_of(f, a), all_of(g, c)) << seed << " " << body;
  }
}

// What a box keeps from one layout to the next answers another fragmentainer only where that gives the same.
TEST(FragmentBreak, KeptAnswersEqualFreshOnes) {
  size_t reused = 0, asked = 0;
  for (unsigned seed = 0; seed < 60; seed++) {
    std::mt19937 rng(seed + 1000);
    const std::string body = page_of(rng, true);
    Flow warm(body);
    for (int32_t high : {100, 230, 90, 1000, 1010, 35, 100}) {
      Flow cold(body);
      const Broken a = lay(warm, high_of(high * 64)), b = lay(cold, high_of(high * 64));
      ASSERT_EQ(a.result, GLAY_OK) << a.field;
      ASSERT_EQ(all_of(warm, a), all_of(cold, b)) << seed << " " << high << " " << body;
    }
    // A little more room than it needs, where nothing forces a break, is the same answer, and not asked for again.
    std::mt19937 again(seed + 1000);
    Flow loose(page_of(again, false));
    const Broken a = lay(loose, high_of(5000 * 64)), b = lay(loose, high_of(5001 * 64));
    const GLAY_Fragment * one = glay_layout_result_fragment(a.pieces[0]), * two = glay_layout_result_fragment(b.pieces[0]);
    asked += glay_fragment_child_count(one);
    for (size_t i = 0; i < glay_fragment_child_count(one); i++) {
      reused += glay_fragment_child(one, i) == glay_fragment_child(two, i);
    }
  }
  EXPECT_EQ(reused, asked);
  EXPECT_GT(asked, 150u);
}

int32_t total(const Flow & f, const Broken & b, const char * id) {
  std::istringstream in(rects(f, b)[id]);
  std::string word;
  double all = 0;
  while (in >> word) {
    all += std::stod(word.substr(word.find('+') + 1));
  }
  return static_cast<int32_t>(all * 64);
}

// Progress is a fraction of the size, kept as an exact pair (CSS Fragmentation 3, 5.1).
TEST(FragmentBreak, PiecesAddUpToTheSize) {
  for (int32_t high = 1000; high < 3000; high += 97) {
    Flow f(R"(<div id=a style="height:333.34px"></div><div id=b style="height:250.02px;border-top:3px solid"><div id=c class=m
        style="height:7px"></div></div><div id=d style="min-height:123.45px"></div>)");
    const Broken b = lay(f, high_of(high));
    ASSERT_EQ(b.result, GLAY_OK);
    EXPECT_EQ(total(f, b, "a"), 21333) << high;
    EXPECT_EQ(total(f, b, "b"), 16001 + 3 * 64) << high;
    EXPECT_EQ(total(f, b, "d"), 7900) << high;
    // Heights that differ from one fragmentainer to the next change nothing in that.
    Rooms in;
    in.high = [high](size_t i) { return high + static_cast<int32_t>(i * 777 % 1999); };
    const Broken c = lay(f, in);
    EXPECT_EQ(total(f, c, "a"), 21333) << high;
    EXPECT_EQ(total(f, c, "b"), 16001 + 3 * 64) << high;
  }
}

TEST(FragmentBreak, ProgressNeverGoesBackWhereTheSizeChanges) {
  // The height follows the width: 200 at 100 wide, of which half is laid out; then half of what it is at the next width.
  Flow f(R"(<div id=a style="aspect-ratio:1/2"></div><div id=z class=m style="height:5px"></div>)");
  for (int32_t second : {10, 50, 100, 150, 400}) {
    Rooms in;
    in.width = [second](size_t i) { return (i ? second : 100) * 64; };
    const Broken b = lay(f, in);
    ASSERT_EQ(b.result, GLAY_OK) << b.field;
    int32_t before = 0;
    for (size_t i = 0; i < b.pieces.size(); i++) {
      if (const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(b.pieces[i]))) {
        const int32_t now = glay_unit_to_raw(glay_break_token_consumed_block_size(t));
        EXPECT_GT(now, before) << second;
        before = now;
      }
    }
    EXPECT_EQ(total(f, b, "a"), (100 + second) * 64) << second;
  }
}

// ---- forced breaks ----

const GLAY_BreakToken * token_of(const Broken & b, size_t i) {
  return glay_fragment_break_token(glay_layout_result_fragment(b.pieces.at(i)));
}

TEST(FragmentBreak, AForcedBreakIsOfTheContextsTheBoxIsIn) {
  const uint8_t page = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE), column = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN);
  const struct {
    const char * value;
    GLAY_FragmentationKind kind;
    uint8_t enclosing;
    uint8_t force; // 0: no break
    uint8_t side;
  } rows[] = {
      {"column", GLAY_FRAGMENTATION_COLUMN, 0, column, 0},
      {"column", GLAY_FRAGMENTATION_PAGE, 0, 0, 0},
      {"column", GLAY_FRAGMENTATION_COLUMN, page, column, 0},
      {"page", GLAY_FRAGMENTATION_COLUMN, 0, 0, 0},
      {"page", GLAY_FRAGMENTATION_PAGE, 0, page, 0},
      {"page", GLAY_FRAGMENTATION_COLUMN, page, page, 0},
      {"left", GLAY_FRAGMENTATION_COLUMN, page, page, GLAY_BREAK_SIDE_LEFT},
      {"left", GLAY_FRAGMENTATION_COLUMN, 0, 0, 0},
      {"right", GLAY_FRAGMENTATION_PAGE, 0, page, GLAY_BREAK_SIDE_RIGHT},
      {"recto", GLAY_FRAGMENTATION_PAGE, 0, page, GLAY_BREAK_SIDE_RECTO},
      {"verso", GLAY_FRAGMENTATION_PAGE, 0, page, GLAY_BREAK_SIDE_VERSO},
      {"avoid", GLAY_FRAGMENTATION_PAGE, 0, 0, 0},
      {"region", GLAY_FRAGMENTATION_PAGE, column, 0, 0},
  };
  for (const auto & row : rows) {
    for (const char * where : {"<div id=a class=m style=\"height:20px;break-after:%\"></div><div id=b class=m style=\"height:20px\"></div>",
             "<div id=a class=m style=\"height:20px\"></div><div id=c><div id=d><div id=b class=m style=\"height:20px;break-before:%\"></div></div></div>"}) {
      std::string body = where;
      body.replace(body.find('%'), 1, row.value);
      Flow f(body);
      Rooms in;
      in.kind = row.kind;
      in.enclosing = row.enclosing;
      const Broken b = lay(f, in);
      ASSERT_EQ(b.result, GLAY_OK) << b.field;
      ASSERT_EQ(b.pieces.size(), row.force ? 2u : 1u) << row.value << " " << row.kind;
      if (row.force) {
        // What was asked for gets out to the token of the flow's root, for the contexts outside to read.
        const GLAY_BreakWish w = glay_break_token_wish(token_of(b, 0));
        EXPECT_EQ(glay_break_token_cause(token_of(b, 0)), GLAY_BREAK_CAUSE_FORCED);
        EXPECT_EQ(w.force, row.force) << row.value;
        EXPECT_EQ(w.side, row.side) << row.value;
      }
    }
  }
}

TEST(FragmentBreak, TheLastSideNamedCounts) {
  Flow f(R"(<div id=s><div id=a class=m style="height:20px;break-after:left"></div></div><div id=c style="break-before:recto"><div id=b
      class=m style="height:20px;break-before:verso"></div></div>)");
  Rooms in;
  in.kind = GLAY_FRAGMENTATION_PAGE;
  const Broken b = lay(f, in);
  ASSERT_EQ(b.pieces.size(), 2u);
  EXPECT_EQ(glay_break_token_wish(token_of(b, 0)).side, GLAY_BREAK_SIDE_VERSO);
}

// ---- tokens ----

TEST(FragmentBreak, WhatOverflowsABoxGoesOnBesideWhatFollowsIt) {
  Flow f(R"(<div id=d style="height:50px"><div id=a class=m style="height:90px"></div><div id=b class=m style="height:60px"></div></div>
      <div id=e class=m style="height:40px"></div><div id=y class=m style="height:70px"></div>)");
  const Broken b = lay(f);
  const char * want = "d 0:0+50 1:0+0 | a 0:0+90 | b 1:0+60 | e 0:50+40 | y 1:0+70";
  EXPECT_EQ(shown(f, b, want), want);
  const GLAY_BreakToken * t = token_of(b, 0);
  ASSERT_EQ(glay_break_token_child_count(t), 2u);
  EXPECT_TRUE(glay_break_token_ended(glay_break_token_child(t, 0))); // the parallel flow first
  EXPECT_FALSE(glay_break_token_before(glay_break_token_child(t, 0)));
  EXPECT_TRUE(glay_break_token_before(glay_break_token_child(t, 1))); // and the box's own last
  EXPECT_FALSE(glay_break_token_ended(t));
  EXPECT_FALSE(glay_break_token_finished(t));
}

TEST(FragmentBreak, FragmentsSayWhichPartTheyAre) {
  Flow f(R"(<div id=d style="height:250px"></div>)");
  const Broken b = lay(f);
  ASSERT_EQ(b.pieces.size(), 3u);
  EXPECT_EQ(glay_unit_to_raw(glay_break_token_consumed_block_size(token_of(b, 0))), 100 * 64);
  EXPECT_EQ(glay_unit_to_raw(glay_break_token_consumed_block_size(token_of(b, 1))), 200 * 64);
  const GLAY_BreakToken * d = glay_break_token_child(token_of(b, 0), 0);
  EXPECT_TRUE(glay_break_token_finished(d)); // only the rest of its own size is left
  EXPECT_FALSE(glay_break_token_ended(d));
}

// ---- limits ----

TEST(FragmentBreak, AFragmentainerIsAtLeastOnePixelHigh) {
  Flow f(R"(<div id=d style="height:30px"></div>)");
  for (int32_t high : {0, -640, 1, 64}) {
    const Broken b = lay(f, high_of(high));
    ASSERT_EQ(b.result, GLAY_OK);
    EXPECT_EQ(b.pieces.size(), 30u) << high;
  }
}

TEST(FragmentBreak, FragmentainersAreLimited) {
  Flow f(R"(<div id=d style="height:1000px"></div>)");
  Rooms in;
  in.most = 9;
  Broken b = lay(f, in);
  EXPECT_EQ(b.result, GLAY_ERR_LIMIT);
  EXPECT_EQ(b.field, "max_fragmentainers");
  in.most = 10;
  EXPECT_EQ(lay(f, in).result, GLAY_OK);
}

TEST(FragmentBreak, WhatIsNotBuiltIsRefusedByNameWhereItWouldBreak) {
  const struct {
    const char * body, * refused;
  } rows[] = {
      {"<div id=a>a a a a a a a a a a a a a a a a a a a a a a a a a a a a a a a a a a a</div>", "fragmentation of lines 7.B2"},
      {"<div id=a style=\"display:flex;height:150px\"></div>", "fragmentation of a flex container 7.B5"},
      {"<div id=a style=\"display:grid;height:150px\"></div>", "fragmentation of a grid container 7.B6"},
      {"<table id=a style=\"height:150px\"><td>", "fragmentation of a table 7.B7"},
      {"<div id=a style=\"height:30px;block-step-size:20px\"></div>", "block-step-size in a fragmentainer 7.Z9"},
      {"<div id=a style=\"height:30px;block-step-size:20px;block-step-insert:padding-box\"></div>", "block-step-size in a fragmentainer 7.Z9"},
      {"<table id=a><caption><div class=m style=\"height:80px\"></div><div class=m style=\"height:80px\"></div></caption><td>",
          "fragmentation of a table 7.B7"},
      {"<fieldset id=a style=\"height:150px\"></fieldset>", "fragmentation of a fieldset 7.B4"},
      {"<div id=a style=\"height:150px;-webkit-box-decoration-break:clone;box-decoration-break:clone\"></div>",
          "box-decoration-break: clone on fragments 7.B4"},
      {"<div id=a style=\"height:150px;align-content:center\"></div>", "align-content of a box that breaks 7.B4"},
      {"<div id=a style=\"float:left;height:10px;width:10px\"></div>", "a float in a fragmentainer 7.B4"},
      {"<div id=a style=\"position:absolute;height:10px;width:10px\"></div>", "a positioned box in a fragmentainer 7.B4"},
  };
  for (const auto & row : rows) {
    Flow f(row.body);
    const Broken b = lay(f);
    ASSERT_EQ(b.result, GLAY_OK) << row.refused << ": " << b.field;
    ASSERT_EQ(b.refused.size(), 1u) << row.refused;
    EXPECT_EQ(b.refused[0], row.refused);
  }
  // Where it has room it does not matter.
  for (const auto & row : rows) {
    if (std::string(row.refused).find("fragmentainer") == std::string::npos) {
      Flow f(row.body);
      EXPECT_TRUE(lay(f, high_of(5000 * 64)).refused.empty()) << row.refused;
    }
  }
}

// ---- cost and failure ----

size_t cost(const std::string & body, int32_t high, GLAY_FragmentationKind kind = GLAY_FRAGMENTATION_COLUMN, size_t * pieces = nullptr) {
  Flow f(body);
  Counter c;
  Rooms in = high_of(high);
  in.kind = kind;
  in.allocator = &c.a;
  in.wide = 90 * 64; // no width the boxes were laid out in before
  size_t n;
  {
    const Broken b = lay(f, in);
    EXPECT_EQ(b.result, GLAY_OK) << b.field;
    n = c.count;
    if (pieces) {
      *pieces = b.pieces.size();
    }
  }
  return n;
}

std::string times(const std::string & s, size_t n) {
  std::string out;
  while (n--) {
    out += s;
  }
  return out;
}

TEST(FragmentBreak, WorkGrowsWithTheContentAndTheFragmentainers) {
  const std::string row = "<div style=\"border-top:1px solid\"><div class=m style=\"height:9px\"></div><div class=m style=\"height:10px\"></div></div>";
  // Content, in fragmentainers that each hold as much.
  const size_t a = cost(times(row, 200), 100 * 64), b = cost(times(row, 400), 100 * 64), c = cost(times(row, 800), 100 * 64);
  EXPECT_LT(c - b, (b - a) * 21 / 10);
  // Fragmentainers, of one tall box.
  size_t few = 0, many = 0;
  const size_t d = cost("<div style=\"height:10000px\"></div>", 100 * 64, GLAY_FRAGMENTATION_COLUMN, &few);
  const size_t e = cost("<div style=\"height:10000px\"></div>", 50 * 64, GLAY_FRAGMENTATION_COLUMN, &many);
  EXPECT_EQ(few, 100u);
  EXPECT_EQ(many, 200u);
  EXPECT_LE(e, d * 21 / 10);
  // Content that ended long before costs the later fragmentainers nothing.
  const std::string tail = "<div style=\"height:10000px\"></div>";
  const size_t none = cost(tail, 100 * 64), lots = cost(times(row, 5) + tail, 100 * 64), twice = cost(times(row, 5) + tail + tail, 100 * 64);
  EXPECT_LT(twice - lots, none * 21 / 20);
  // A pushed box is asked again by none of those around it: nesting adds, and does not multiply.
  auto nest = [&](size_t n) { return times("<div>", n) + times(row, 40) + times("</div>", n); };
  const size_t n10 = cost(nest(10), 100 * 64), n20 = cost(nest(20), 100 * 64), n40 = cost(nest(40), 100 * 64);
  EXPECT_LT(n40 - n20, (n20 - n10) * 21 / 10);
}

TEST(FragmentBreak, AnUnbrokenPageCostsNothingMore) {
  const std::string body = times("<div style=\"margin:3px 0\"><div class=m style=\"height:9px\"></div></div>", 300);
  EXPECT_EQ(cost(body, 1000000 * 64), cost(body, 0, GLAY_FRAGMENTATION_NONE));
}

TEST(FragmentBreak, DeepNestingTakesNoStack) {
  const size_t deep = 400;
  Flow f(times("<div>", deep) + "<div id=a style=\"height:350px\"></div><div id=b class=m style=\"height:20px;break-before:column\"></div>" +
      times("</div>", deep) + "<div id=c class=m style=\"height:5px\"></div>");
  const Broken b = lay(f);
  ASSERT_EQ(b.result, GLAY_OK) << b.field;
  const char * want = "a 0:0+100 1:0+100 2:0+100 3:0+50 | b 4:0+20 | c 4:20+5";
  EXPECT_EQ(shown(f, b, want), want);
  const GLAY_BreakToken * t = token_of(b, 0);
  size_t depth = 0;
  for (; glay_break_token_child_count(t); t = glay_break_token_child(t, 0)) {
    depth++;
  }
  EXPECT_GE(depth, deep + 1);
  // Equal by value, and not by being the same.
  Flow g("<div id=a style=\"height:350px\"></div>");
  const Broken one = lay(g), two = lay(g, high_of(100 * 64)), other = lay(g, high_of(99 * 64));
  EXPECT_TRUE(glay_break_token_equal(token_of(one, 0), token_of(two, 0)));
  EXPECT_FALSE(glay_break_token_equal(token_of(one, 0), token_of(one, 1)));
  EXPECT_FALSE(glay_break_token_equal(token_of(one, 0), token_of(other, 0)));
}

TEST(FragmentBreak, FailedAllocationsLeaveTheTokenUsable) {
  const std::string body = R"(<div id=d style="height:50px"><div id=a class=m style="height:90px"></div><div id=b class=m style="height:60px">
      </div></div><div id=c><div id=e style="border-top:5px solid"><div id=y class=m style="height:40px"></div><div id=z class=m
      style="height:70px;break-before:column"></div></div></div>)";
  static const GLAY_Environment env = viewport();
  GLAY_Limits limits{};
  ASSERT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
  size_t pieces = 1;
  for (size_t i = 0; i < pieces; i++) {
    size_t failed = 0;
    bool reached = true;
    for (size_t at = 0; reached; at++) {
      Counter c;
      {
        Flow f(body); // new boxes, which keep nothing yet
        std::vector<GLAY_LayoutResult *> laid;
        auto ask = [&](size_t k, const GLAY_Allocator * with, GLAY_LayoutResult ** r) {
          GLAY_Error e{};
          GLAY_ConstraintSpace s = space_of(100 * 64);
          const GLAY_BreakToken * from = k ? glay_fragment_break_token(glay_layout_result_fragment(laid[k - 1])) : nullptr;
          s.environment = &env;
          EXPECT_EQ(glay__fragmentainer_enter(&s, GLAY_FRAGMENTATION_COLUMN, glay_unit_from_raw(100 * 64, nullptr), 0, k, from, &limits, &e),
              GLAY_OK);
          return from ? glay_resume(f.root, &s, from, &limits, with, r, &e) : glay_layout(f.root, &s, &limits, with, r, &e);
        };
        for (size_t k = 0; k < i; k++) {
          GLAY_LayoutResult * r = nullptr;
          ASSERT_EQ(ask(k, nullptr, &r), GLAY_OK);
          laid.push_back(r);
        }
        GLAY_LayoutResult * r = nullptr;
        c.fail = at;
        const GLAY_Result got = ask(i, &c.a, &r);
        reached = c.count > at;
        if (got != GLAY_OK) {
          EXPECT_EQ(got, GLAY_ERR_OOM) << i << " " << at;
          EXPECT_EQ(r, nullptr);
          failed++;
          // The same token again.
          c.fail = SIZE_MAX;
          EXPECT_EQ(ask(i, &c.a, &r), GLAY_OK);
        }
        laid.push_back(r);
        Broken all;
        all.pieces = laid;
        while (glay_fragment_break_token(glay_layout_result_fragment(laid.back()))) {
          ASSERT_EQ(ask(laid.size(), nullptr, &r), GLAY_OK);
          laid.push_back(r);
          all.pieces.push_back(r);
        }
        const char * want = "d 0:0+50 1:0+0 | a 0:0+90 | b 1:0+60 | c 0:50+50 1:0+70 | e 0:50+50 1:0+70 | y 0:55+40 | z 1:0+70";
        EXPECT_EQ(shown(f, all, want), want) << i << " " << at;
        pieces = laid.size();
      }
      EXPECT_EQ(c.live, 0u) << i << " " << at;
    }
    EXPECT_GT(failed, 10u) << i;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
