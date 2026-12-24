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

// AL-12's "allocation failure is a code path" over a whole layout: each allocation is failed in turn, in a first layout
// and in a relayout after changes. Every failure is GLAY_ERR_OOM, nothing leaks, a result already given stays as it
// was, and the same context laid out again with memory gives what a new one gives.

#include "../test_helpers.h"
#include <ghoti.io/layout/cssom.h>

#include <cstdlib>
#include <string>
#include <vector>

namespace {

struct Budget {
  long count = 0, fail_at = -1, live = 0;
  bool failed = false;
  bool take() {
    if (count++ != fail_at) {
      return true;
    }
    failed = true;
    return false;
  }
  static void * m(void * c, size_t n) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::malloc(n ? n : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * z(void * c, size_t n, size_t size) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * r(void * c, void * old, size_t n) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::realloc(old, n ? n : 1) : nullptr;
    b->live += !old && q;
    return q;
  }
  static void f(void * c, void * q) {
    static_cast<Budget *>(c)->live -= q != nullptr;
    std::free(q);
  }
};

// One page for each group of features: a sweep's time grows with the square of a page's size. Every page has the
// container #a, whose width the relayout changes, and the text of #b.
struct Sample {
  const char * body, * sheet;
};

const Sample kPages[] = {
    {"<div id=a class=cq><div id=b>XXXX XX XXXX</div></div>",
        ".cq{container-type:inline-size} @container (width < 200px) { #b {height:30px} }"},
    {"<div id=a><div id=b>XXXX XX XXXX</div></div><ol><li>X</ol>",
        "#b::first-letter{font-size:20px} #b::first-line{letter-spacing:1px} li::before{content:counter(list-item) '. '}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div><ruby>XX<rt>XXX</rt></ruby> <span style='display:inline-block'>XX</span></div>",
        ""},
    {"<div id=a><div id=b>XXXX XX XXXX</div></div><div class=ov><div style='transform:translateX(3px)'>XXXXXXXXXX</div></div>",
        "#a{line-clamp:1} .ov{overflow:scroll;width:60px;height:20px;text-overflow:ellipsis}"},
    {"<div id=a><i></i><div id=b>XXXX XX XXXX</div>XX XX<i></i> XX<i style=height:9px></i><br clear=all>X</div>", "i{float:left;width:90px;height:20px}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div><div class=m>XX<i></i>X<i class=c></i><br>XX</div><div class=m><i></i><i></i><div>X</div></div></div>",
        ".m{width:max-content}i{float:left;width:30px;height:9px}.c{clear:left}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div><i></i><i class=c></i><div class=r>X</div><div><div class='r w'>X</div></div><div class=m><i></i>XX<div>X</div></div></div>",
        ".r{display:flow-root;height:12px}.w{width:90%;margin-top:3px}.m{width:max-content}i{float:left;width:30px;height:9px}.c{clear:left;width:50px}"},
    {"<div id=a><table><tr><td id=b>XXXX XX XXXX<tr><td>X.XX<tr><td>XX</table></div>", "td{text-align:'.'}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div></div><details open><summary>X</summary>XX</details>", ""},
    {"<div id=a><div id=b>XXXX XX XXXX</div><math><mstack><mscarries crossout=updiagonalstrike><mn>1</mn></mscarries><msrow class=r><mn>12</mn><mspace class=o></mspace></msrow>"
     "<msline></msline></mstack></math></div>",
        ".r{position:relative}.o{position:absolute;width:3px;height:4px}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div><math display=block infixlinebreakstyle=duplicate><mn id=t>1</mn><mstyle indentalign=id indenttarget=t><mo linebreak=newline>+</mo>"
     "<mrow><mn>1</mn><mo linebreak=newline>+</mo></mrow><mn>1</mn></mstyle></math></div>",
        ""},
    {"<div id=a><div id=b>XXXX XX XXXX</div><div class=c><math display=block infixlinebreakstyle=duplicate><mrow><mn>1</mn><mo linebreak=newline>+</mo><mn>1</mn></mrow>"
     "<mo linebreak=newline>+</mo><mn>1</mn></math></div></div>",
        ".c{column-count:3;column-fill:auto;height:12px}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div><p>X</p><p>X</p></div>", "#a{continue:discard;max-lines:3;block-ellipsis:ellipsis}"},
    {"<div id=a><div id=b>XXXX XX XXXX</div><div class=c><p>X<br>X<br>X</p><div class=c><p>X<br>X</p><p class=s>X</p><p>X</p></div></div></div>",
        ".c{column-count:2;height:40px;column-rule:1px solid}.s{column-span:all}"},
};

const char * const kSheet = "body{font:10px/10px Ahem;width:300px}";

std::vector<double> flatten(const GLAY_LayoutResult * res) {
  std::vector<double> out;
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    GLAY_LogicalSize s = glay_fragment_size(f);
    GLAY_LogicalRect v = glay_fragment_overflow(f);
    for (GLAY_Unit u : {s.inline_size, s.block_size, v.offset.inline_offset, v.offset.block_offset, v.size.inline_size,
             v.size.block_size}) {
      out.push_back(glay_unit_to_px(u));
    }
    out.push_back((double)glay_fragment_child_count(f));
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      out.push_back(glay_unit_to_px(at.inline_offset));
      out.push_back(glay_unit_to_px(at.block_offset));
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  return out;
}

GLAY_Context * create(Page & p, const GLAY_Allocator * a, GLAY_Result * r) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.math_extensions = GLAY_MATH_EXTENSION_ELEMENTARY | GLAY_MATH_EXTENSION_LINEBREAK;
  o.tree = p.t();
  o.registry = registry();
  o.allocator = a;
  GLAY_Context * c = nullptr;
  *r = glay_context_create(&o, &c, nullptr);
  return c;
}

// The layout of the page as it now is, by a new context with memory.
std::vector<double> scratch(Page & p) {
  GLAY_Result r;
  GLAY_Context * c = create(p, nullptr, &r);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  std::vector<double> out = res ? flatten(res) : std::vector<double>();
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  return out;
}

void edit(Page & p, const char * style, const char * text) {
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_node_set_data(gmark_tree_node_first_child(p.el("#b")), text, std::strlen(text)), GMARK_TREE_OK);
  p.sync();
}

// The page the sweeps share, as first made and as changed, and what a new context with memory gives for each. A round
// that changes it puts it back.
struct Shared {
  Page page;
  std::vector<double> first, changed;
  explicit Shared(const Sample & sample) : page(sample.body, std::string(kSheet) + sample.sheet) {
    edit(page, "width:150px", "XX XXXXXXXX XX XXXX");
    changed = scratch(page);
    edit(page, "width:300px", "XXXX XX XXXX");
    first = scratch(page);
  }
};

void change(Shared & s, GLAY_Context * c) {
  edit(s.page, "width:150px", "XX XXXXXXXX XX XXXX");
  GLAY_Change changes[] = {{s.page.el("#a"), GLAY_CHANGE_STYLE},
      {gmark_tree_node_first_child(s.page.el("#b")), GLAY_CHANGE_TEXT}};
  ASSERT_EQ(glay_context_changed(c, changes, 2, nullptr), GLAY_OK);
}

// Fail allocation k of the first layout (relayout false) or of the one after a change; true once k is past them all.
bool round(Shared & s, long k, bool relayout, long * ooms) {
  Page & p = s.page;
  Budget budget;
  GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
  if (!relayout) {
    budget.fail_at = k;
  }
  GLAY_Result r;
  GLAY_Context * c = create(p, &a, &r);
  if (r != GLAY_OK) {
    EXPECT_EQ(r, GLAY_ERR_OOM) << "allocation " << k;
    EXPECT_EQ(budget.live, 0) << "allocation " << k;
    ++*ooms;
    return false;
  }
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * before = nullptr;
  GLAY_Error e{};
  if (relayout) {
    EXPECT_EQ(glay_context_layout(c, &env, &before, &e), GLAY_OK);
    change(s, c);
    budget.fail_at = budget.count + k;
  }
  GLAY_LayoutResult * res = nullptr;
  r = glay_context_layout(c, &env, &res, &e);
  const bool failed = budget.failed;
  if (r != GLAY_OK) {
    EXPECT_EQ(r, GLAY_ERR_OOM) << "allocation " << k << ": " << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
    ++*ooms;
    budget.fail_at = -1;
    r = glay_context_layout(c, &env, &res, &e);
    EXPECT_EQ(r, GLAY_OK) << "retry after allocation " << k << ": " << (e.message ? e.message : "");
    if (r == GLAY_OK) {
      EXPECT_EQ(flatten(res), relayout ? s.changed : s.first) << "retry after allocation " << k;
    }
  }
  // And a layout that succeeds with an allocation refused gives the whole answer.
  else if (res) {
    EXPECT_EQ(flatten(res), relayout ? s.changed : s.first) << "allocation " << k;
  }
  if (before) {
    EXPECT_EQ(flatten(before), s.first) << "the earlier result, allocation " << k;
  }
  glay_layout_result_unref(before);
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  if (relayout) {
    edit(p, "width:300px", "XXXX XX XXXX");
  }
  EXPECT_EQ(budget.live, 0) << "allocation " << k;
  return !failed;
}

void sweep(const Sample & sample, bool relayout) {
  Shared s(sample);
  ASSERT_FALSE(s.first.empty());
  ASSERT_NE(s.first, s.changed);
  long ooms = 0, k = 0;
  while (!round(s, k, relayout, &ooms) && !::testing::Test::HasFailure()) {
    ASSERT_LT(++k, 200000);
  }
  EXPECT_GT(ooms, 50) << "the sweep reached too few allocations to be one of a layout";
}

} // namespace

TEST(OutOfMemory, EveryAllocationOfAFirstLayout) {
  for (const Sample & sample : kPages) {
    SCOPED_TRACE(sample.body);
    sweep(sample, false);
  }
}

TEST(OutOfMemory, EveryAllocationOfARelayout) {
  for (const Sample & sample : kPages) {
    SCOPED_TRACE(sample.body);
    sweep(sample, true);
  }
}

// The view timeline of a subject in sticky boxes is measured when its style is read, with the allocators of the layout
// (the fragments') and of the CSSOM object.
TEST(OutOfMemory, EveryAllocationOfAStickyViewTimelineRead) {
  Budget budget;
  GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
  GLAY_CSSOMOptions options = glay_cssom_options_default();
  options.allocator = &a;
  GLAY_CSSOM * cssom = nullptr;
  ASSERT_EQ(glay_cssom_create(&options, &cssom, nullptr), GLAY_OK);
  {
    Page page("<div id=s><div style=height:150px></div><div style=height:100px><div style=position:sticky;top:10px>"
              "<div id=t><i id=r></i></div></div></div><div style=height:200px></div></div>",
        "@keyframes k{from{opacity:0}to{opacity:1}} #s{overflow:hidden;height:100px} "
        "#t{height:20px;view-timeline:--t} #r{display:block;animation:k linear both;animation-timeline:--t}",
        false, false, nullptr, nullptr, nullptr, glay_cssom_interface(cssom));
    GLAY_Result r;
    GLAY_Context * context = create(page, &a, &r);
    ASSERT_EQ(r, GLAY_OK);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * result = nullptr;
    ASSERT_EQ(glay_context_layout(context, &env, &result, nullptr), GLAY_OK);
    ASSERT_EQ(glay_cssom_set_layout(cssom, context, result, &env, nullptr), GLAY_OK);
    auto read = [&](std::string * out) {
      GMARK_CSSOM_Decl * decl = nullptr;
      char * text = nullptr;
      size_t length = 0;
      GMARK_CSS_Status st = gmark_cssom_computed_style(page.doc, page.el("#r"), nullptr, 0, &decl);
      if (st == GMARK_CSS_OK) {
        st = gmark_cssom_decl_get_property_value(decl, "opacity", 7, &text, &length);
      }
      *out = text ? std::string(text, length) : "";
      gmark_cssom_buffer_free(nullptr, text);
      gmark_cssom_decl_release(decl);
      return st;
    };
    std::string whole, got;
    ASSERT_EQ(read(&whole), GMARK_CSS_OK);
    const long live = budget.live;
    long ooms = 0;
    for (long k = 0; k < 10000; k++) {
      glay_cssom_scrolled(cssom); // so that the read measures again
      budget.failed = false;
      budget.fail_at = budget.count + k;
      GMARK_CSS_Status st = read(&got);
      budget.fail_at = -1;
      EXPECT_EQ(budget.live, live) << "allocation " << k;
      if (!budget.failed) {
        break;
      }
      if (st == GMARK_CSS_OK) {
        EXPECT_EQ(got, whole) << "allocation " << k;
      }
      else {
        EXPECT_EQ(st, GMARK_CSS_E_OOM) << "allocation " << k;
        ooms++;
      }
    }
    EXPECT_GE(ooms, 6) << "the stretches take at least six allocations";
    glay_layout_result_unref(result);
    glay_context_destroy(context);
  }
  glay_cssom_destroy(cssom);
  EXPECT_EQ(budget.live, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
