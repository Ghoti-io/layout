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
// scroll containers, containment and transforms. After every edit the whole fragment tree of the context that was told
// of it equals that of a new context. It is seen to fail: an edit not reported leaves the two apart.

#include "../test_helpers.h"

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
    ".n{display:none} .rb{display:ruby} .vr{writing-mode:vertical-rl;height:60px} .ib{display:inline-block}";

const char * const kClasses[] = {"", "cq", "cqs", "w1", "w2", "w3", "w4", "w5", "cq w1", "cq w2", "cq w4", "cq w5",
    "cqs w3", "lc", "ov", "oh", "ct", "cl", "cs", "cv", "tf", "tr", "p3", "z", "op", "n", "rb", "vr", "ib"};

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

// A change that leaves the element's own box of the same kind can still change what is under it: `block ruby` puts an
// anonymous ruby container around the content (CSS Display 3, 2), as the root's `ruby` does, which is blockified to it;
// and `zoom` multiplies every used length below (CSS Viewport 1).
TEST(Incremental, AChangeThatReachesDescendants) {
  struct {
    const char * body, * selector;
  } const cases[] = {{"<div id=a><div>XX</div></div>", "#a"}, {"", "html"}, {"<div>XX</div>", "html"}};
  for (const auto & k : cases) {
    for (const char * display : {"display:block ruby", "display:ruby", "display:flow-root", "display:list-item", "zoom:2"}) {
      g_measure.clear();
      Page live(k.body, "body{font:10px/10px Ahem}"), shadow(k.body, "body{font:10px/10px Ahem}");
      Context cx(live);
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

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
