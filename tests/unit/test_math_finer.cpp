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

// The finer spacing of scripts, which a caller asks for beyond MathML Core: the font's `ssty` forms and its `MathKernInfo`
// (OpenType, "MATH"). The font is made here, 1,000 units to the em and set at 1000px, so that its numbers are pixels.

#include "../test_helpers.h"

#include <ghoti.io/layout/math.h>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/math/scripts_internal.h"
}

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../math_fonts.h"

namespace {

enum { TOP_RIGHT, TOP_LEFT, BOTTOM_RIGHT, BOTTOM_LEFT };

struct Made {
  uint32_t base = 0, script = 0, plain = 0, large = 0;
  std::unique_ptr<math_fonts::Face> face;
  Made() {
    math_fonts::Font f;
    f.math = true;
    base = f.add(700, 0, 700, 'b');
    script = f.add(400, -100, 600, 's');
    plain = f.add(500, 0, 500, 'p');
    const uint32_t one = f.add(550, 0, 500), two = f.add(620, 0, 500);
    f.italic[base] = 30;
    f.kerns[base][TOP_RIGHT] = {{300}, {-50, -120}};
    f.kerns[base][BOTTOM_RIGHT] = {{100}, {0, -200}};
    f.kerns[base][TOP_LEFT] = {{}, {-7}};
    f.kerns[script][BOTTOM_LEFT] = {{100}, {-5, -40}};
    f.kerns[script][TOP_LEFT] = {{250}, {-30, -60}};
    f.kerns[script][BOTTOM_RIGHT] = {{}, {-11}};
    f.ssty[plain] = {one, two};
    // An operator with a larger form, and one with none that is made of parts.
    const uint32_t small = f.add(300, 0, 400, '('), whole = f.add(300, 0, 400, '['), part = f.add(300, 0, 1000);
    large = f.add(350, 200, 1800);
    f.variants = true;
    f.constructions.push_back({true, small, {{small, 400}, {large, 1600}}, {}, 0});
    f.constructions.push_back({true, whole, {}, {{0, 100, 1000, false, part}, {100, 0, 1000, true, part}}, 0});
    f.kerns[small][TOP_RIGHT] = f.kerns[whole][TOP_RIGHT] = {{}, {-300}};
    f.kerns[0][TOP_RIGHT] = f.kerns[0][BOTTOM_RIGHT] = {{}, {-500}}; // of no glyph, which nothing is to ask for
    f.kerns[large][TOP_RIGHT] = {{1650, 1750}, {-10, -90, -200}};
    f.kerns[large][BOTTOM_RIGHT] = {{250, 350}, {-150, -70, -20}};
    face = std::make_unique<math_fonts::Face>(f.file());
  }
};

const Made & made() {
  static const Made m;
  return m;
}

GLAY_Result match(void *, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * face;
  face = made().face->face;
  out->faces = &face;
  out->variations = nullptr;
  out->count = 1;
  return GLAY_OK;
}

const GLAY_Fonts * fonts() {
  static GLAY_Fonts t{};
  t.size = sizeof t;
  t.match = &match;
  return &t;
}

double Px(GLAY_Unit u) {
  return static_cast<double>(glay_unit_to_raw(u)) / 64;
}

struct Laid {
  Page page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  Laid(const std::string & body, uint32_t extensions, const std::string & more = "")
      : page("<math>" + body + "</math>", "math{font:1000px x} math *{font-size:1000px;text-transform:none}" + more, false, true, fonts(), nullptr, nullptr, nullptr, nullptr, true),
        context(page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts(), nullptr, false, extensions) {
    const GLAY_Environment env = viewport(9000, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  // The border box of an element: x, y, width and height, from the start of the page.
  std::vector<double> at(const char * selector) const {
    struct Item {
      const GLAY_Fragment * f;
      double x, y;
    };
    const GMARK_Tree_Node * node = page.el(selector);
    std::vector<Item> todo{{glay_layout_result_fragment(result), 0, 0}};
    while (!todo.empty()) {
      const Item i = todo.back();
      todo.pop_back();
      const GLAY_Box * b = glay_fragment_box(i.f);
      if (b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        return {i.x, i.y, Px(glay_fragment_size(i.f).inline_size), Px(glay_fragment_size(i.f).block_size)};
      }
      for (size_t k = 0; k < glay_fragment_child_count(i.f); k++) {
        const GLAY_LogicalOffset o = glay_fragment_child_offset(i.f, k);
        todo.push_back({glay_fragment_child(i.f, k), i.x + Px(o.inline_offset), i.y + Px(o.block_offset)});
      }
    }
    ADD_FAILURE() << selector;
    return {0, 0, 0, 0};
  }
};

GLAY_MathCut cut(uint32_t glyph, double ascent, double descent) {
  GLAY_MathCut c{};
  c.glyph_known = glyph != 0;
  c.glyph = glyph;
  c.ascent = U(ascent);
  c.descent = U(descent);
  EXPECT_EQ(glay__math_font_init(&c.font, made().face->face, nullptr, 1000, glay_allocator_default(), nullptr), GLAY_OK);
  return c;
}

const std::string b = "<mi id=b>b</mi>", s = "<mi id=s>s</mi>", t = "<mi id=t>s</mi>";

} // namespace

TEST(MathFiner, AKernOfAHeight) {
  const GLAY_MathCut c = cut(made().base, 700, 0);
  bool clamped = false;
  const auto kern = [&](uint32_t glyph, GLAY_MathCorner corner, double height) { return Px(glay__math_kern_at(&c.font, glyph, corner, U(height), &clamped)); };
  EXPECT_EQ(kern(made().base, GLAY_MATH_CORNER_TOP_RIGHT, -1000), -50);
  EXPECT_EQ(kern(made().base, GLAY_MATH_CORNER_TOP_RIGHT, 299.9), -50);
  EXPECT_EQ(kern(made().base, GLAY_MATH_CORNER_TOP_RIGHT, 300), -120) << "a range has its lower end";
  EXPECT_EQ(kern(made().base, GLAY_MATH_CORNER_TOP_RIGHT, 5000), -120);
  EXPECT_EQ(kern(made().base, GLAY_MATH_CORNER_TOP_LEFT, 0), -7) << "one value and no height";
  EXPECT_EQ(kern(made().base, GLAY_MATH_CORNER_BOTTOM_LEFT, 0), 0) << "no kerning at this corner";
  EXPECT_EQ(kern(made().plain, GLAY_MATH_CORNER_TOP_RIGHT, 0), 0) << "a glyph the table does not list";
  EXPECT_EQ(kern(60000, GLAY_MATH_CORNER_TOP_RIGHT, 0), 0);
  EXPECT_FALSE(clamped);
}

// HarfBuzz 10.2.0's hb_ot_math_get_glyph_kerning(), asked for every glyph and corner of the font at every whole height from -1500 to
// 1500: how many of its answers are not 0, and a sum in which each has a weight of its own.
TEST(MathFiner, TheKernsOfStixAreHarfBuzzs) {
  GLAY_MathFont font;
  const GFNT_Face * face = math_fonts::pinned("STIXTwoMath-Regular.otf");
  ASSERT_EQ(glay__math_font_init(&font, face, nullptr, 1000, glay_allocator_default(), nullptr), GLAY_OK);
  const std::pair<GLAY_MathCorner, GFNT_MathKernCorner> corners[] = {{GLAY_MATH_CORNER_TOP_RIGHT, GFNT_MATH_KERN_TOP_RIGHT},
      {GLAY_MATH_CORNER_TOP_LEFT, GFNT_MATH_KERN_TOP_LEFT}, {GLAY_MATH_CORNER_BOTTOM_RIGHT, GFNT_MATH_KERN_BOTTOM_RIGHT},
      {GLAY_MATH_CORNER_BOTTOM_LEFT, GFNT_MATH_KERN_BOTTOM_LEFT}};
  int64_t some = 0, total = 0;
  bool clamped = false;
  for (uint32_t g = 0; g < 6760; g++) {
    for (int k = 0; k < 4; k++) {
      size_t count = 0;
      bool present = false;
      if (gfnt_face_math_kern_count(face, g, corners[k].second, &present, &count, nullptr) != GFNT_OK || !present) {
        continue;
      }
      for (int h = -1500; h <= 1500; h++) {
        const int64_t kern = glay_unit_to_raw(glay__math_kern_at(&font, g, corners[k].first, U(h), &clamped)) / 64;
        some += kern != 0;
        total += kern * (h + 2000) * (g % 101 + 1) * (k + 1);
      }
    }
  }
  EXPECT_EQ(some, 621152);
  EXPECT_EQ(total, 497625433869);
}

// "For each correction height, add the ... kerning value for the base glyph to the ... value for the superscript glyph. Take the
// minimum of these two sums".
TEST(MathFiner, TheLesserOfTwoSums) {
  const GLAY_MathCut base = cut(made().base, 700, 0), script = cut(made().script, 600, 100), box = cut(0, 600, 100);
  bool clamped = false;
  const auto of = [&](const GLAY_MathCut & x, const GLAY_MathCut & y, double rise, bool super, bool rtl = false) {
    return Px(glay__math_cut_in(&x, &y, U(rise), super, rtl, &clamped));
  };
  // The script's bottom is 250 over the base's line: -50 - 5. The base's top is 350 over the script's: -120 - 40.
  EXPECT_EQ(of(base, script, 350, true), -160);
  // Higher, both take the base's upper range, and the script's lower one: -120 - 5 each.
  EXPECT_EQ(of(base, script, 650, true), -125);
  // Its top is 200 over the base's line: -200 - 60. The base's bottom is 400 over the script's: 0 - 60.
  EXPECT_EQ(of(base, script, -400, false), -260);
  // Lower, the top is under 100: 0 - 60 each.
  EXPECT_EQ(of(base, script, -550, false), -60);
  // A base that reaches 150 below its line: its bottom is 250 over the script's.
  EXPECT_EQ(of(cut(made().base, 700, 150), script, -400, false), -260);
  EXPECT_EQ(of(cut(made().base, 700, 350), script, -550, false), -60);
  EXPECT_EQ(of(cut(made().base, 700, 350), box, -400, false), -200);
  EXPECT_EQ(of(box, cut(made().script, 600, 100), -400, false), -60);
  EXPECT_EQ(of(cut(0, 600, 160), script, -400, false), -60);
  EXPECT_EQ(of(cut(0, 600, 160), cut(made().script, 200, 100), -400, false), -30);
  EXPECT_EQ(of(cut(0, 600, 100), cut(made().script, 200, 100), -400, false), -60);
  // A box has none, and the glyph beside it has its own.
  EXPECT_EQ(of(box, script, 350, true), -40);
  EXPECT_EQ(of(base, box, 350, true), -120);
  EXPECT_EQ(of(box, box, 350, true), 0);
  // Right to left the other corners meet.
  EXPECT_EQ(of(base, script, 350, true, true), -18);
  EXPECT_EQ(of(base, script, -400, false, true), 0);
}

TEST(MathFiner, AScriptIsCutIntoItsBase) {
  const std::string body = "<msubsup id=a>" + b + s + t + "</msubsup><mspace id=z width=10px></mspace>";
  const Laid core(body, 0), more(body, GLAY_MATH_EXTENSION_KERN);
  const std::vector<double> sub = core.at("#s"), super = core.at("#t"), base = core.at("#b");
  // The rises, from the tops of the boxes, which are the ink's.
  const double up = base[1] + 700 - (super[1] + 600), down = sub[1] + 600 - (base[1] + 700);
  const double bottom = up - 100, top = 600 - down;
  const double cut_super = std::min((bottom >= 300 ? -120 : -50) - 5, -120 - (700 - up >= 100 ? 40 : 5));
  const double cut_sub = std::min((top >= 100 ? -200 : 0) - 60, 0 - (down >= 250 ? 60 : 30));
  EXPECT_EQ(super[0], base[0] + 730) << "the italic correction";
  EXPECT_EQ(sub[0], base[0] + 700);
  EXPECT_EQ(more.at("#t")[0], super[0] + cut_super);
  EXPECT_EQ(more.at("#s")[0], sub[0] + cut_sub);
  EXPECT_EQ(more.at("#t")[1], super[1]) << "along the line alone";
  EXPECT_EQ(more.at("#s")[1], sub[1]);
  // The element is as wide as the wider of the two where they stand, and what follows it comes after.
  EXPECT_EQ(more.at("#a")[2], core.at("#a")[2] + std::max(cut_super, cut_sub));
  EXPECT_EQ(more.at("#z")[0] - more.at("#a")[0], core.at("#z")[0] - core.at("#a")[0] + std::max(cut_super, cut_sub));
}

TEST(MathFiner, OnlyAGlyphIsCutInto) {
  const struct {
    const char * name;
    std::string body;
  } same[] = {
      {"two letters", "<msup id=a><mi id=b>bb</mi><mi id=s>p</mi></msup>"},
      {"a row", "<msup id=a><mrow id=b><mi>b</mi></mrow><mi id=s>p</mi></msup>"},
      {"a space", "<msup id=a><mspace id=b width=700px height=700px></mspace><mi id=s>p</mi></msup>"},
      {"a glyph without kerning", "<msup id=a><mi id=b>p</mi><mi id=s>p</mi></msup>"},
      {"a base with no baseline of its own", "<msup id=a><mi id=b style='contain:layout'>b</mi><mi id=s>p</mi></msup>"},
      {"a base that scrolls", "<msup id=a><mi id=b style='overflow:hidden'>b</mi><mi id=s>p</mi></msup>"},
      {"no scripts", "<mrow id=a><mi id=b>b</mi><mi id=s>s</mi></mrow>"},
  };
  for (const auto & c : same) {
    const Laid core(c.body, 0), more(c.body, GLAY_MATH_EXTENSION_KERN);
    EXPECT_EQ(core.at("#s"), more.at("#s")) << c.name;
    EXPECT_EQ(core.at("#a"), more.at("#a")) << c.name;
  }
  // Of several pairs the first after the base is; what follows moves with it.
  const std::string body = "<mmultiscripts id=a>" + b + "<mi id=s>s</mi><mrow></mrow><mi id=u>s</mi><mrow></mrow><mprescripts></mprescripts><mi id=v>s</mi><mrow></mrow></mmultiscripts>";
  const Laid core(body, 0), more(body, GLAY_MATH_EXTENSION_KERN);
  const double by = more.at("#s")[0] - core.at("#s")[0];
  EXPECT_LT(by, 0);
  EXPECT_EQ(more.at("#u")[0] - core.at("#u")[0], by);
  EXPECT_EQ(more.at("#v")[0], core.at("#v")[0]);
  EXPECT_EQ(more.at("#a")[2] - core.at("#a")[2], by);
}

// The larger form of an operator is one glyph, drawn with its center on the axis: its kerning is by heights above the glyph's own
// baseline, which is not the box's. One made of parts is a box.
TEST(MathFiner, AnOperatorIsTheGlyphThatIsDrawn) {
  bool clamped = false;
  const auto moved = [&](const std::string & op, const std::string & style, const char * mode) {
    const std::string scripts = "<msubsup id=a><mo id=b minsize=1500px" + style + ">" + op + "</mo>" + s + t + "</msubsup>";
    const std::string sheet = std::string("html{writing-mode:") + mode + "}";
    const Laid core(scripts, 0, sheet), more(scripts, GLAY_MATH_EXTENSION_KERN, sheet);
    // The rises, from the tops of the boxes; the operator's is 1600 of ink.
    const std::vector<double> o = core.at("#b"), sub = core.at("#s"), super = core.at("#t");
    EXPECT_TRUE(op != "(" || o[3] == 1600) << o[3];
    return std::vector<double>{more.at("#s")[0] - sub[0], more.at("#t")[0] - super[0], sub[1] + 600 - o[1], super[1] + 600 - o[1]};
  };
  for (const char * symmetric : {"", " symmetric=false"}) {
    // Heights above the baseline of the large glyph, whose top is 1800 above it: of the baselines of the scripts, then their edges.
    const std::vector<double> m = moved("(", symmetric, "horizontal-tb");
    const auto top = [](double h) { return h >= 1750 ? -200 : h >= 1650 ? -90 : -10; };
    const auto bottom = [](double h) { return h >= 350 ? -20 : h >= 250 ? -70 : -150; };
    const double sub = 1800 - m[2], super = 1800 - m[3];
    const auto left_low = [](double h) { return h >= 100 ? -40 : -5; };
    const auto left_high = [](double h) { return h >= 250 ? -60 : -30; };
    EXPECT_EQ(m[0], std::min(bottom(sub + 600) + left_high(600), bottom(200) + left_high(200 - sub))) << symmetric;
    EXPECT_EQ(m[1], std::min(top(super - 100) + left_low(-100), top(1800) + left_low(1800 - super))) << symmetric;
  }
  // Of the parts nothing is asked: what is left is the script's own.
  const std::vector<double> parts = moved("[", "", "horizontal-tb");
  EXPECT_EQ(parts[3], 0) << "the top of the operator above the superscript's line";
  EXPECT_EQ(parts[1], -5);
  EXPECT_EQ(parts[0], -60);
  EXPECT_FALSE(clamped);
}

// Right to left the scripts are on the left of the base, and a pair before the base is not cut in.
TEST(MathFiner, TheLeftCornersOfTheBaseRightToLeft) {
  const std::string body = "<msup id=a style='direction:rtl'>" + b + t + "</msup>";
  const Laid core(body, 0), more(body, GLAY_MATH_EXTENSION_KERN);
  EXPECT_EQ(more.at("#t")[0] - core.at("#t")[0], -7 - 11) << "along the inline axis, which runs to the left";
  for (const char * pre : {"<mmultiscripts id=a><mi id=b>b</mi></mmultiscripts>", "<mmultiscripts id=a><mi id=b>b</mi><mprescripts></mprescripts></mmultiscripts>",
           "<mmultiscripts id=a><mi id=b>b</mi><mprescripts></mprescripts><mi>s</mi><mi>s</mi></mmultiscripts>"}) {
    const Laid without(pre, 0), with(pre, GLAY_MATH_EXTENSION_KERN);
    EXPECT_EQ(without.at("#b"), with.at("#b")) << pre;
    EXPECT_EQ(without.at("#a"), with.at("#a")) << pre;
  }
}

TEST(MathFiner, TheFormsForScripts) {
  const auto width = [](const std::string & style, uint32_t extensions, const char * name = "mi") {
    return Laid("<msup><mi>b</mi><" + std::string(name) + " id=s style=\"" + style + "\">p</" + name + "></msup>", extensions).at("#s")[2];
  };
  for (const char * name : {"mi", "mn", "mtext"}) {
    EXPECT_EQ(width("math-depth:0", GLAY_MATH_EXTENSION_SSTY, name), 500) << name;
    EXPECT_EQ(width("math-depth:1", GLAY_MATH_EXTENSION_SSTY, name), 550) << name;
    EXPECT_EQ(width("math-depth:2", GLAY_MATH_EXTENSION_SSTY, name), 620) << name;
    EXPECT_EQ(width("math-depth:7", GLAY_MATH_EXTENSION_SSTY, name), 620) << name;
    EXPECT_EQ(width("math-depth:-1", GLAY_MATH_EXTENSION_SSTY, name), 500) << name;
    EXPECT_EQ(width("math-depth:2", 0, name), 500) << name;
    EXPECT_EQ(width("math-depth:2", GLAY_MATH_EXTENSION_KERN | GLAY_MATH_EXTENSION_MENCLOSE, name), 500) << name;
  }
  // A script is one level deep of itself, and the author's word is the last.
  EXPECT_EQ(width("", GLAY_MATH_EXTENSION_SSTY), 550);
  EXPECT_EQ(width("font-feature-settings:'ssty' 0", GLAY_MATH_EXTENSION_SSTY), 500);
  EXPECT_EQ(width("font-feature-settings:'ssty' 2", GLAY_MATH_EXTENSION_SSTY), 620);
}

// A change of the depth, the size of the text being the same, and of the glyph a script is cut into.
TEST(MathFiner, AnEditIsLaidOutAsFromScratch) {
  const uint32_t both = GLAY_MATH_EXTENSION_SSTY | GLAY_MATH_EXTENSION_KERN;
  Laid live("<msup id=a>" + b + "<mi id=s>p</mi></msup>", both);
  const char * const styles[] = {"math-depth:2", "math-depth:0", "", "font-style:italic;math-depth:1", "font-feature-settings:'ssty' 2", "math-depth:0"};
  for (const char * style : styles) {
    ASSERT_EQ(gmark_tree_element_set_attribute(live.page.el("#s"), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
    live.page.sync();
    const GLAY_Change change{live.page.el("#s"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(live.context.c, &change, 1, nullptr), GLAY_OK);
    glay_layout_result_unref(live.result);
    live.result = nullptr;
    const GLAY_Environment env = viewport(9000, 600);
    ASSERT_EQ(glay_context_layout(live.context.c, &env, &live.result, nullptr), GLAY_OK);
    const Laid fresh("<msup id=a>" + b + "<mi id=s style=\"" + style + "\">p</mi></msup>", both);
    EXPECT_EQ(live.at("#s"), fresh.at("#s")) << style;
    EXPECT_EQ(live.at("#a"), fresh.at("#a")) << style;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
