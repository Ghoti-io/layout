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

// AL-14's incremental gate over what test_context.cpp's generated edits do not reach (design.md §4): container queries,
// with containers resized inside and across their conditions, replaced content whose measure changes, ruby, line clamps,
// scroll containers, containment and transforms; and over positioned boxes: relative, sticky, absolute and fixed ones,
// anchors with position options, stacking contexts, and what a caller remembers between layouts (scroll offsets of
// anchors, the options last taken); and over what a text has from the elements round it, its language and its decorations.
// After every edit the whole fragment tree of the context that was told of it equals
// that of a new context. It is seen to fail: an edit not reported leaves the two apart.

#include "../recycler.h"
#include "../test_helpers.h"

extern "C" {
#include "../../src/core/fragment_internal.h"
}

#include "fragments.h"

#include <algorithm>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

const char * const kBody =
    "<div id=e0 class=cq><div id=e1>X</div><img id=e2><div id=e3 class=cq><div id=e4>XX XXXX XX</div></div></div>"
    "<div id=e5><ruby>XX<rt id=e6>XXX</rt></ruby> XX <span id=e7><img id=e12></span></div>"
    "<div id=e8><div id=e9>XXXX XX XXXX XX XXXX XX</div></div><div id=e10><div id=e11></div></div>";

const char * const kSheet =
    "body{font:10px/10px Ahem} .cq{container-type:inline-size} .cqs{container-type:size;height:50px}"
    ".w1{width:100px} .w2{width:199px} .w3{width:200px} .w4{width:201px} .w5{width:300px}"
    "@container (width > 200px) { div { margin-left:3px } #e4 { padding-top:5px } }"
    "@container (max-width: 150px) { #e1 { height:17px } img { width:11px } }"
    "@container (height > 40px) { #e11 { height:9px } }"
    ".lc{line-clamp:2;width:80px} .ov{overflow:scroll;width:60px;height:20px} .oh{overflow:hidden;height:13px}"
    ".ct{contain:size;height:15px} .cl{contain:layout paint} .cs{contain:strict;width:40px;height:40px}"
    ".cv{content-visibility:hidden} .tf{transform:rotate(45deg)} .tr{translate:10px 5px} .p3{transform-style:preserve-3d;"
    "perspective:100px} .z{transform:translateZ(20px) rotateX(30deg)} .op{offset-path:ray(45deg);offset-distance:20px}"
    ".n{display:none} .rb{display:ruby} .vr{writing-mode:vertical-rl;height:60px} .ib{display:inline-block}"
    ".fx{display:flex} .fc{display:flex;flex-direction:column;height:90px} .fw{display:flex;flex-wrap:wrap-reverse;width:70px}"
    ".fb{display:flex;align-items:last baseline;height:50%} .fs{display:flex;flex-direction:column-reverse;overflow:auto;height:25px}"
    ".g{flex:1 1 30%;order:-1} .h{align-self:center;margin:auto} .i{aspect-ratio:2;height:40%} .mx{width:max-content}"
    ".pl{padding-left:10%} .vc{visibility:collapse} .fn{display:flex;flex-wrap:wrap balance;flex-line-count:3;width:90px}"
    ".gd{display:grid;grid-template-columns:auto 1fr;gap:1px} .gc{display:grid;grid-auto-flow:column dense;"
    "grid-template-rows:20px minmax(0,1fr);height:70px} .gs{display:grid;contain:size;grid-auto-rows:30px;overflow:auto}"
    ".gf{display:grid;grid-template-columns:repeat(auto-fit,minmax(30px,1fr))} .ig{display:inline-grid}"
    ".j{grid-column:2/span 2;grid-row:2;align-self:baseline} .k{grid-column:-1;order:1;justify-self:end}"
    ".sc{display:grid;grid-template-columns:subgrid;grid-column:1/-1} .sb{display:grid;grid-template:subgrid/subgrid;"
    "grid-area:1/1/span 2/span 2;gap:3px} .sr{display:grid;grid-template-rows:subgrid;grid-row:span 2}";

const char * const kClasses[] = {"", "cq", "cqs", "w1", "w2", "w3", "w4", "w5", "cq w1", "cq w2", "cq w4", "cq w5",
    "cqs w3", "lc", "ov", "oh", "ct", "cl", "cs", "cv", "tf", "tr", "p3", "z", "op", "n", "rb", "vr", "ib", "fx", "fc",
    "fw", "fb", "fs", "g", "h", "i", "fx mx", "fc w2", "fx pl", "g pl", "vc", "fx cq", "fn", "fc fn",
    "gd", "gc", "gs", "gf", "ig", "gd cq", "gd w2", "gd mx", "gd lc", "gc vr", "j", "k", "j pl",
    "sc", "sb", "sr", "sc pl", "sb vr", "sc ov"};

const char * const kTexts[] = {"X", "XX XXXX XX", "XXXXXXXXXXXXXXXXXXXX", " ", "XX XX XX XX XX XX XX XX XX"};

// What the images measure, by node: the caller's replaced content.
std::map<const void *, int> g_measure;

GLAY_Result measure(void *, GLAY_Node node, bool * is, GLAY_Replaced * out, GLAY_Error *) {
  auto found = g_measure.find(node);
  *is = found != g_measure.end();
  if (*is) {
    out->has_natural_width = out->has_natural_height = true;
    out->natural_width = out->natural_height = glay_unit_from_px_int(found->second, nullptr);
    out->version = static_cast<uint64_t>(found->second);
  }
  return GLAY_OK;
}

// A page, its table with the measure.
struct Measured {
  Page page;
  GLAY_StyledTree table;
  Measured() : page(kBody, kSheet) {
    table = *page.t();
    table.replaced = &measure;
    for (const char * sel : {"#e2", "#e12"}) {
      g_measure[page.el(sel)] = 20;
    }
  }
  GLAY_Context * context() {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = &table;
    o.registry = registry();
    GLAY_Context * c = nullptr;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    return c;
  }
};

// Every fragment's place, size, overflow and transform, in preorder, named by where its box's node is in `nodes`.
std::vector<double> flatten(GLAY_Context * c, const GLAY_Environment & env, const std::map<const void *, int> & nodes) {
  std::vector<double> out;
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(c, &env, &res, &e);
  EXPECT_EQ(r, GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (r != GLAY_OK) {
    return out;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    auto found = b ? nodes.find(glay_box_node(b)) : nodes.end();
    out.push_back(found == nodes.end() ? -1 : found->second);
    GLAY_LogicalSize s = glay_fragment_size(f);
    GLAY_LogicalRect v = glay_fragment_overflow(f);
    for (GLAY_Unit u : {s.inline_size, s.block_size, v.offset.inline_offset, v.offset.block_offset, v.size.inline_size,
             v.size.block_size}) {
      out.push_back(glay_unit_to_px(u));
    }
    const GLAY_FragmentTransform * t = glay_fragment_transform(f);
    for (int i = 0; t && i < 16; i++) {
      out.push_back(t->m[i]);
    }
    if (const GLAY_FragmentTracks * tracks = glay__fragment_tracks(f)) {
      for (uint32_t i = 0; i < tracks->count[0] + tracks->count[1]; i++) {
        out.push_back(glay_unit_to_px(tracks->size[i]));
      }
    }
    out.push_back((double)glay_fragment_child_count(f));
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      out.push_back(glay_unit_to_px(at.inline_offset));
      out.push_back(glay_unit_to_px(at.block_offset));
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

const char * const kIds[] = {"#e0", "#e1", "#e2", "#e3", "#e4", "#e5", "#e6", "#e7", "#e8", "#e9", "#e10", "#e11", "#e12"};

std::map<const void *, int> named(const Page & p) {
  std::map<const void *, int> out;
  for (int i = 0; i < 13; i++) {
    out[p.el(kIds[i])] = i;
  }
  return out;
}

} // namespace

TEST(Incremental, EqualsScratchOverContainersReplacedRubyClampOverflowContainmentAndTransforms) {
  std::mt19937 rng(20261212);
  size_t compared = 0, hits = 0, container_edits = 0;
  for (int seq = 0; seq < 40; seq++) {
    g_measure.clear();
    Measured live, shadow;
    GLAY_Context * inc = live.context();
    const std::map<const void *, int> names = named(live.page), shadow_names = named(shadow.page);
    GLAY_Environment env = viewport(800, 600, 1);
    flatten(inc, env, names);
    for (int step = 0; step < 16; step++) {
      unsigned kind = rng() % 10;
      std::vector<GLAY_Change> changes;
      if (kind == 0) {
        env = viewport(150 + rng() % 400, 300 + rng() % 300, env.version + 1);
      }
      else if (kind == 1) {
        const char * sel = rng() % 2 ? "#e2" : "#e12";
        int px = 5 + int(rng() % 60);
        g_measure[live.page.el(sel)] = px;
        g_measure[shadow.page.el(sel)] = px;
        changes.push_back({live.page.el(sel), GLAY_CHANGE_REPLACED});
      }
      else if (kind == 2) {
        const char * sel = rng() % 2 ? "#e4" : "#e9";
        const char * text = kTexts[rng() % (sizeof kTexts / sizeof kTexts[0])];
        for (Measured * m : {&live, &shadow}) {
          GMARK_Tree_Node * t = gmark_tree_node_first_child(m->page.el(sel));
          ASSERT_EQ(gmark_tree_node_set_data(t, text, std::strlen(text)), GMARK_TREE_OK);
          m->page.sync();
        }
        changes.push_back({gmark_tree_node_first_child(live.page.el(sel)), GLAY_CHANGE_TEXT});
      }
      else {
        const char * sel = kIds[rng() % 13];
        const char * cls = kClasses[rng() % (sizeof kClasses / sizeof kClasses[0])];
        for (Measured * m : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_element_set_attribute(m->page.el(sel), nullptr, nullptr, "class", cls, std::strlen(cls)),
              GMARK_TREE_OK);
          m->page.sync();
        }
        container_edits += std::strncmp(cls, "cq", 2) == 0 || cls[0] == 'w';
        changes.push_back({live.page.el(sel), GLAY_CHANGE_STYLE});
      }
      if (!changes.empty()) {
        ASSERT_EQ(glay_context_changed(inc, changes.data(), changes.size(), nullptr), GLAY_OK);
      }
      uint64_t before = glay_context_stats(inc).cache_hits;
      std::vector<double> got = flatten(inc, env, names);
      hits += glay_context_stats(inc).cache_hits > before;
      GLAY_Context * scratch = shadow.context();
      std::vector<double> want = flatten(scratch, env, shadow_names);
      glay_context_destroy(scratch);
      ASSERT_FALSE(want.empty()) << "sequence " << seq << " step " << step;
      ASSERT_EQ(got, want) << "sequence " << seq << " step " << step;
      compared++;
    }
    // The control: a change made and not reported leaves the two apart.
    if (seq == 0) {
      for (Measured * m : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(m->page.el("#e10"), nullptr, nullptr, "style", "height:123px", 12),
            GMARK_TREE_OK);
        m->page.sync();
      }
      GLAY_Context * scratch = shadow.context();
      EXPECT_NE(flatten(inc, env, names), flatten(scratch, env, shadow_names));
      glay_context_destroy(scratch);
    }
    glay_context_destroy(inc);
  }
  EXPECT_EQ(compared, 640u);
  // A step the cache answered nothing in compares two layouts from scratch. A box tree made again (a container's
  // answer changed, or a box came or went) starts with an empty cache, so not every step can have a hit.
  EXPECT_GT(hits, 50u) << "the cache answered too rarely for the comparison to measure it";
  EXPECT_GT(container_edits, 50u);
}

namespace {

const char * const kPlacedBody =
    "<div id=e0><div id=e1>XX <span id=e2>XXXX <b id=e3>X</b> XX</span> XX</div><div id=e4><div id=e5>XXX</div>"
    "<div id=e6></div></div></div><div id=e7 class=scr><div id=e8></div><div id=e9 class=an></div>"
    "<div id=e10 style='height:200px'></div></div><div id=e11 class=at></div><div id=e12 class=pa>X</div>";

const char * const kPlacedSheet =
    "body{font:10px/10px Ahem} #e8{height:30px} .an{anchor-name:--a;width:30px;height:10px;margin-left:20px}"
    ".rel{position:relative;top:5px;left:3px} .abs{position:absolute} .ins{position:absolute;right:4px;bottom:6px}"
    ".pct{position:absolute;top:10%;left:20%;width:50%} .fix{position:fixed;top:7px;left:9px}"
    ".stk{position:sticky;top:0;bottom:2px} .z1{position:relative;z-index:1} .zn{position:absolute;z-index:-1}"
    ".op{opacity:0.5} .tf{transform:translate(1px,2px)} .iso{isolation:isolate}"
    ".scr{overflow:hidden;width:200px;height:60px} .lay{contain:layout} .n{display:none}"
    ".at{position:absolute;position-anchor:--a;top:anchor(bottom);left:anchor(left);width:5px;height:5px}"
    ".pa{position:absolute;position-anchor:--a;position-area:bottom right;width:10px;height:20px;"
    "position-try-fallbacks:flip-block,flip-inline} .low{height:580px} .tall{height:90px} .w1{width:100px}"
    ".ib{display:inline-block} .vr{writing-mode:vertical-rl;height:60px}"
    ".gr{display:grid;position:relative;grid-template-columns:40px 1fr;grid-auto-rows:minmax(12px,auto);gap:2px}"
    ".ga{position:absolute;grid-area:1/2/2/3;inset:1px} .gt{position:absolute;grid-column:-1;justify-self:end}"
    ".gk{position:sticky;top:0;grid-row:3;align-self:start}"
    ".sg{display:grid;grid-template-columns:subgrid;grid-column:1/3;padding-left:2px}";

const char * const kPlaced[] = {"", "rel", "abs", "ins", "pct", "fix", "stk", "z1", "zn", "op", "tf", "iso", "scr",
    "lay", "n", "an", "at", "pa", "low", "tall", "w1", "ib", "vr", "rel z1", "abs op", "stk z1", "an low", "an tall",
    "scr rel", "an rel",
    "gr", "gr scr", "gr abs", "gr lay", "ga", "gt", "gk", "gk z1", "sg", "sg rel", "sg scr"};

// What a caller keeps between layouts: where its scroll container is and the offsets layout said to remember.
struct Kept {
  const void * scroller = nullptr;
  int scrolled = 0;
  std::vector<GLAY_RememberedScroll> remembered;
};

struct Placed {
  Page page;
  Kept kept;
  GLAY_ViewSource source{};
  Placed() : page(kPlacedBody, kPlacedSheet, false, true) {
    kept.scroller = page.el("#e7");
    source.size = sizeof source;
    source.user = &kept;
    source.state = [](void * user, const void * node, int pseudo, GLAY_ScrollState * out) {
      const Kept * k = static_cast<Kept *>(user);
      bool clamped = false;
      if (node != k->scroller || pseudo != GLAY_PSEUDO_NONE) {
        return false;
      }
      out->block_offset = glay_unit_from_raw(k->scrolled * 64, &clamped);
      return true;
    };
    source.anchor_scroll = [](void * user, const void * element, int, const void * anchor, int, GLAY_Unit * x,
                               GLAY_Unit * y) {
      for (const GLAY_RememberedScroll & r : static_cast<Kept *>(user)->remembered) {
        if (r.element == element && r.anchor == anchor) {
          *x = r.x;
          *y = r.y;
          return true;
        }
      }
      return false;
    };
  }
};

// The fragments, then what positioning adds beside them: sticky shifts, the paint order and the options taken.
std::vector<double> flatten_placed(GLAY_Context * c, const GLAY_Environment & env,
    const std::map<const void *, int> & nodes) {
  std::vector<double> out = flatten(c, env, nodes);
  GLAY_LayoutResult * res = nullptr;
  GLAY_PaintList * list = nullptr;
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(c, &env, &res, &e);
  EXPECT_EQ(r, GLAY_OK) << (e.message ? e.message : "");
  if (r != GLAY_OK) {
    return out;
  }
  const auto name = [&](const GLAY_Box * b) {
    auto found = b ? nodes.find(glay_box_node(b)) : nodes.end();
    return found == nodes.end() ? -1.0 : found->second + (int)glay_box_pseudo(b) * 100.0;
  };
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    GLAY_StickyShift shifts[32];
    size_t n = 0;
    GLAY_ScrollState at = {};
    bool clamped = false;
    at.size = sizeof at;
    at.block_offset = glay_unit_from_raw(25 * 64, &clamped);
    EXPECT_EQ(glay_fragment_sticky_shifts(f, &at, shifts, 32, &n, &e), GLAY_OK);
    for (size_t i = 0; i < n && i < 32; i++) {
      out.push_back(name(glay_fragment_box(shifts[i].fragment)));
      out.push_back(glay_unit_to_px(shifts[i].x));
      out.push_back(glay_unit_to_px(shifts[i].y));
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  EXPECT_EQ(glay_context_paint_list(c, res, &list, &e), GLAY_OK) << (e.message ? e.message : "");
  for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    for (double v : {(double)it->kind, (double)it->phase, (double)it->z_index, name(it->box),
             glay_unit_to_px(it->rect.x), glay_unit_to_px(it->rect.y), glay_unit_to_px(it->rect.width),
             glay_unit_to_px(it->rect.height)}) {
      out.push_back(v);
    }
    for (size_t at = it->node; at; at = glay_paint_list_node(list, at)->parent) {
      const GLAY_PaintNode * node = glay_paint_list_node(list, at);
      out.push_back(node->kind);
      out.push_back(glay_unit_to_px(node->rect.x));
      out.push_back(glay_unit_to_px(node->rect.y));
      out.push_back(glay_unit_to_px(node->remembered_x));
      out.push_back(glay_unit_to_px(node->remembered_y));
    }
  }
  glay_paint_list_destroy(list);
  size_t count = 0;
  const GLAY_PositionChoice * choices = glay_context_position_choices(c, &count);
  for (size_t i = 0; i < count; i++) {
    auto found = nodes.find(choices[i].element);
    out.push_back(found == nodes.end() ? -1 : found->second);
    out.push_back(choices[i].option == GLAY_POSITION_OPTION_NONE ? -1 : (double)choices[i].option);
  }
  glay_layout_result_unref(res);
  return out;
}

} // namespace

TEST(Incremental, EqualsScratchOverPositionedBoxesAnchorsAndWhatACallerRemembers) {
  std::mt19937 rng(20261214);
  size_t compared = 0, hits = 0, scrolls = 0, records = 0, remembered = 0, options = 0;
  for (int seq = 0; seq < 40; seq++) {
    Placed live, shadow;
    RecycledContext inc(live.page);
    const std::map<const void *, int> names = named(live.page), shadow_names = named(shadow.page);
    GLAY_Environment env = viewport(800, 600, 1);
    env.view = &live.source;
    flatten_placed(inc.c, env, names);
    for (int step = 0; step < 16; step++) {
      // What the last layout said to keep, which both contexts are then given.
      size_t count = 0;
      const GLAY_RememberedScroll * list = glay_context_remembered_scrolls(inc.c, &count);
      live.kept.remembered.assign(list, list + count);
      shadow.kept.remembered.clear();
      for (GLAY_RememberedScroll r : live.kept.remembered) {
        r.element = shadow.page.el(kIds[names.at(r.element)]);
        r.anchor = shadow.page.el(kIds[names.at(r.anchor)]);
        shadow.kept.remembered.push_back(r);
      }
      remembered += count;
      unsigned kind = rng() % 12;
      std::vector<GLAY_Change> changes;
      if (kind == 0) {
        env = viewport(150 + rng() % 400, 300 + rng() % 300, env.version + 1);
        env.view = &live.source;
      }
      else if (kind == 1) {
        live.kept.scrolled = shadow.kept.scrolled = int(rng() % 80);
        env.version++;
        scrolls++;
      }
      else if (kind == 2) {
        // The options the last layout took are recorded, as at a ResizeObserver delivery.
        size_t n = 0;
        const GLAY_PositionChoice * c = glay_context_position_choices(inc.c, &n);
        const std::vector<GLAY_PositionChoice> taken(c, c + n);
        for (const GLAY_PositionChoice & one : taken) {
          int at = names.at(one.element);
          for (Placed * m : {&live, &shadow}) {
            auto * element = static_cast<const GMARK_Tree_Node *>(m->page.el(kIds[at]));
            ASSERT_EQ(gmark_cssom_document_set_position_option(m->page.doc, element, nullptr, 0, one.option,
                          &one.containing_flow),
                GMARK_CSS_OK);
            m->page.sync();
          }
          changes.push_back({live.page.el(kIds[at]), GLAY_CHANGE_STYLE});
          records += one.option != GLAY_POSITION_OPTION_NONE;
        }
      }
      else {
        const char * sel = kIds[rng() % 13];
        const char * cls = kPlaced[rng() % (sizeof kPlaced / sizeof kPlaced[0])];
        for (Placed * m : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_element_set_attribute(m->page.el(sel), nullptr, nullptr, "class", cls, std::strlen(cls)),
              GMARK_TREE_OK);
          m->page.sync();
        }
        changes.push_back({live.page.el(sel), GLAY_CHANGE_STYLE});
      }
      if (!changes.empty()) {
        ASSERT_EQ(glay_context_changed(inc.c, changes.data(), changes.size(), nullptr), GLAY_OK);
      }
      uint64_t before = glay_context_stats(inc.c).cache_hits;
      std::vector<double> got = flatten_placed(inc.c, env, names);
      hits += glay_context_stats(inc.c).cache_hits > before;
      size_t n = 0;
      glay_context_position_choices(inc.c, &n);
      options += n;
      Context scratch(shadow.page);
      GLAY_Environment other = env;
      other.view = &shadow.source;
      std::vector<double> want = flatten_placed(scratch.c, other, shadow_names);
      ASSERT_FALSE(want.empty()) << "sequence " << seq << " step " << step;
      ASSERT_EQ(got, want) << "sequence " << seq << " step " << step;
      compared++;
    }
    // The control: a change made and not reported leaves the two apart.
    if (seq == 0) {
      for (Placed * m : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(m->page.el("#e4"), nullptr, nullptr, "style",
                      "position:absolute;top:123px", 27),
            GMARK_TREE_OK);
        m->page.sync();
      }
      Context scratch(shadow.page);
      GLAY_Environment other = env;
      other.view = &shadow.source;
      EXPECT_NE(flatten_placed(inc.c, env, names), flatten_placed(scratch.c, other, shadow_names));
    }
  }
  EXPECT_EQ(compared, 640u);
  EXPECT_GT(hits, 50u) << "the cache answered too rarely for the comparison to measure it";
  // The populations the comparison is over.
  EXPECT_GT(scrolls, 20u);
  EXPECT_GT(remembered, 200u);
  EXPECT_GT(options, 200u);
  EXPECT_GT(records, 10u);
}

// A shadow root attached after the first layout changes what its host shows, and nothing of the host's child list. A caller
// that finds what to report by markup's child list stamps reports the host, whose stamp the attachment moves.
TEST(Incremental, AShadowRootAttachedAfterTheFirstLayout) {
  const char * body = "<div id=h><p>XXXX</p><span slot=a>XX</span></div><div id=b>X</div>";
  Page live(body, "body{font:10px/10px Ahem}"), shadow(body, "body{font:10px/10px Ahem}");
  RecycledContext cx(live);
  GLAY_Environment env = viewport(800, 600, 1);
  std::map<const void *, int> none;
  const std::vector<double> before = flatten(cx.c, env, none);
  std::map<GMARK_Tree_Node *, uint64_t> seen;
  for (const char * sel : {"body", "#h", "p", "span", "#b"}) {
    seen[live.el(sel)] = gmark_tree_node_children_generation(live.el(sel));
  }
  for (Page * p : {&live, &shadow}) {
    GMARK_Tree_Node * root = nullptr, * div = nullptr, * slot = nullptr, * text = nullptr;
    ASSERT_EQ(gmark_tree_element_attach_shadow(p->el("#h"), nullptr, &root), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_create_element(p->markup, nullptr, nullptr, "div", &div), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_create_text(p->markup, "XXXXXXXX", 8, &text), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_create_element(p->markup, nullptr, nullptr, "slot", &slot), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_element_set_attribute(slot, nullptr, nullptr, "name", "a", 1), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(div, text), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(root, div), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(root, slot), GMARK_TREE_OK);
    p->sync();
  }
  std::vector<GLAY_Change> changes;
  for (const auto & [node, stamp] : seen) {
    if (gmark_tree_node_children_generation(node) != stamp) {
      changes.push_back({node, GLAY_CHANGE_CHILDREN});
    }
  }
  EXPECT_EQ(changes.size(), 1u);
  ASSERT_EQ(glay_context_changed(cx.c, changes.data(), changes.size(), nullptr), GLAY_OK);
  Context fresh(shadow);
  const std::vector<double> got = flatten(cx.c, env, none);
  EXPECT_EQ(got, flatten(fresh.c, env, none));
  EXPECT_NE(got, before);
}

// A change that leaves the element's own box of the same kind can still change what is under it: `block ruby` puts an
// anonymous ruby container around the content (CSS Display 3, 2), as the root's `ruby` does, which is blockified to it;
// and `zoom` multiplies every used length below (CSS Viewport 1).
TEST(Incremental, AChangeThatReachesDescendants) {
  struct {
    const char * body, * selector;
  } const cases[] = {{"<div id=a><div>XX</div></div>", "#a"}, {"", "html"}, {"<div>XX</div>", "html"},
      {"<div id=a><span>XX</span> <span>X</span><div>Y</div></div>", "#a"}};
  for (const auto & k : cases) {
    for (const char * display : {"display:block ruby", "display:ruby", "display:flow-root", "display:list-item", "zoom:2",
             "display:-webkit-box", "display:-webkit-inline-box;-webkit-box-orient:vertical"}) {
      g_measure.clear();
      Page live(k.body, "body{font:10px/10px Ahem}"), shadow(k.body, "body{font:10px/10px Ahem}");
      RecycledContext cx(live);
      GLAY_Environment env = viewport(800, 600, 1);
      std::map<const void *, int> none;
      flatten(cx.c, env, none);
      for (Page * p : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(p->el(k.selector), nullptr, nullptr, "style", display,
                      std::strlen(display)),
            GMARK_TREE_OK);
        p->sync();
      }
      GLAY_Change change = {live.el(k.selector), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      Context fresh(shadow);
      EXPECT_EQ(flatten(cx.c, env, none), flatten(fresh.c, env, none)) << k.body << " " << k.selector << " " << display;
    }
  }
}

// Whether an anonymous block box holds its element's first or last formatted line, where `hanging-punctuation` hangs, is its
// siblings': a restyle of one alone lays it out again. Each line here is one line with its mark hung and two without.
TEST(Incremental, AHangingMarkReadsTheSiblingsOfItsAnonymousBlock) {
  const char * sheet = "body{font:10px/10px Ahem} #d{width:20px;overflow-wrap:anywhere} p{margin:0}";
  const std::pair<const char *, const char *> cases[] = {
      {"<div id=d style='hanging-punctuation:last'>ab)<p id=q>y</p></div>", "last"},
      {"<div id=d style='hanging-punctuation:first'><p id=q>y</p>(ab</div>", "first"}};
  for (const auto & k : cases) {
    g_measure.clear();
    Page live(k.first, sheet), shadow(k.first, sheet);
    RecycledContext cx(live);
    GLAY_Environment env = viewport(800, 600, 1);
    std::map<const void *, int> none;
    std::vector<double> last = flatten(cx.c, env, none);
    for (const char * style : {"display:none", "display:block"}) {
      for (Page * p : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(p->el("#q"), nullptr, nullptr, "style", style, std::strlen(style)),
            GMARK_TREE_OK);
        p->sync();
      }
      GLAY_Change change = {live.el("#q"), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      Context fresh(shadow);
      const std::vector<double> got = flatten(cx.c, env, none);
      EXPECT_EQ(got, flatten(fresh.c, env, none)) << k.second << " " << style;
      EXPECT_NE(got, last) << k.second << " " << style;
      last = got;
    }
  }
}

// A stretch height reads whether its containing block has a border or padding at each end, through an anonymous block box
// too: a restyle that changes nothing else the child reads lays it out again.
TEST(Incremental, AStretchHeightReadsItsContainingBlocksEdges) {
  const char * body = "<div id=a><div class=s></div></div><div id=b><span>X<div class=s></div></span></div>"
                      "<div id=c><div class='s v'></div></div>";
  const char * sheet = "body{font:10px/10px Ahem;width:300px}#a,#b,#c{height:100px;box-sizing:content-box}"
                       ".s{margin:10px 0 7px;height:stretch;width:20px}.v{writing-mode:vertical-lr}";
  for (const char * sel : {"#a", "#b", "#c"}) {
    g_measure.clear();
    Page live(body, sheet), shadow(body, sheet);
    RecycledContext cx(live);
    GLAY_Environment env = viewport(800, 600, 1);
    std::map<const void *, int> none;
    std::vector<double> last = flatten(cx.c, env, none);
    for (const char * style : {"border-top:5px solid", "border-bottom:5px solid", "padding-bottom:5px;border-top:5px solid", "display:flow-root", ""}) {
      for (Page * p : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
        p->sync();
      }
      GLAY_Change change = {live.el(sel), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      Context fresh(shadow);
      std::vector<double> got = flatten(cx.c, env, none);
      EXPECT_EQ(got, flatten(fresh.c, env, none)) << sel << " " << style;
      EXPECT_NE(got, last) << sel << " " << style;
      last = got;
    }
  }
}

// A restyle of a legacy box or of one of its items, block-level or in an anonymous run, lays out as from scratch.
TEST(Incremental, ALegacyBoxAndItsItemsRestyled) {
  const char * body = "<div id=a class=w><div id=b>XX</div><span id=c>X</span> <span>XXX</span><div id=d>X</div>"
                      "<span id=e>X<b id=f>X</b>X</span></div>";
  const char * sheet = "body{font:10px/10px Ahem}.w{display:-webkit-box;width:200px;height:40px}";
  const char * const edits[][2] = {{"#b", "-webkit-box-flex:1"}, {"#d", "-webkit-box-ordinal-group:2;-webkit-box-flex:2"},
      {"#a", "-webkit-box-orient:vertical"}, {"#a", "-webkit-box-pack:end;-webkit-box-align:center"},
      {"#a", "-webkit-box-direction:reverse"}, {"#c", "display:block"}, {"#c", "position:absolute"}, {"#a", "display:flex"},
      {"#a", "display:block"}, {"#f", "display:block"}, {"#e", "display:block"}, {"#f", "display:none"}};
  for (const auto & k : edits) {
    g_measure.clear();
    Page live(body, sheet), shadow(body, sheet);
    RecycledContext cx(live);
    GLAY_Environment env = viewport(800, 600, 1);
    std::map<const void *, int> none;
    flatten(cx.c, env, none);
    for (Page * p : {&live, &shadow}) {
      ASSERT_EQ(gmark_tree_element_set_attribute(p->el(k[0]), nullptr, nullptr, "style", k[1], std::strlen(k[1])),
          GMARK_TREE_OK);
      p->sync();
    }
    GLAY_Change change = {live.el(k[0]), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    Context fresh(shadow);
    EXPECT_EQ(flatten(cx.c, env, none), flatten(fresh.c, env, none)) << k[0] << " " << k[1];
  }
}

namespace {

const char * const kFloatBody =
    "<div id=e0><div id=e1><div id=e2></div><div id=e3><div id=e4></div></div></div><div id=e5></div></div>"
    "<div id=e6><div id=e7></div><div id=e8></div></div><div id=e9><div id=e10><div id=e11></div></div></div><div id=e12></div>";

const char * const kFloatSheet =
    "body{width:300px;height:200px} .l{float:left} .r{float:right} .s{float:inline-start} .cl{clear:left} .cr{clear:right}"
    ".cb{clear:both} .w{width:60px} .ww{width:180px} .h{height:25px} .hh{height:70px} .hs{height:4px} .m1{margin-top:15px}"
    ".m2{margin:30px 5px 10px} .m3{margin-top:-20px} .m4{margin-bottom:-12px} .m5{margin-bottom:40px} .p{padding-top:3px}"
    ".q{padding-bottom:2px} .mh{min-height:8px} .fr{display:flow-root} .ov{overflow:auto} .vr{writing-mode:vertical-rl}"
    ".rt{direction:rtl} .re{position:relative;top:7px} .ab{position:absolute;width:9px;height:9px} .n{display:none}"
    ".mt{margin-trim:block} .fx{display:flex}";

const std::vector<const char *> kFloatClasses = {"l w h", "l w h", "r w hh", "r ww h", "s w hs", "l ww", "cl", "cr", "cb", "w", "h", "hh",
    "hs", "m1", "m2", "m3", "m4", "m5", "p", "q", "mh", "fr", "ov", "vr", "rt", "re", "ab", "n", "mt", "fx", ""};

} // namespace

namespace {

// Changes of the classes of the thirteen elements e0 to e12 of `body`, to those of `classes`, and where `words` is not NULL of the text that some of
// them begin with: each layout is that of a new context, and at least `least_hits` boxes came from the cache.
void ClassesEqualScratch(const char * body, const std::string & sheet, const std::vector<const char *> & classes, const char * const * words,
    size_t word_count, size_t least_hits, bool quirks = false, int sequences = 50) {
  std::mt19937 rng(20261221);
  size_t compared = 0, hits = 0, first = 0;
  const GLAY_DocumentMode mode = quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS;
  for (int seq = 0; seq < sequences; seq++) {
    Page live(body, sheet, quirks), shadow(body, sheet, quirks);
    RecycledContext inc(live, false, mode);
    const std::map<const void *, int> names = named(live), shadow_names = named(shadow);
    GLAY_Environment env = viewport(800, 600, 1);
    std::string said;
    for (int step = 0; step < 24; step++) {
      const char * sel = kIds[rng() % 13];
      std::string cls = classes[rng() % classes.size()];
      for (unsigned more = rng() % 3; more > 0; more--) {
        cls += std::string(" ") + classes[rng() % classes.size()];
      }
      first += cls.rfind(classes[0], 0) == 0;
      said += std::string(sel) + "=" + cls + "; ";
      for (const Page * p : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel), nullptr, nullptr, "class", cls.data(), cls.size()), GMARK_TREE_OK);
      }
      std::vector<GLAY_Change> changes{{live.el(sel), GLAY_CHANGE_STYLE}};
      if (words && rng() % 2) {
        const char * other = kIds[rng() % 13];
        const char * text = words[rng() % word_count];
        GMARK_Tree_Node * node = gmark_tree_node_first_child(live.el(other));
        if (node && gmark_tree_node_kind(node) == GMARK_TREE_KIND_TEXT) {
          said += std::string(other) + " \"" + text + "\"; ";
          ASSERT_EQ(gmark_tree_node_set_data(node, text, std::strlen(text)), GMARK_TREE_OK);
          ASSERT_EQ(gmark_tree_node_set_data(gmark_tree_node_first_child(shadow.el(other)), text, std::strlen(text)), GMARK_TREE_OK);
          changes.push_back({node, GLAY_CHANGE_TEXT});
        }
      }
      live.sync();
      shadow.sync();
      ASSERT_EQ(glay_context_changed(inc.c, changes.data(), changes.size(), nullptr), GLAY_OK);
      uint64_t before = glay_context_stats(inc.c).cache_hits;
      inc.refused.features.clear();
      std::vector<double> got = flatten(inc.c, env, names);
      hits += glay_context_stats(inc.c).cache_hits > before;
      Context scratch(shadow, false, mode);
      std::vector<double> want = flatten(scratch.c, env, shadow_names);
      ASSERT_FALSE(want.empty()) << said;
      ASSERT_EQ(got, want) << "sequence " << seq << " step " << step << ": " << said;
      std::vector<std::string> a = inc.refused.features, b = scratch.refused.features;
      std::sort(a.begin(), a.end());
      std::sort(b.begin(), b.end());
      ASSERT_EQ(a, b) << "sequence " << seq << " step " << step << ": " << said;
      compared++;
    }
  }
  EXPECT_EQ(compared, 24u * sequences);
  EXPECT_GT(hits, least_hits) << "the cache answered too rarely for the comparison to measure it";
  EXPECT_GT(first, 10u);
}

} // namespace

// Floats, clear and clearance (CSS 2 9.5): what a float reaches is laid out again when it changes, and nothing is kept
// that it reaches.
TEST(Incremental, EqualsScratchOverFloatsAndClear) {
  ClassesEqualScratch(kFloatBody, kFloatSheet, kFloatClasses, nullptr, 0, 400);
}

// The same with text round the floats, in it and after it.
TEST(Incremental, EqualsScratchOverFloatsInText) {
  const char * body =
      "<div id=e0>XX XXX <span id=e1>X XX</span> XXXX <i id=e2>XX</i> XX X<br>XXX</div>"
      "<div id=e3>X<div id=e4>XXX XX <i id=e5>X</i>XX XXX<b id=e6>XX</b> X</div>XX XX</div>"
      "<div id=e7>XXXX <span id=e8>XX <i id=e9>X</i> XX</span></div><i id=e10>XX</i><div id=e11>XXX XX XXX XXX</div>XX<p id=e12>X</p>";
  const char * const words[] = {"X", "XXX XX XXXX XX ", "XXXXXXXXXXXXXXXXXXXXXXXX ", " ", "XX XX XX XX XX XX XX XX XX XX "};
  ClassesEqualScratch(body, std::string("html{font:10px/10px Ahem}") + kFloatSheet, kFloatClasses, words, sizeof words / sizeof words[0], 50);
}

// Tables and their parts: any of them, or a caption, or a box that holds a table or is beside one, takes other sizes, borders,
// a place among floats or items, or another part's display, in standard and in quirks mode.
TEST(Incremental, EqualsScratchOverTablesAndTheirParts) {
  const char * body =
      "<div id=e0><table id=e1><caption id=e2>XX XXX</caption><col><col id=e3><tr id=e4><td id=e5>XX XXXX<td id=e6>X XX<td>X"
      "<tbody id=e7><tr><td id=e8 colspan=2>XXX X<td rowspan=2>X<tr id=e9><td>XX<td><div id=e10>X XX</div></table><div id=e11>XX XX XX</div>"
      "</div><div id=e12>XX</div>";
  const char * sheet =
      "html{font:10px/10px Ahem} body{width:300px;height:200px} table{font:inherit;border-spacing:1px} .bc{border-collapse:collapse}"
      ".w{width:60px} .ww{width:180px} .wp{width:40%} .h{height:35px} .hp{height:50%} .b{border:3px solid} .bb{border:7px double}"
      ".p{padding:4px} .pp{padding:5%} .vc{visibility:collapse} .n{display:none} .cb{caption-side:bottom} .fx{table-layout:fixed;width:120px}"
      ".va{vertical-align:middle} .vb{vertical-align:baseline} .l{float:left} .it{display:inline-table} .fl{display:flex;height:90px}"
      ".fc{display:flex;flex-direction:column} .gd{display:grid;grid-template-columns:80px 1fr} .ce{display:table-cell} .ro{display:table-row}"
      ".hg{display:table-header-group} .ab{position:absolute;right:5px} .re{position:relative;top:3px} .vr{writing-mode:vertical-rl}"
      ".rt{direction:rtl} .mw{min-width:70px} .xh{max-height:20px} .m{margin:4px auto} .bl{display:block} .sp{border-spacing:6px 3px}";
  const std::vector<const char *> classes = {"b", "bb", "bc", "bc b", "w", "ww", "wp", "h", "hp", "p", "pp", "vc", "n", "cb", "fx", "va",
      "vb", "l", "it", "fl", "fc", "gd", "ce", "ro", "hg", "ab", "re", "vr", "rt", "mw", "xh", "m", "bl", "sp", ""};
  const char * const words[] = {"X", "XXX XX XXXX XX ", "XXXXXXXXXXXXXX ", " ", "XX XX XX XX XX "};
  for (bool quirks : {false, true}) {
    ClassesEqualScratch(body, sheet, classes, words, sizeof words / sizeof words[0], 50, quirks, 15);
  }
}

// What else floats and what else holds floats: floated first letters, initial letters taller than their paragraphs, floats in a ruby
// and in a clamped box, a legend, and a float on each of them come and gone.
TEST(Incremental, EqualsScratchOverTheOtherUsersOfFloats) {
  const char * body =
      "<div id=e0>XX XXX <i id=e1>X</i> XX</div><div id=e2>XX XX <ruby>XX<b id=e3>X</b><rt id=e4>XX</rt></ruby> XXX</div>"
      "<div id=e5>X<div id=e6>XX XXX XX</div><div id=e7>XXX <i id=e8>XX</i> XX</div></div>"
      "<fieldset id=e9><legend id=e10>XX X</legend>XXX XX</fieldset><div id=e11>XX</div>X<p id=e12>XX X</p>";
  const char * const words[] = {"X", "XX", "XXX XX XXXX XX ", " ", "XX XX XX XX XX XX XX XX XX XX "};
  const std::string sheet = std::string("html{font:10px/10px Ahem} fieldset,legend,p{margin:0;padding:0;border:0} fieldset{border-top:4px solid}") + kFloatSheet +
      ".i3::first-letter{initial-letter:3} .i1::first-letter{initial-letter:3 1} .fl::first-letter{float:left;font-size:25px}"
      " .fr2::first-letter{float:right;margin:3px} .lc{line-clamp:2} .lw{display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:3}"
      " .rb{display:ruby} .ra{display:ruby-text} .ind{text-indent:7px;text-align:right} .ct{contain:layout} .nw{white-space:nowrap}";
  std::vector<const char *> classes = kFloatClasses;
  classes.insert(classes.end(), {"i3", "i3", "i3", "i1", "fl", "fl", "fr2", "lc", "lc", "lw", "rb", "ra", "ind", "ind i3", "ct", "nw", "l w h", "r w hh", "l w hs"});
  ClassesEqualScratch(body, sheet, classes, words, sizeof words / sizeof words[0], 50);
}

// ---- in fragmentainers ----

using fragments::Parts;

// Boxes and lines that break, changed between one layout and the next: what is laid out from the kept answers and with tokens made
// anew is what a new context lays out, in fragmentainers of a height of their own each time.
TEST(Incremental, EqualsScratchInFragmentainers) {
  const char * const ids = "sabcdefpyz";
  const std::string sheet = Parts::sheet();
  size_t compared = 0, broken = 0;
  for (unsigned seq = 0; seq < 40; seq++) {
    std::mt19937 rng(seq + 77);
    Parts now(rng);
    fragments::Flow live(now.body(), sheet);
    for (int step = 0; step < 12; step++) {
      const int i = static_cast<int>(rng() % 10), k = static_cast<int>(rng() % 10);
      std::vector<GLAY_Change> changes;
      now.cls[i] = Parts::a_class(rng);
      GMARK_Tree_Node * e = live.p.el((std::string("#") + ids[i]).c_str());
      ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "class", now.cls[i].data(), now.cls[i].size()), GMARK_TREE_OK);
      changes.push_back({e, GLAY_CHANGE_STYLE});
      if (rng() % 2) {
        now.text[k] = Parts::a_text(rng);
        GMARK_Tree_Node * t = gmark_tree_node_first_child(live.p.el((std::string("#") + ids[k]).c_str()));
        ASSERT_EQ(gmark_tree_node_set_data(t, now.text[k].data(), now.text[k].size()), GMARK_TREE_OK);
        changes.push_back({t, GLAY_CHANGE_TEXT});
      }
      live.p.sync();
      ASSERT_EQ(glay_context_changed(live.cx.c, changes.data(), changes.size(), nullptr), GLAY_OK);
      live.refresh();
      const int32_t high = 40 + static_cast<int32_t>(rng() % 200);
      const std::string body = now.body();
      fragments::Flow scratch(body, sheet);
      const fragments::Broken a = fragments::lay(live, fragments::high_of(high * 64)), b = fragments::lay(scratch, fragments::high_of(high * 64));
      ASSERT_EQ(a.result, GLAY_OK) << a.field << " " << high << " " << body;
      ASSERT_EQ(b.result, GLAY_OK) << b.field << " " << high << " " << body;
      ASSERT_EQ(fragments::rects(live, a), fragments::rects(scratch, b)) << seq << "." << step << " " << high << " " << body;
      ASSERT_EQ(a.refused, b.refused) << body;
      compared++;
      broken += a.pieces.size() > 1;
    }
  }
  EXPECT_EQ(compared, 480u);
  EXPECT_GT(broken, 400u);
}

// The same where floats and positioned boxes go on, and where boxes come and go among them, which makes the boxes of their parents again.
TEST(Incremental, EqualsScratchWhereFloatsAndPositionedBoxesGoOn) {
  const char * const ids = "sabcdefpyz";
  const std::string sheet = Parts::sheet() +
      " .fl{float:left;width:30px;height:90px} .fc{float:right;width:40px} .ps{position:absolute;width:10px;height:130px} .pt{position:absolute;width:10px;height:20px;top:150px}"
      " .rl{position:relative} .nw{float:left;width:50px;box-decoration-break:clone;border:3px solid}";
  const char * const extra[] = {"fl", "fc", "fl h", "fc hh", "ps", "pt", "rl", "rl cl b", "nw", "fc bk"};
  size_t compared = 0, broken = 0, went = 0;
  for (unsigned seq = 0; seq < 40; seq++) {
    std::mt19937 rng(seq + 501);
    Parts now(rng);
    for (int i = 0; i < 10; i++) {
      now.cls[i] = rng() % 2 ? extra[rng() % 10] : now.cls[i];
    }
    fragments::Flow live(now.body(), sheet);
    int added[10] = {0};
    std::string body = now.body();
    // The body as the edits so far have it: an added box is the last child of its parent.
    auto edited = [&]() {
      std::string out = now.body();
      for (int i = 0; i < 10; i++) {
        const std::string open = std::string("<div id=") + ids[i] + " class=\"" + now.cls[i] + "\">" + now.text[i];
        for (int n = 0; n < added[i]; n++) {
          out.insert(out.find(open) + open.size(), "<div class=\"fl\">X</div>");
        }
      }
      return out;
    };
    for (int step = 0; step < 12; step++) {
      const int i = static_cast<int>(rng() % 10), k = static_cast<int>(rng() % 10);
      std::vector<GLAY_Change> changes;
      now.cls[i] = rng() % 2 ? extra[rng() % 10] : Parts::a_class(rng);
      GMARK_Tree_Node * e = live.p.el((std::string("#") + ids[i]).c_str());
      ASSERT_EQ(gmark_tree_element_set_attribute(e, nullptr, nullptr, "class", now.cls[i].data(), now.cls[i].size()), GMARK_TREE_OK);
      changes.push_back({e, GLAY_CHANGE_STYLE});
      // A float put in after the text of #ids[k], or one put there earlier taken out.
      GMARK_Tree_Node * parent = live.p.el((std::string("#") + ids[k]).c_str());
      GMARK_Tree_Node * text = gmark_tree_node_first_child(parent);
      if (added[k] && rng() % 2) {
        ASSERT_EQ(gmark_tree_remove(gmark_tree_node_next_sibling(text)), GMARK_TREE_OK);
        added[k]--;
      }
      else {
        GMARK_Tree_Node * box = nullptr, * x = nullptr;
        ASSERT_EQ(gmark_tree_create_element(live.p.markup, GMARK_TREE_NS_HTML, nullptr, "div", &box), GMARK_TREE_OK);
        ASSERT_EQ(gmark_tree_element_set_attribute(box, nullptr, nullptr, "class", "fl", 2), GMARK_TREE_OK);
        ASSERT_EQ(gmark_tree_create_text(live.p.markup, "X", 1, &x), GMARK_TREE_OK);
        ASSERT_EQ(gmark_tree_append_child(box, x), GMARK_TREE_OK);
        ASSERT_EQ(gmark_tree_insert_before(parent, box, gmark_tree_node_next_sibling(text)), GMARK_TREE_OK);
        added[k]++;
      }
      changes.push_back({parent, GLAY_CHANGE_CHILDREN});
      live.p.sync();
      ASSERT_EQ(glay_context_changed(live.cx.c, changes.data(), changes.size(), nullptr), GLAY_OK);
      live.refresh();
      const int32_t high = 40 + static_cast<int32_t>(rng() % 200);
      body = edited();
      fragments::Flow scratch(body, sheet);
      const fragments::Broken a = fragments::lay(live, fragments::high_of(high * 64)), b = fragments::lay(scratch, fragments::high_of(high * 64));
      ASSERT_EQ(a.result, b.result) << a.field << " " << b.field << " " << high << " " << body;
      ASSERT_EQ(fragments::rects(live, a), fragments::rects(scratch, b)) << seq << "." << step << " " << high << " " << body;
      ASSERT_EQ(a.refused, b.refused) << body;
      compared++;
      broken += a.result == GLAY_OK && a.pieces.size() > 1;
      went += a.result == GLAY_OK && a.refused.empty() && a.pieces.size() > 1;
    }
  }
  EXPECT_EQ(compared, 480u);
  EXPECT_GT(broken, 350u);
  EXPECT_GT(went, 300u);
}

namespace {

// #e12 stays as it is: what is after everything. #e1 is an inline box in a flow, in which it may go into a flow itself.
const char * const kRegionBody =
    "<div id=e0 class=x>XX <span id=e1>XX XX</span> XX</div><div id=e2 class=x><div id=e3>XXX XX</div><div id=e4>X</div></div><div id=e5 class=r></div>"
    "<div id=e6><div id=e7 class=r></div><div id=e8 class=y>XX XX XX</div></div><div id=e9 class=q></div>"
    "<div id=e10 class=x>X<div id=e11 class=q></div></div><div id=e12>XX</div>";

const char * const kRegionSheet =
    "body{font:10px/10px Ahem} .x{flow-into:x} .y{flow-into:y} .r{flow-from:x} .q{flow-from:y} .h{height:15px} .t{height:40px} .w{width:30px}"
    ".mx{max-height:25px} .fb{region-fragment:break} .br{break-before:region} .cl{contain:layout} .n{display:none} .op{opacity:.5}"
    ".rel{position:relative;top:3px} .fl{float:left} .fx{display:flex} .gd{display:grid} .pl{padding:5%} .ph{height:50%}"
    ".mc{columns:2;column-gap:2px} .cf{column-fill:auto;height:30px} .ds{continue:discard} .i{display:inline}"
    ".pb::before{flow-from:x;display:block;height:15px} .pa::after{flow-from:y;display:block}";

const char * const kRegionClasses[] = {"", "x", "y", "r", "q", "r h", "q h", "r t", "q t", "r w", "q w", "r h fb", "q h fb", "r mx", "q mx", "x br", "y br",
    "x n", "r n", "r cl", "q cl", "op", "x op", "rel", "x rel", "fl", "r fl", "q fl w", "fx", "gd", "x fx", "r pl", "x pl", "x ph", "h", "x h", "mc", "mc cf", "r mc", "r mc cf", "q mc", "q mc cf", "r h ds", "x mc cf", "x i", "y i", "i", "pb", "pa", "x pb", "y pa", "pb pa h"};

} // namespace

// The elements of flows, their regions and what is round them come, go and change.
TEST(Incremental, EqualsScratchOverNamedFlowsAndRegions) {
  std::mt19937 rng(20261223);
  size_t compared = 0, hits = 0, flows = 0, whole = 0;
  for (int seq = 0; seq < 40; seq++) {
    Page live(kRegionBody, kRegionSheet, false, true), shadow(kRegionBody, kRegionSheet, false, true);
    RecycledContext inc(live, false);
    const std::map<const void *, int> names = named(live), shadow_names = named(shadow);
    GLAY_Environment env = viewport(200, 300, 1);
    flatten_placed(inc.c, env, names);
    for (int step = 0; step < 16; step++) {
      if (rng() % 8 == 0) {
        env = viewport(60 + rng() % 200, 100 + rng() % 300, env.version + 1);
      }
      else {
        const char * sel = kIds[rng() % 12];
        const char * cls = kRegionClasses[rng() % (sizeof kRegionClasses / sizeof kRegionClasses[0])];
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel), nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
          p->sync();
        }
        const GLAY_Change change = {live.el(sel), GLAY_CHANGE_STYLE};
        ASSERT_EQ(glay_context_changed(inc.c, &change, 1, nullptr), GLAY_OK);
      }
      const uint64_t before = glay_context_stats(inc.c).cache_hits;
      const std::vector<double> got = flatten_placed(inc.c, env, names);
      hits += glay_context_stats(inc.c).cache_hits > before;
      Context scratch(shadow, false);
      const std::vector<double> want = flatten_placed(scratch.c, env, shadow_names);
      ASSERT_FALSE(want.empty()) << "sequence " << seq << " step " << step;
      ASSERT_EQ(got, want) << "sequence " << seq << " step " << step;
      size_t n = 0, m = 0;
      const GLAY_Region * a = glay_context_regions(inc.c, &n), * b = glay_context_regions(scratch.c, &m);
      ASSERT_EQ(n, m);
      for (size_t i = 0; i < n; i++) {
        EXPECT_EQ(names.at(a[i].element), shadow_names.at(b[i].element));
        EXPECT_EQ(a[i].state, b[i].state) << "sequence " << seq << " step " << step << " region " << i;
      }
      flows += n > 0;
      whole += n > 0 && scratch.refused.features.empty();
      compared++;
    }
  }
  EXPECT_EQ(compared, 640u);
  EXPECT_GT(hits, 50u);
  EXPECT_GT(flows, 300u);
  EXPECT_GT(whole, 100u) << "of those, layouts in which nothing is refused";
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

// Nested elements of every kind of box a language or a decoration comes down through, and some it does not.
const char * const kInheritingBody =
    "<div id=e0><div id=e1><div id=e2>abcdef <span id=e3>abcdef <b id=e4>abcdef</b></span></div></div>"
    "<div id=e5><div id=e6><i id=e7>abcdef</i></div></div></div><div id=e8><div id=e9><q id=e10>abcdef</q></div>"
    "<div id=e11><div id=e12>abcdef</div></div></div>";

const char * const kInheritingSheet =
    "body{font:10px/10px Ahem;width:50px;hyphens:auto} .u{text-decoration-line:underline} .o{text-decoration-line:overline}"
    ".c{display:contents} .ib{display:inline-block;width:50px} .ibu{display:inline-block;width:50px;"
    "text-decoration-line:underline} .f{float:left;width:50px} .fu{float:left;width:50px;text-decoration-line:underline}"
    ".n{display:none} .fl::first-line{text-decoration-line:line-through} .pad{padding-left:3px}";

const char * const kInheriting[] = {"", "", "u", "u", "o", "c", "ib", "ibu", "f", "fu", "n", "fl", "pad"};
const char * const kLanguages[] = {"en", "de", "en-GB", "", nullptr};

// The fragments, then of every line's runs what decorates them.
std::vector<double> flatten_inherited(GLAY_Context * c, const GLAY_Environment & env, const std::map<const void *, int> & nodes,
    size_t * decorated) {
  std::vector<double> out = flatten(c, env, nodes);
  GLAY_LayoutResult * res = nullptr;
  EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
  if (!res) {
    return out;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    GLAY_TextRun run;
    for (size_t i = 0; glay_text_run(f, i, &run); i++) {
      out.push_back(-2);
      for (size_t k = 0; k < run.decoration_count; k++) {
        auto found = nodes.find(glay_box_node(run.decorations[k].box));
        out.push_back((found == nodes.end() ? -1 : found->second) + (run.decorations[k].first_line ? 100 : 0));
        ++*decorated;
      }
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

// `n` and what is in it that has its language from it.
void language_changed(GMARK_Tree_Node * n, std::vector<GLAY_Change> * changes) {
  changes->push_back({n, GLAY_CHANGE_STYLE});
  for (GMARK_Tree_Node * k = gmark_tree_node_first_child(n); k; k = gmark_tree_node_next_sibling(k)) {
    GMARK_Tree_Attribute at;
    if (gmark_tree_node_kind(k) == GMARK_TREE_KIND_ELEMENT && !gmark_tree_element_get_attribute(k, nullptr, "lang", &at)) {
      language_changed(k, changes);
    }
  }
}

} // namespace

namespace {

// Whether each decoration of each run under `f` has the style its box has now; `n` counts them.
bool styles_are_now(const GLAY_Fragment * f, size_t & n) {
  bool ok = true;
  GLAY_TextRun r;
  for (size_t i = 0; glay_text_run(f, i, &r); i++) {
    for (size_t k = 0; k < r.decoration_count; k++, n++) {
      ok = ok && r.decorations[k].style == glay_box_style(r.decorations[k].box);
    }
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    ok = styles_are_now(glay_fragment_child(f, i), n) && ok;
  }
  return ok;
}

} // namespace

// The style that decorates a text is that of a box round it, whose change need not lay the text out again.
TEST(Incremental, ADecorationHasTheStyleItsBoxHasNow) {
  for (const char * body : {"<div id=a class=u><p id=p>XX</p></div>", "<div><span id=a class=u><p id=p>XX</p></span></div>"}) {
    Page live(body, ".u{text-decoration:underline red} .v{text-decoration:underline blue}");
    Context cx(live);
    GLAY_Environment env = viewport(800, 600, 1);
    for (const char * value : {"u", "v", "u"}) {
      GMARK_Tree_Node * n = live.el("#a");
      ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", value, 1), GMARK_TREE_OK);
      live.sync();
      const GLAY_Change change = {n, GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      GLAY_LayoutResult * result = nullptr;
      GLAY_Error error;
      ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &error), GLAY_OK) << error.message;
      size_t count = 0;
      EXPECT_TRUE(styles_are_now(glay_layout_result_fragment(result), count)) << body << value;
      EXPECT_EQ(count, 1u) << body << value;
      glay_layout_result_unref(result);
    }
  }
}

// What a text has from the elements round it: its language, which its patterns are chosen by, and its decorations. Both are
// kept rather than asked of every ancestor again, so a change on one far above has to be seen.
TEST(Incremental, EqualsScratchOverLanguagesAndDecorationsOfAncestors) {
  static const char en[] = "c1d", de[] = "b1c";
  GLAY_HyphenationPatterns hyph[2] = {};
  hyph[0].language = "en";
  hyph[0].patterns = en;
  hyph[0].patterns_length = sizeof en - 1;
  hyph[1].language = "de";
  hyph[1].patterns = de;
  hyph[1].patterns_length = sizeof de - 1;
  const auto context = [&](const Page & p) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.strict = false; // (a language without patterns is refused, and laid out without them)
    o.refused = [](void *, const GLAY_Refusal *) {};
    o.hyphenation = hyph;
    o.hyphenation_count = 2;
    GLAY_Context * c = nullptr;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    return c;
  };
  std::mt19937 rng(20261222);
  size_t languages = 0, decorations = 0, decorated = 0, kept = 0;
  for (int seq = 0; seq < 20; seq++) {
    Page live(kInheritingBody, kInheritingSheet), shadow(kInheritingBody, kInheritingSheet);
    const std::map<const void *, int> names = named(live), shadow_names = named(shadow);
    GLAY_Context * inc = context(live);
    GLAY_Environment env = viewport(800, 600, 1);
    std::vector<double> last = flatten_inherited(inc, env, names, &decorated);
    for (int step = 0; step < 16; step++) {
      const char * sel = kIds[rng() % 13];
      const bool language = rng() % 2;
      const char * value = language ? kLanguages[rng() % 5] : kInheriting[rng() % 13];
      for (Page * p : {&live, &shadow}) {
        GMARK_Tree_Node * n = p->el(sel);
        if (value) {
          ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, language ? "lang" : "class", value, std::strlen(value)),
              GMARK_TREE_OK);
        }
        else {
          gmark_tree_element_remove_attribute(n, nullptr, "lang");
        }
        p->sync();
      }
      std::vector<GLAY_Change> changes;
      if (language) {
        language_changed(live.el(sel), &changes);
      }
      else {
        changes.push_back({live.el(sel), GLAY_CHANGE_STYLE});
      }
      ASSERT_EQ(glay_context_changed(inc, changes.data(), changes.size(), nullptr), GLAY_OK);
      const uint64_t builds = glay_context_stats(inc).box_builds;
      std::vector<double> got = flatten_inherited(inc, env, names, &decorated);
      kept += glay_context_stats(inc).box_builds == builds;
      GLAY_Context * scratch = context(shadow);
      std::vector<double> want = flatten_inherited(scratch, env, shadow_names, &decorated);
      glay_context_destroy(scratch);
      ASSERT_EQ(got, want) << "sequence " << seq << " step " << step << ": " << sel << (language ? " lang " : " class ")
                           << (value ? value : "removed");
      (language ? languages : decorations) += want != last;
      last = want;
    }
    glay_context_destroy(inc);
  }
  EXPECT_GT(languages, 30u) << "changes of a language that changed the layout";
  EXPECT_GT(decorations, 30u);
  EXPECT_GT(decorated, 1000u);
  EXPECT_GT(kept, 10u) << "steps that kept the boxes";
}
