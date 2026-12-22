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

// Fractions, radicals, spaces and padding in a formula: what is drawn, what a schema does with the wrong children, a font
// that cannot give what is asked, lengths at the ends of the range, that an edit (an attribute's too) lays out as from
// scratch, and that a deep one takes no stack and time as its size. Where the boxes stand is the corpus's
// (tools/corpus/cases/math-*); the arithmetic has its own suites.

#include "../small_stack.h"
#include "../test_helpers.h"

#include <ghoti.io/layout/math.h>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/flow_internal.h"
#include "../../src/flow/math_internal.h"
}

#include <algorithm>
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../math_fonts.h"

namespace {

// A family with a dot in its name is that file of third_party/fonts; every other is Ahem.
GLAY_Result match(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static std::map<std::string, const GFNT_Face *> kept;
  const std::string family = query->family_count ? query->families[0] : "";
  const GFNT_Face *& face = kept[family.find('.') == std::string::npos ? "" : family];
  if (!face) {
    face = family.find('.') == std::string::npos ? glay_test_ahem() : math_fonts::pinned("../" + family);
  }
  out->faces = &face;
  out->variations = nullptr;
  out->count = face ? 1 : 0;
  return GLAY_OK;
}

const GLAY_Fonts * fonts() {
  static GLAY_Fonts t{};
  t.size = sizeof t;
  t.match = &match;
  return &t;
}

// 1000px is a font unit to a pixel in STIX: the axis at 258, a rule 68 thick.
const char * const kStix = "body{font:20px/1 Ahem}math{font:1000px 'STIXTwoMath-Regular.otf'}";
// The radical sign is boxes, 10px.
const char * const kBoxes = "body{font:20px/1 Ahem}math{font:10px 'radical-boxes.otf'}";

// A page with the hints of MathML's own attributes (`width`, `height`, `mathsize`, `displaystyle`), as a browser has them.
struct MathPage : Page {
  MathPage(const std::string & body, const std::string & sheet, bool user_agent = true)
      : Page(body, sheet, false, user_agent, fonts(), nullptr, nullptr, nullptr, nullptr, user_agent) {
    EXPECT_EQ(gmark_cssom_document_register_mathml_presentational_hints(doc, nullptr), GMARK_CSS_OK);
    sync();
  }
};

struct Laid {
  MathPage page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  explicit Laid(const std::string & body, const std::string & sheet = kStix, bool user_agent = true)
      : page(body, sheet, user_agent), context(page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts()) {
    const GLAY_Environment env = viewport(4000, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  const GLAY_Fragment * at(const char * selector) const {
    const GMARK_Tree_Node * node = page.el(selector);
    std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(result));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      const GLAY_Box * b = glay_fragment_box(f);
      if (b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        return f;
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    return nullptr;
  }
  std::vector<GLAY_MathItem> items(const char * selector) const {
    const GLAY_Fragment * f = at(selector);
    EXPECT_NE(f, nullptr) << selector;
    const GLAY_FragmentMath * m = f ? glay_fragment_math(f) : nullptr;
    return m ? std::vector<GLAY_MathItem>(m->items, m->items + m->count) : std::vector<GLAY_MathItem>();
  }
};

double Px(GLAY_Unit u) {
  return static_cast<double>(glay_unit_to_raw(u)) / 64;
}

std::vector<double> rect(const GLAY_MathItem & i) {
  return {Px(i.rect.offset.inline_offset), Px(i.rect.offset.block_offset), Px(i.rect.size.inline_size), Px(i.rect.size.block_size)};
}

std::vector<double> size(const GLAY_Fragment * f) {
  return {Px(glay_fragment_size(f).inline_size), Px(glay_fragment_size(f).block_size)};
}

std::string space(double width, double height, double depth = 0) {
  return "<mspace width='" + std::to_string(width) + "px' height='" + std::to_string(height) + "px' depth='" + std::to_string(depth) + "px'></mspace>";
}

const std::string k100 = space(100, 1000), k300 = space(300, 1000);

// Every fragment: its box's place among the elements, its size, where it stands and what it draws.
std::vector<int64_t> flatten(const Page & p, GLAY_Context * c, int names_count) {
  std::vector<int64_t> out;
  std::map<const void *, int> names;
  for (int i = 0; i < names_count; i++) {
    names[p.el(("#e" + std::to_string(i)).c_str())] = i;
  }
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  if (!res) {
    return out;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  const auto add = [&](GLAY_Unit u) { out.push_back(glay_unit_to_raw(u)); };
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    const auto at = names.find(b ? glay_box_node(b) : nullptr);
    out.push_back(at == names.end() ? -1 : at->second);
    add(glay_fragment_size(f).inline_size);
    add(glay_fragment_size(f).block_size);
    const GLAY_FragmentMath * m = glay_fragment_math(f);
    for (size_t i = 0; m && i < m->count; i++) {
      const GLAY_MathItem & it = m->items[i];
      out.push_back(it.kind);
      for (GLAY_Unit u : {it.rect.offset.inline_offset, it.rect.offset.block_offset, it.rect.size.inline_size, it.rect.size.block_size, it.ascent}) {
        add(u);
      }
      GLAY_MathGlyphs g;
      GLAY_MathPlacedGlyph one;
      for (bool any = glay_math_glyphs(f, i, &g); any && glay_math_glyphs_next(&g, &one);) {
        out.push_back(one.glyph);
        out.push_back(static_cast<int64_t>(one.x * 64));
        out.push_back(static_cast<int64_t>(one.y * 64));
      }
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      add(glay_fragment_child_offset(f, i).inline_offset);
      add(glay_fragment_child_offset(f, i).block_offset);
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

GMARK_Tree_Node * append(Page & p, GMARK_Tree_Node * parent, const char * name) {
  GMARK_Tree_Node * n = nullptr;
  EXPECT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_MATHML, nullptr, name, &n), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_append_child(parent, n), GMARK_TREE_OK);
  return n;
}

// `depth` of `name`, each in the last: in its child `slot` of `children`, the others being empty tokens.
void nest(Page & p, const char * name, int children, int slot, size_t depth) {
  GMARK_Tree_Node * n = append(p, p.el("body"), "math");
  for (size_t i = 0; i < depth; i++) {
    GMARK_Tree_Node * e = append(p, n, name), * next = e;
    // The next one goes in first, in its place.
    n = e;
    for (int k = 0; k < children; k++) {
      GMARK_Tree_Node * child = append(p, e, k == slot ? "mrow" : "mi");
      next = k == slot ? child : next;
    }
    n = next;
  }
  append(p, n, "mi");
  p.sync();
}

const struct {
  const char * name;
  int children, slot;
} kNested[] = {{"mfrac", 2, 0}, {"mfrac", 2, 1}, {"msqrt", 1, 0}, {"mroot", 2, 0}, {"mroot", 2, 1}, {"mpadded", 1, 0}, {"mspace", 1, 0}};

double seconds(Page & p) {
  double best = 0;
  for (int i = 0; i < 3; i++) {
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    const GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
    glay_layout_result_unref(res);
    best = i ? std::min(best, took) : took;
  }
  return best;
}

} // namespace

TEST(MathSchemata, AFractionDrawsItsBar) {
  Laid l("<math><mfrac id=a>" + k100 + k300 + "</mfrac></math><math><mfrac id=b style='width:500px;padding:7px 0 0 11px'>" + k100 + k300 +
      "</mfrac></math><math><mfrac id=c linethickness=0>" + k100 + k300 + "</mfrac></math><math><mfrac id=d linethickness=50%>" + k100 +
      k300 + "</mfrac></math><math><mfrac id=e linethickness=-5px>" + k100 + k300 + "</mfrac></math><math><mfrac id=f linethickness='calc(5px)'>" +
      k100 + k300 + "</mfrac></math>");
  EXPECT_TRUE(l.context.refused.features.empty());
  const std::vector<GLAY_MathItem> a = l.items("#a"), b = l.items("#b"), d = l.items("#d"), f = l.items("#f");
  ASSERT_EQ(a.size(), 1u);
  EXPECT_EQ(a[0].kind, GLAY_MATH_ITEM_BAR);
  EXPECT_EQ(rect(a[0])[0], 1) << "the padding browsers' sheets give a fraction";
  EXPECT_EQ(rect(a[0])[2], 300);
  EXPECT_EQ(rect(a[0])[3], 68);
  EXPECT_EQ(size(l.at("#a"))[0], 302);
  EXPECT_GE(rect(a[0])[1], 1000) << "under the numerator";
  // As wide as the content box it is given, inside the padding.
  ASSERT_EQ(b.size(), 1u);
  EXPECT_EQ(rect(b[0]), (std::vector<double>{11, rect(a[0])[1] + 7, 500, 68}));
  EXPECT_TRUE(l.items("#c").empty());
  EXPECT_TRUE(l.items("#e").empty()) << "a negative thickness is none";
  ASSERT_EQ(d.size(), 1u);
  EXPECT_EQ(rect(d[0])[3], 34) << "of the font's own";
  ASSERT_EQ(f.size(), 1u);
  EXPECT_EQ(rect(f[0])[3], 68) << "a math function is no length of an attribute";
}

TEST(MathSchemata, ARadicalDrawsItsSignAndItsBar) {
  Laid l("<math><msqrt id=a><mspace width=30px height=5px></mspace></msqrt><mroot id=b><mspace width=30px height=5px></mspace><mspace width=3px height=2px></mspace></mroot>"
         "</math><math dir=rtl><msqrt id=c><mspace width=30px height=5px></mspace></msqrt></math>",
      kBoxes);
  EXPECT_TRUE(l.context.refused.features.empty());
  for (const char * id : {"#a", "#b", "#c"}) {
    const std::vector<GLAY_MathItem> i = l.items(id);
    ASSERT_EQ(i.size(), 2u) << id;
    EXPECT_EQ(i[0].kind, GLAY_MATH_ITEM_GLYPHS);
    EXPECT_EQ(i[1].kind, GLAY_MATH_ITEM_BAR);
    EXPECT_EQ(i[0].size_px, 10);
    EXPECT_NE(i[0].face, nullptr);
    const std::vector<double> sign = rect(i[0]), bar = rect(i[1]);
    EXPECT_GT(sign[2], 0);
    EXPECT_EQ(bar[0], sign[0] + sign[2]) << "the bar goes on from the sign";
    EXPECT_EQ(bar[1], sign[1]) << "at its top";
    EXPECT_EQ(bar[2], 30);
    EXPECT_EQ(bar[3], 10) << "RadicalRuleThickness is an em";
    EXPECT_GE(sign[3], 5 + 10) << "and the sign as high as both";
    GLAY_MathGlyphs g;
    ASSERT_TRUE(glay_math_glyphs(l.at(id), 0, &g));
    EXPECT_GE(g.count, 1u);
  }
}

// Without a construction for the sign the radical is drawn with the sign as the font has it; without the sign, with a bar only.
TEST(MathSchemata, AFontWithoutARadicalConstruction) {
  Laid l("<math style=\"font:10px 'Lato-Medium.ttf'\"><msqrt id=a><mspace width=30px height=50px></mspace></msqrt></math>"
         "<math style='font:10px Ahem'><msqrt id=b><mspace width=30px height=50px></mspace></msqrt></math>");
  EXPECT_TRUE(l.context.refused.features.empty());
  const std::vector<GLAY_MathItem> a = l.items("#a");
  ASSERT_EQ(a.size(), 2u);
  EXPECT_EQ(a[0].kind, GLAY_MATH_ITEM_GLYPHS);
  EXPECT_LT(rect(a[0])[3], 50) << "not stretched";
  GLAY_MathGlyphs g;
  ASSERT_TRUE(glay_math_glyphs(l.at("#a"), 0, &g));
  EXPECT_EQ(g.count, 1u);
  // Ahem has a glyph for it or not; what is drawn first is the bar when it has none.
  const std::vector<GLAY_MathItem> b = l.items("#b");
  ASSERT_FALSE(b.empty());
  EXPECT_EQ(b.back().kind, GLAY_MATH_ITEM_BAR);
}

// With the wrong number of children a fraction or a root is a row of them; a square root takes any number, in a row.
TEST(MathSchemata, TheWrongNumberOfChildrenMakesARow) {
  const std::string s = space(10, 20, 5);
  for (const char * name : {"mfrac", "mroot"}) {
    for (int count : {0, 1, 3}) {
      std::string kids;
      for (int i = 0; i < count; i++) {
        kids += s;
      }
      Laid l("<math><" + std::string(name) + " id=a>" + kids + "</" + name + "></math>", std::string(kStix) + "mfrac{padding:0}");
      EXPECT_TRUE(l.items("#a").empty()) << name << count;
      EXPECT_EQ(size(l.at("#a")), (std::vector<double>{10.0 * count, count ? 25.0 : 0})) << name << count;
    }
  }
  // An absolutely positioned child is none of the count, nor is one of `display: none`.
  Laid l("<math><mfrac id=a>" + k100 + "<mi style='position:absolute'>X</mi><mi style='display:none'>X</mi>" + k300 + "</mfrac></math>");
  EXPECT_EQ(l.items("#a").size(), 1u);
  Laid none("<math><msqrt id=a></msqrt><msqrt id=b>" + k100 + k300 + "</msqrt></math>");
  EXPECT_EQ(none.items("#a").size(), 1u) << "the sign, and no bar over nothing";
  ASSERT_EQ(none.items("#b").size(), 2u);
  EXPECT_EQ(rect(none.items("#b")[1])[2], 400);
}

// What is in an `mspace` makes no box, a pseudo-element neither, unless its `display` is that of another element.
TEST(MathSchemata, ASpaceHoldsNothing) {
  const std::string sheet = std::string(kStix) + "#a::before{content:'zz'}", kids = "text <mtext id=k>xx</mtext><mspace id=l style='position:absolute'></mspace>";
  Laid l("<math id=m><mspace id=a width=30px height=20px>" + kids + "</mspace></math>", sheet);
  EXPECT_EQ(size(l.at("#a")), (std::vector<double>{30, 20}));
  EXPECT_EQ(size(l.at("#m")), (std::vector<double>{30, 20}));
  EXPECT_EQ(glay_fragment_child_count(l.at("#a")), 0u);
  EXPECT_EQ(l.at("#k"), nullptr);
  EXPECT_EQ(l.at("#l"), nullptr);
  Laid block("<math><mspace id=a style='display:block'>" + kids + "</mspace></math>", sheet);
  EXPECT_NE(block.at("#k"), nullptr);
}

// Margins of `mpadded` and `msqrt` are theirs once, not also the row's that holds their children.
TEST(MathSchemata, TheAnonymousRowHasNoMargins) {
  for (const char * name : {"mpadded", "msqrt"}) {
    Laid with("<math><" + std::string(name) + " id=a style='margin:3px 5px 7px 11px'>" + k100 + "</" + name + "></math>");
    Laid without("<math><" + std::string(name) + " id=a>" + k100 + "</" + name + "></math>");
    EXPECT_EQ(size(with.at("#a")), size(without.at("#a"))) << name;
    ASSERT_EQ(glay_fragment_child_count(with.at("#a")), 1u);
    const GLAY_LogicalOffset a = glay_fragment_child_offset(with.at("#a"), 0), b = glay_fragment_child_offset(without.at("#a"), 0);
    EXPECT_EQ(Px(a.inline_offset), Px(b.inline_offset)) << name;
    EXPECT_EQ(Px(a.block_offset), Px(b.block_offset)) << name;
  }
}

// A bar and a radical sign clear a child's margin, and do not clear its padding.
TEST(MathSchemata, AMarginCountsAsInk) {
  const struct {
    const char * style;
    double root, fraction; // the heights
  } cases[] = {{"", 30, 41.5}, {"margin:30px 0 40px", 100, 111.5}, {"margin:-5px 0 -3px", 30, 33.5}, {"padding:30px 0 40px", 90, 90}, {"border:solid;border-width:30px 0 40px", 100, 111.5}};
  for (const auto & c : cases) {
    const std::string token = "<mtext style='font:20px Ahem;" + std::string(c.style) + "'>X</mtext>", x = "<mtext style='font:20px Ahem'>X</mtext>";
    Laid l("<math><msqrt id=a>" + token + "</msqrt></math><math><msqrt id=b><mrow>" + token + "</mrow></msqrt></math><math><mfrac id=c>" + token + x +
            "</mfrac></math>",
        kBoxes);
    EXPECT_EQ(size(l.at("#a"))[1], c.root) << c.style;
    EXPECT_EQ(size(l.at("#b"))[1], c.root) << c.style;
    EXPECT_EQ(size(l.at("#c"))[1], c.fraction) << c.style;
  }
}

TEST(MathSchemata, SpacesAndPaddingAtTheEndsOfTheRange) {
  const struct {
    const char * attributes;
    double width, height;
  } spaces[] = {{"width=10px height=20px depth=5px", 10, 25}, {"width=-10px height=20px", 0, 20}, {"width=10px height=-20px depth=30px", 10, 10},
      {"width=10px height=20px depth=-30px", 10, 0}, {"width=10% height=20%", 0, 0}, {"height=20px depth=-5px", 0, 15}};
  for (const auto & c : spaces) {
    Laid l("<math><mspace id=a " + std::string(c.attributes) + "></mspace></math>");
    EXPECT_EQ(size(l.at("#a")), (std::vector<double>{c.width, c.height})) << c.attributes;
  }
  const struct {
    const char * attributes;
    double width, height, x, y;
  } padded[] = {{"", 100, 1000, 0, 0}, {"height=1200px depth=30px", 100, 1230, 0, 200}, {"height=-5px depth=-5px", 100, 0, 0, -1000},
      {"width=40px lspace=15px voffset=-20px", 40, 1000, 15, 20}, {"lspace=-15px", 100, 1000, 0, 0}, {"height=50%", 100, 1000, 0, 0}};
  for (const auto & c : padded) {
    Laid l("<math><mpadded id=a " + std::string(c.attributes) + ">" + k100 + "</mpadded></math>");
    EXPECT_EQ(size(l.at("#a")), (std::vector<double>{c.width, c.height})) << c.attributes;
    const GLAY_LogicalOffset o = glay_fragment_child_offset(l.at("#a"), 0);
    EXPECT_EQ(Px(o.inline_offset), c.x) << c.attributes;
    EXPECT_EQ(Px(o.block_offset), c.y) << c.attributes;
  }
  // Past the range of a length every size is still one, and nothing is below nothing.
  for (const char * huge : {"1e30px", "-1e30px", "99999999px", "-99999999px"}) {
    const std::string h = huge, all = " width=" + h + " height=" + h + " depth=" + h + " lspace=" + h + " voffset=" + h + " linethickness=" + h;
    const std::string inner = "<mspace" + all + "></mspace>";
    for (const char * name : {"mspace", "mpadded", "mfrac", "msqrt", "mroot"}) {
      for (const char * display : {"", " display=block"}) {
        Laid l("<math" + std::string(display) + "><" + std::string(name) + " id=a" + all + ">" + (std::strcmp(name, "mspace") == 0 ? "" : inner + inner) + "</" + name + "></math>");
        ASSERT_NE(l.at("#a"), nullptr);
        EXPECT_GE(size(l.at("#a"))[0], 0) << name << h;
        EXPECT_GE(size(l.at("#a"))[1], 0) << name << h;
        for (const GLAY_MathItem & i : l.items("#a")) {
          EXPECT_GE(rect(i)[2], 0) << name << h;
          EXPECT_GE(rect(i)[3], 0) << name << h;
        }
      }
    }
  }
}

// A length of an attribute that is a part of a container's size is that of the element's own container.
TEST(MathSchemata, AnAttributeMayMeasureTheContainer) {
  const auto laid = [](const char * thickness, const char * lspace, const char * minsize) {
    Laid l("<div style='container-type:size;width:1000px;height:500px'><math><mfrac id=a linethickness=" + std::string(thickness) + ">" + k100 + k100 +
           "</mfrac><mpadded id=b lspace=" + lspace + ">" + k100 + "</mpadded><mo id=c minsize=" + minsize + ">(</mo></math></div>");
    EXPECT_TRUE(l.context.refused.features.empty()) << thickness;
    std::vector<double> out;
    for (const char * id : {"#a", "#c"}) {
      for (const GLAY_MathItem & i : l.items(id)) {
        const std::vector<double> at = rect(i);
        out.insert(out.end(), at.begin(), at.end());
      }
    }
    out.push_back(Px(glay_fragment_child_offset(l.at("#b"), 0).inline_offset));
    return out;
  };
  const std::vector<double> want = laid("20px", "15px", "3000px");
  EXPECT_EQ(want.size(), 9u);
  EXPECT_EQ(want.back(), 15);
  EXPECT_EQ(laid("2cqw", "3cqh", "300cqw"), want);
  EXPECT_NE(laid("3cqw", "3cqh", "300cqw"), want);
}

// The bar, the sign and an operator are read of the font the text of the element is set in: at the size that
// `font-size-adjust` gives it and at its location, both the item's too.
TEST(MathSchemata, TheFontIsTheOneTheTextIsSetIn) {
  const auto drawn = [](const std::string & style, const char * sheet = kStix) {
    const std::string s = " style=\"" + style + "\">";
    Laid l("<math><mfrac id=a" + s + k100 + k100 + "</mfrac><msqrt id=b" + s + k100 + "</msqrt><mrow><mo id=c" + s + "(</mo>" + k100 + "</mrow></math>", sheet);
    EXPECT_TRUE(l.context.refused.features.empty()) << style;
    std::vector<double> out;
    for (const char * id : {"#a", "#b", "#c"}) {
      for (const GLAY_MathItem & i : l.items(id)) {
        const std::vector<double> at = rect(i);
        out.insert(out.end(), at.begin(), at.end());
        out.push_back(i.size_px);
      }
    }
    return out;
  };
  const std::vector<double> plain = drawn("");
  EXPECT_EQ(drawn("font-size-adjust:from-font"), plain);
  EXPECT_EQ(drawn("font-size:500px;font-size-adjust:0.5"), drawn("font-size:1000px;font-size-adjust:0.25"));
  const std::vector<double> half = drawn("font-size-adjust:0.25");
  ASSERT_EQ(half.size(), plain.size());
  EXPECT_LT(half[3], plain[3]) << "a smaller font has a thinner bar";
  Laid l("<math><mrow><mo id=c style='font-size-adjust:0.25'>(</mo>" + k100 + "</mrow></math>");
  ASSERT_EQ(l.items("#c").size(), 1u);
  EXPECT_LT(l.items("#c")[0].size_px, 1000);
  EXPECT_GT(l.items("#c")[0].size_px, 250);
  const std::vector<double> none = drawn("font-size-adjust:0");
  for (size_t i = 4; i < none.size(); i += 5) {
    EXPECT_EQ(none[i], 0);
  }
  // A face with axes: its instance is named by the item, and lives with the fragment.
  const std::string face = "font-family:'RobotoExtremo-VF.subset.ttf';";
  for (const char * axes : {"", "font-optical-sizing:none", "font-variation-settings:'wght' 900", "font-variation-settings:'wght' 900;font-size-adjust:0.4"}) {
    Laid v("<math><mfrac style=\"" + face + axes + "\">" + k100 + k100 + "</mfrac><msqrt style=\"" + face + axes + "\">" + k100 + "</msqrt><mo style=\"" + face + axes + "\">(</mo></math>");
    EXPECT_TRUE(v.context.refused.features.empty()) << axes;
  }
  // The em of a constant the font does not give, the kern of a degree (5/18 em), is the element's.
  for (const char * adjust : {"", "font-size-adjust:1", "font-size-adjust:0.2"}) {
    Laid v("<math><mroot id=a style=\"font-size:180px;font-family:'RobotoExtremo-VF.subset.ttf';" + std::string(adjust) + "\"><mspace/><mspace id=i /></mroot></math>");
    std::vector<double> at;
    const GLAY_Fragment * f = v.at("#a");
    ASSERT_NE(f, nullptr);
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      at.push_back(Px(glay_fragment_child_offset(f, i).inline_offset));
    }
    EXPECT_NE(std::find(at.begin(), at.end(), 50), at.end()) << adjust;
  }
}

// The ink of a box that holds it in, a scroll container or one with layout containment, is the box's: a sign over it is as
// tall as one over a space of that size.
TEST(MathSchemata, InkThatIsHeldInCountsToTheEdgeOfTheBox) {
  const auto sign = [](const std::string & child) {
    Laid l("<math><msqrt id=a>" + child + "</msqrt></math>", kStix);
    EXPECT_TRUE(l.context.refused.features.empty());
    return size(l.at("#a"));
  };
  const auto cut = [&](const char * style) {
    return sign(std::string("<mrow style='height:2000px;") + style + "'>" + space(30, 2600, 900) + "</mrow>");
  };
  const auto want = sign(space(30, 2000, 0));
  EXPECT_NE(cut(""), want);
  EXPECT_EQ(cut("overflow:hidden"), want);
  EXPECT_EQ(cut("contain:layout"), want);
}

// The user-agent sheet makes every formula horizontal with `!important`, so only a document without it has one in a column. It is
// the row that it is horizontally, turned: `vertical-lr` alone starts its block at the line-under side.
struct Turned {
  std::vector<int64_t> all;
  bool under_first;
  void one(const GLAY_Fragment * f) {
    const auto add = [&](GLAY_Unit u) { all.push_back(glay_unit_to_raw(u)); };
    const int64_t block = glay_unit_to_raw(glay_fragment_size(f).block_size);
    const auto place = [&](GLAY_LogicalOffset at, int64_t size) {
      add(at.inline_offset);
      all.push_back(under_first ? block - glay_unit_to_raw(at.block_offset) - size : glay_unit_to_raw(at.block_offset));
    };
    add(glay_fragment_size(f).inline_size);
    all.push_back(block);
    const GLAY_Baselines b = glay_fragment_baselines(f);
    all.push_back(!b.has_first ? -1 : under_first ? block - glay_unit_to_raw(b.first) : glay_unit_to_raw(b.first));
    const GLAY_FragmentMath * m = glay_fragment_math(f);
    for (size_t k = 0; m && k < m->count; k++) {
      place(m->items[k].rect.offset, glay_unit_to_raw(m->items[k].rect.size.block_size));
      add(m->items[k].rect.size.inline_size);
      add(m->items[k].rect.size.block_size);
      add(m->items[k].ascent);
    }
    for (size_t k = 0; k < glay_fragment_child_count(f); k++) {
      const GLAY_Fragment * c = glay_fragment_child(f, k);
      place(glay_fragment_child_offset(f, k), glay_unit_to_raw(glay_fragment_size(c).block_size));
      one(c);
    }
  }
};

TEST(MathSchemata, AFormulaInAColumnIsARowTurned) {
  const std::string sheet = std::string(kStix) + "html,body{display:block}head{display:none}math{display:block math;inline-size:3000px}math *{display:block math}";
  // (The hints of `mspace` for its size are physical.)
  const auto turned = [](int inline_size, int height, int depth) {
    return "<mspace height=" + std::to_string(height) + "px depth=" + std::to_string(depth) + "px style='inline-size:" + std::to_string(inline_size) +
           "px;block-size:" + std::to_string(height + depth) + "px'></mspace>";
  };
  const std::string a = turned(30, 300, 70), b = turned(300, 50, 400), c = turned(10, 90, 0);
  const std::string bodies[] = {"<msqrt>" + a + "</msqrt>", "<mroot>" + a + c + "</mroot>", "<mfrac>" + a + b + "</mfrac>", "<mfrac linethickness=0>" + b + a + "</mfrac>",
      a + b, "<mo>(</mo>" + a + "<mo>)</mo>", "<msubsup>" + a + b + c + "</msubsup>", "<munderover>" + a + b + c + "</munderover>",
      "<mmultiscripts>" + a + c + b + "<mprescripts></mprescripts>" + b + c + "</mmultiscripts>", "<mpadded height=900px depth=11px voffset=20px>" + a + "</mpadded>",
      "<mrow class=m>" + a + b + "</mrow>" + a, "<mfrac class=p>" + a + "<msqrt class=m>" + b + "</msqrt></mfrac>" + c, "<mrow class=p><mo class=m>(</mo>" + a + "</mrow>",
      "<mrow class=s>" + a + "</mrow>" + b, "<msqrt><mpadded class=q height=100px depth=30px>" + a + "</mpadded></msqrt>"};
  const struct {
    const char * mode, * over, * under;
  } modes[] = {{"vertical-rl", "right", "left"}, {"sideways-rl", "right", "left"}, {"sideways-lr", "left", "right"}, {"vertical-lr", "right", "left"}};
  const auto edges = [](const std::string & over, const std::string & under) {
    return ".m{margin-" + over + ":31px;margin-" + under + ":-17px}.p{padding-" + over + ":13px;border-" + under + ":7px solid}.q{border-" + over + ":5px solid}.s{overflow:hidden;block-size:90px}";
  };
  for (const std::string & inside : bodies) {
    const std::string body = "<math id=a>" + inside + "</math>";
    // (What is cut off is cut at the block's end, which is the other side in `vertical-lr`.)
    const bool cut = inside.find("class=s") != std::string::npos;
    Laid row(body, sheet + edges("top", "bottom"), false);
    Turned want{{}, false};
    want.one(row.at("#a"));
    EXPECT_GT(want.all.size(), 6u);
    for (const auto & mode : modes) {
      const bool lr = std::strcmp(mode.mode, "vertical-lr") == 0;
      Laid column(body, sheet + edges(mode.over, mode.under) + "math{writing-mode:" + mode.mode + "}", false);
      EXPECT_TRUE(column.context.refused.features.empty()) << mode.mode;
      Turned got{{}, lr};
      got.one(column.at("#a"));
      if (!cut || !lr) {
        EXPECT_EQ(got.all, want.all) << mode.mode << " " << inside;
      }
    }
  }
}

// One edit after another, of attributes too, against a context made from the page as it is.
TEST(MathSchemata, AnEditIsLaidOutAsFromScratch) {
  const char * const body = "<div id=e0>XX <math id=e1><mfrac id=e2><mi id=e3>X</mi><msqrt id=e4><mi id=e5>X</mi><mspace id=e6 width=5px></mspace></msqrt></mfrac>"
                            "<mroot id=e7><mpadded id=e8><mi id=e9>X</mi></mpadded><mn id=e10>X</mn></mroot></math> XX</div>"
                            "<math id=e11 display=block><mfrac id=e12><mspace id=e13 height=4px><mi id=e16>X</mi></mspace><mpadded id=e14><mi id=e15>X</mi></mpadded></mfrac></math>";
  const char * const sheet = "body{font:20px/1 Ahem}math{font:20px 'radical-boxes.otf'}mi,mn{font-family:Ahem}";
  const char * const styles[] = {"", "display:none", "display:contents", "display:block", "font-size:10px", "font-size:33px", "width:70px", "width:5px",
      "height:9px", "padding:3px 5px", "border:2px solid", "margin:-3px 4px 5px 6px", "direction:rtl", "position:absolute", "position:relative;left:3px",
      "writing-mode:vertical-rl", "overflow:hidden", "contain:size", "math-style:normal", "math-style:compact", "math-depth:3;font-size:math"};
  const char * const names[] = {"linethickness", "width", "height", "depth", "lspace", "voffset", "displaystyle", "mathsize", "dir"};
  const char * const values[] = {"0", "3px", "17px", "-6px", "2em", "50%", "junk", "true", "false", "rtl", ""};
  std::mt19937 rng(20261222);
  size_t compared = 0, attributes = 0, moved = 0;
  for (int seq = 0; seq < 12; seq++) {
    MathPage live(body, sheet), shadow(body, sheet);
    Context cx(live, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    std::vector<int64_t> last = flatten(live, cx.c, 17);
    for (int step = 0; step < 16; step++) {
      const std::string sel = "#e" + std::to_string(rng() % 17);
      const bool attribute = rng() % 3 != 0;
      const char * const name = attribute ? names[rng() % (sizeof names / sizeof names[0])] : "style";
      const char * const value = attribute ? values[rng() % (sizeof values / sizeof values[0])] : styles[rng() % (sizeof styles / sizeof styles[0])];
      for (Page * p : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel.c_str()), nullptr, nullptr, name, value, std::strlen(value)), GMARK_TREE_OK);
        p->sync();
      }
      const GLAY_Change change{live.el(sel.c_str()), attribute ? GLAY_CHANGE_CHILDREN : GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      const std::vector<int64_t> got = flatten(live, cx.c, 17);
      Context fresh(shadow, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
      ASSERT_EQ(got, flatten(shadow, fresh.c, 17)) << "sequence " << seq << " step " << step << ": " << sel << " " << name << "=" << value;
      compared++;
      attributes += attribute;
      moved += attribute && got != last;
      last = got;
    }
  }
  EXPECT_EQ(compared, 192u);
  EXPECT_GT(attributes, 100u);
  EXPECT_GT(moved, 6u) << "attributes that changed the layout";
}

// The same of the properties of CSS on every kind of box, in a flex and a grid container, one stretched by its row, and of
// the attributes of an operator.
TEST(MathSchemata, AnEditOfTheStyleOfAnyBoxIsLaidOutAsFromScratch) {
  const char * const body = "<div id=e0>XX <math id=e1><mrow id=e2><mo id=e3>(</mo><mfrac id=e4><mi id=e5>X</mi><msqrt id=e6><mi id=e7>X</mi></msqrt></mfrac>"
                            "<mspace id=e8 width=5px height=60px></mspace></mrow></math> XX</div>"
                            "<div id=e9 style='display:flex;height:90px'><math id=e10><mpadded id=e11><mn id=e12>X</mn></mpadded></math></div>"
                            "<div id=e13 style='display:grid;container-type:inline-size'><math id=e14 display=block><mroot id=e15><mi id=e16>X</mi><mo id=e17>|</mo></mroot></math></div>";
  const char * const sheet = "body{font:20px/1 Ahem}math{font:20px 'STIXTwoMath-Regular.otf'}mi,mn{font-family:Ahem}";
  const char * const styles[] = {"", "width:70px", "width:50%", "height:50%", "height:33px", "width:50cqw", "min-width:90px", "max-width:9px", "min-height:80px",
      "max-height:5px", "width:min-content", "width:fit-content", "box-sizing:border-box;width:40px;padding:9px;border:3px solid", "padding:10%",
      "aspect-ratio:2;height:30px", "overflow:hidden;height:9px", "overflow:scroll;width:9px", "contain:size", "contain:inline-size", "contain:layout",
      "contain:size;contain-intrinsic-size:40px 30px", "content-visibility:hidden", "position:absolute", "position:absolute;place-self:end",
      "position:absolute;inset:0;margin:auto;width:9px;height:9px", "position:relative;top:10%", "position:fixed", "float:left", "margin:auto", "margin:5%",
      "align-self:end", "justify-self:center", "order:-1", "flex:1", "display:flex", "display:grid", "display:block math", "writing-mode:vertical-rl",
      "writing-mode:sideways-lr", "writing-mode:vertical-lr;text-orientation:upright", "direction:rtl", "font-size-adjust:1", "font-size-adjust:0.25",
      "font-size:33px", "transform:rotate(9deg)", "zoom:2", "line-height:3"};
  const char * const names[] = {"width", "height", "minsize", "maxsize", "stretchy", "linethickness", "mathsize", "displaystyle"};
  const char * const values[] = {"0", "3px", "90px", "2em", "50%", "true", "false"};
  std::mt19937 rng(20261223);
  size_t compared = 0, moved = 0;
  for (int seq = 0; seq < 40; seq++) {
    MathPage live(body, sheet), shadow(body, sheet);
    Context cx(live, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    std::vector<int64_t> last = flatten(live, cx.c, 18);
    for (int step = 0; step < 16; step++) {
      const std::string sel = "#e" + std::to_string(rng() % 18);
      const bool attribute = rng() % 4 == 0;
      const char * const name = attribute ? names[rng() % (sizeof names / sizeof names[0])] : "style";
      std::string value = attribute ? values[rng() % (sizeof values / sizeof values[0])] : styles[rng() % (sizeof styles / sizeof styles[0])];
      if (!attribute && rng() % 2) {
        value += std::string(";") + styles[rng() % (sizeof styles / sizeof styles[0])];
      }
      if (!attribute && sel == "#e9") {
        value = "display:flex;" + value;
      }
      for (Page * p : {static_cast<Page *>(&live), static_cast<Page *>(&shadow)}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel.c_str()), nullptr, nullptr, name, value.c_str(), value.size()), GMARK_TREE_OK);
        p->sync();
      }
      const GLAY_Change change{live.el(sel.c_str()), attribute ? GLAY_CHANGE_CHILDREN : GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      const std::vector<int64_t> got = flatten(live, cx.c, 18);
      Context fresh(shadow, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
      ASSERT_EQ(got, flatten(shadow, fresh.c, 18)) << "sequence " << seq << " step " << step << ": " << sel << " " << name << "=" << value;
      compared++;
      moved += got != last;
      last = got;
    }
  }
  EXPECT_EQ(compared, 640u);
  EXPECT_GT(moved, 250u) << "edits that changed the layout";
}

TEST(MathSchemata, ADeepOneTakesNoStack) {
  for (const auto & k : kNested) {
    MathPage p("", kStix);
    nest(p, k.name, k.children, k.slot, 400);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    EXPECT_TRUE(RunOnSmallStack(64 * 1024, [&] {
      const GLAY_Environment env = viewport(800, 600);
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Result r = glay_context_layout(cx.c, &env, &res, nullptr);
      glay_layout_result_unref(res);
      return r == GLAY_OK;
    })) << k.name << k.slot;
  }
}

// Eight times the depth costs about eight times as much (twice that is allowed).
TEST(MathSchemata, LayoutTimeGrowsAsTheDepthDoes) {
  for (const auto & k : kNested) {
    double took[2];
    for (int i = 0; i < 2; i++) {
      MathPage p("", kStix);
      nest(p, k.name, k.children, k.slot, i ? 320 : 40);
      took[i] = seconds(p);
    }
    EXPECT_LT(took[1], 16 * took[0]) << k.name << k.slot << ": " << took[0] << " s at the shallow end";
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
