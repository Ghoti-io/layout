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

// Scripts, limits and what is under and over a base, laid out: which layout an element has, the attributes and properties it
// reads, what is stretched along the inline axis and to what, that an edit lays out as from scratch, and what nesting costs.
// The arithmetic is test_math_scripts.cpp's and test_math_underover.cpp's; where the boxes stand is the corpus's
// (math-script-*). STIX Two Math at 100px: the brace over U+23DE is 63 wide, its larger forms 70, 140, 212.4, 284.4, 356.4,
// 428.4 (glyphs from 1493 on), then an assembly; U+0302 has forms too. An Ahem letter of `mn` is 100 wide, of `mi` 20.

#include "../math_fonts.h"
#include "../test_helpers.h"

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/core/box_math.h"
#include "../../src/flow/flow_internal.h"
}

#include <ghoti.io/layout/math.h>

#include <chrono>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <strings.h>
#include <vector>

namespace {

const char * const kSheet = "body{font:20px/1 Ahem}math{font:100px STIX}mi,mn,mtext{font-family:Ahem}mi{font-size:20px}";

GLAY_Result match(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * faces[2];
  const bool stix = query->family_count && strcasecmp(query->families[0], "STIX") == 0;
  faces[0] = math_fonts::pinned("STIXTwoMath-Regular.otf");
  faces[1] = glay_test_ahem();
  out->faces = stix ? &faces[0] : &faces[1];
  out->variations = nullptr;
  out->count = 1;
  return GLAY_OK;
}

const GLAY_Fonts * fonts() {
  static GLAY_Fonts t;
  t.size = sizeof t;
  t.match = &match;
  return &t;
}

struct Drawn {
  double x = 0, y = 0;      // of its border box in its parent's
  int glyph = -1;           // of the first piece; -1: it is text
  size_t glyphs = 0;
  double width = 0, ascent = 0, descent = 0; // of its border box
  double bar = -1;          // how wide the bar is that it draws
};

struct Laid {
  Page page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  explicit Laid(const std::string & body, const std::string & sheet = "")
      : page(body, kSheet + sheet, false, true, fonts()), context(page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts()) {
    const GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
    EXPECT_TRUE(context.refused.features.empty()) << body << context.refused.features[0];
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  Drawn of(const char * selector) const {
    const void * node = page.el(selector);
    std::vector<std::pair<const GLAY_Fragment *, GLAY_LogicalOffset>> todo{{glay_layout_result_fragment(result), {}}};
    while (!todo.empty()) {
      const auto [f, at] = todo.back();
      todo.pop_back();
      const GLAY_Box * box = glay_fragment_box(f); // NULL for a line's
      if (box && glay_box_node(box) == node && glay__box_math(box)) {
        Drawn d;
        d.x = glay_unit_to_px(at.inline_offset);
        d.y = glay_unit_to_px(at.block_offset);
        GLAY_MathGlyphs walk;
        GLAY_MathPlacedGlyph g;
        const GLAY_Baselines b = glay_fragment_baselines(f);
        d.width = glay_unit_to_px(glay_fragment_size(f).inline_size);
        d.ascent = glay_unit_to_px(b.first);
        d.descent = glay_unit_to_px(glay_fragment_size(f).block_size) - d.ascent;
        const GLAY_FragmentMath * math = glay_fragment_math(f);
        for (size_t i = 0; math && i < math->count; i++) {
          if (math->items[i].kind == GLAY_MATH_ITEM_BAR) {
            d.bar = glay_unit_to_px(math->items[i].rect.size.inline_size);
          }
        }
        if (glay_math_glyphs(f, 0, &walk) && glay_math_glyphs_next(&walk, &g)) {
          d.glyph = static_cast<int>(g.glyph);
          d.glyphs = walk.count;
        }
        return d;
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.emplace_back(glay_fragment_child(f, i), glay_fragment_child_offset(f, i));
      }
    }
    ADD_FAILURE() << selector << " has no fragment";
    return {};
  }
};

GMARK_Tree_Node * append(Page & p, GMARK_Tree_Node * parent, const char * name, const char * text = nullptr) {
  GMARK_Tree_Node *n = nullptr, *t = nullptr;
  EXPECT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_MATHML, nullptr, name, &n), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_append_child(parent, n), GMARK_TREE_OK);
  if (text) {
    EXPECT_EQ(gmark_tree_create_text(p.markup, text, std::strlen(text), &t), GMARK_TREE_OK);
    EXPECT_EQ(gmark_tree_append_child(n, t), GMARK_TREE_OK);
  }
  return n;
}

// The layouts and measures of a page, and how long it took.
struct Cost {
  uint64_t layouts = 0, measures = 0;
  double seconds = 0;
};

Cost cost(Page & p) {
  Cost out;
  for (int i = 0; i < 3; i++) {
    Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    const GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    out.layouts = glay_context_stats(cx.c).layouts;
    out.measures = glay_context_stats(cx.c).measures;
    out.seconds = i ? std::min(out.seconds, took) : took;
    glay_layout_result_unref(res);
  }
  return out;
}

// Every fragment: its box's id, its size, where its children stand, and the glyphs drawn in it.
std::vector<int64_t> flatten(const Page & p, GLAY_Context * c) {
  std::vector<int64_t> out;
  std::map<const void *, int> names;
  for (int i = 0; i < 16; i++) {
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
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const auto at = names.find(glay_fragment_box(f) ? glay_box_node(glay_fragment_box(f)) : nullptr);
    GLAY_MathGlyphs walk;
    GLAY_MathPlacedGlyph g;
    out.push_back(at == names.end() ? -1 : at->second);
    out.push_back(glay_unit_to_raw(glay_fragment_size(f).inline_size));
    out.push_back(glay_unit_to_raw(glay_fragment_size(f).block_size));
    for (bool more = glay_math_glyphs(f, 0, &walk); more && glay_math_glyphs_next(&walk, &g);) {
      out.push_back(g.glyph);
      out.push_back(static_cast<int64_t>(g.x * 64));
      out.push_back(static_cast<int64_t>(g.y * 64));
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      out.push_back(glay_unit_to_raw(glay_fragment_child_offset(f, i).inline_offset));
      out.push_back(glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset));
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

} // namespace

TEST(MathScriptBoxes, WhatIsStretchedAlongTheInlineAxis) {
  const struct {
    const char * formula;
    int glyph;
    double width; // -1: not looked at
  } cases[] = {
      // Over and under a base of 200, at its size: the first form at least as wide.
      {"<mover accent=true><mn>XX</mn><mo id=t>&#x23DE;</mo></mover>", 2112, 218},
      {"<munder accentunder=true><mn>XX</mn><mo id=t>&#x23DF;</mo></munder>", 2121, 218},
      {"<munderover accent=true accentunder=true><mn>XX</mn><mn>X</mn><mo id=t>&#x23DE;</mo></munderover>", 2112, 218},
      {"<mover accent=true><mn>XX</mn><mo id=t>&#x302;</mo></mover>", 1399, 238.4},
      // Wider than its widest form: an assembly.
      {"<mover accent=true><mn>XXXXX</mn><mo id=t>&#x23DE;</mo></mover>", 2106, -1},
      // The base, under a script of 140 (a letter of a script is 70 wide).
      {"<mover><mo id=t>&#x23DE;</mo><mn>XX</mn></mover>", 2110, 150},
      {"<munderover><mo id=t>&#x23DE;</mo><mn>X</mn><mn>XX</mn></munderover>", 2110, 150},
      // The margins of what is there count.
      {"<mover accent=true><mn style='margin:0 20px'>X</mn><mo id=t>&#x23DE;</mo></mover>", 2110, 150},
      // Nothing beside them that does not stretch: 0 first, and then what that gives, 63.
      {"<mover accent=true><mo>&#x23DE;</mo><mo id=t>&#x23DF;</mo></mover>", 2114, 63},
      {"<mover><mo>&#x23DE;</mo><mo id=t>&#x23DF;</mo></mover>", 2118, 70},
      // An embellished operator hands it to its core, and takes it before what it would find of its own.
      {"<mover><mrow><mstyle><mo id=t>&#x23DE;</mo></mstyle></mrow><mn>XX</mn></mover>", 2110, 150},
      {"<mover><msup><mo id=t>&#x23DE;</mo><mn>X</mn></msup><mn>XX</mn></mover>", 2110, 150},
      {"<mover><mmultiscripts><mo id=t>&#x23DE;</mo><mn>X</mn><mn>X</mn></mmultiscripts><mn>XX</mn></mover>", 2110, 150},
      {"<mover><munder><mo id=t>&#x23DE;</mo><mn>X</mn></munder><mn>XX</mn></mover>", 2110, 150},
      {"<mover><munder><mo>&#x23DE;</mo><mo id=t>&#x23DF;</mo></munder><mn>XX</mn></mover>", 2121, -1}, // 150, of 70px
      // Neither the least nor the greatest size has a part in it.
      {"<mover accent=true><mn>XX</mn><mo id=t minsize=900px>&#x23DE;</mo></mover>", 2112, 218},
      {"<mover accent=true><mn>XX</mn><mo id=t maxsize=9px>&#x23DE;</mo></mover>", 2112, 218},
      // What is not stretched.
      {"<mover accent=true><mn>XX</mn><mo id=t stretchy=false>&#x23DE;</mo></mover>", -1, 63},
      {"<mover accent=true><mn>XX</mn><mo id=t>(</mo></mover>", -1, 35.7},
      {"<mover accent=true><mn>XX</mn><mrow><mo id=t>&#x23DE;</mo><mn>X</mn></mrow></mover>", -1, 63},
      {"<mrow><mn>XX</mn><mo id=t>&#x23DE;</mo></mrow>", -1, 63},
      {"<msup><mn>XX</mn><mo id=t>&#x23DE;</mo></msup>", -1, 44.1},
      {"<mover><mn>XX</mn><mo id=t>&#x23DE;</mo><mn>X</mn></mover>", -1, -1},
      {"<munder><mo id=t movablelimits=true>&#x23DE;</mo><mn>XX</mn></munder>", -1, 63}, // (it is an msub)
  };
  for (const auto & k : cases) {
    Laid l(std::string("<math>") + k.formula + "</math>");
    const Drawn d = l.of("#t");
    EXPECT_EQ(d.glyph, k.glyph) << k.formula;
    if (k.width >= 0) {
      EXPECT_NEAR(d.width, k.width, 0.12) << k.formula;
    }
  }
}

// What an embellished operator is told goes to its core and to nothing else that is one.
TEST(MathScriptBoxes, OnlyTheCoreTakesWhatIsTold) {
  for (const char * formula : {
           "<msup><mo id=a>(</mo><mo id=b>(</mo></msup>",
           "<msub><mo id=a>(</mo><mo id=b>(</mo></msub>",
           "<msubsup><mrow><mo id=a>(</mo></mrow><mrow><mo id=b>(</mo></mrow><mn>X</mn></msubsup>",
           "<munder><mo id=a>(</mo><mo id=b>(</mo></munder>",
           "<munderover><mo id=a>(</mo><mn>X</mn><mo id=b>(</mo></munderover>",
           "<mmultiscripts><mo id=a>(</mo><mprescripts/><mo id=b>(</mo><mn>X</mn></mmultiscripts>",
       }) {
    Laid l(std::string("<math><mrow>") + formula + "<mn style='font-size:300px'>X</mn></mrow></math>");
    EXPECT_GT(l.of("#a").glyph, 1064) << formula;
    EXPECT_LE(l.of("#b").glyph, 1064) << formula; // (its own size, where a row of its own finds nothing beside it)
  }
}

// The text gives it to a numerator too. Neither Chromium 159 nor Firefox 162 does, and one is as it is alone.
TEST(MathScriptBoxes, ANumeratorIsNotStretched) {
  Laid l("<math><mrow><mfrac id=f><mo id=a>(</mo><mn>X</mn></mfrac><mn style='font-size:300px'>X</mn></mrow>"
         "<mover><mfrac><mo id=b>&#x23DE;</mo><mn>X</mn></mfrac><mn>XXX</mn></mover>"
         "<mrow><mfrac><mo id=c>(</mo></mfrac><mn style='font-size:300px'>X</mn></mrow></math>");
  EXPECT_EQ(l.of("#a").glyph, -1);
  EXPECT_EQ(l.of("#b").glyph, -1);
  EXPECT_GT(l.of("#c").glyph, 1064) << "without a denominator it is a row";
}

// One that is drawn wider than it was measured widens what holds it, and no more than a box may be.
TEST(MathScriptBoxes, WhatIsDrawnWiderWidensWhatHoldsIt) {
  const std::string v = "<mover id=v accent=true><mn>XX</mn><mo id=t>&#x23DE;</mo></mover>";
  Laid l("<math id=m><mrow id=r>" + v + "</mrow><mfrac id=f><mover accent=true><mn>XX</mn><mo>&#x23DE;</mo></mover><mn>X</mn></mfrac></math>");
  const double t = l.of("#t").width;
  EXPECT_NEAR(t, 218, 0.12);
  EXPECT_EQ(l.of("#v").width, t);
  EXPECT_EQ(l.of("#r").width, t);
  EXPECT_LT(l.of("#f").bar, t); // (its numerator is set smaller)
  EXPECT_GT(l.of("#f").bar, 140);
  EXPECT_EQ(l.of("#m").width, t + l.of("#f").width);
  const struct {
    const char * style;
    double t, v, r, x; // the widths of the three, and where the operator stands in its parent
  } cases[] = {
      {"#r{max-width:205px}", 218, 218, 205, 0},
      {"#r{min-width:250px}", 218, 218, 250, 0},
      {"#v{width:300px}", 218, 300, 300, 41},
      {"#v{width:210px}", 218, 210, 210, -4},
      {"#t{max-width:210px}", 210, 210, 210, 0},
      {"#t{padding:0 5px}", 228, 228, 228, 0},
      {"#t{width:80px}", 80, 200, 200, 60},
  };
  for (const auto & k : cases) {
    Laid s("<math><mrow id=r>" + v + "</mrow></math>", k.style);
    EXPECT_NEAR(s.of("#t").width, k.t, 0.12) << k.style;
    EXPECT_NEAR(s.of("#v").width, k.v, 0.12) << k.style;
    EXPECT_NEAR(s.of("#r").width, k.r, 0.12) << k.style;
    EXPECT_NEAR(s.of("#t").x, k.x, 0.12) << k.style;
    EXPECT_EQ(s.of("#t").glyph, 2112) << k.style;
  }
}

// The scripts of a base are placed by its ink, which is that of the glyph it was stretched to.
TEST(MathScriptBoxes, ScriptsStandByTheInkOfAStretchedBase) {
  Laid l("<math><mrow><msup><mo id=a>(</mo><mn id=u>X</mn></msup><msub><mo id=b>(</mo><mn id=w>X</mn></msub><mn style='font-size:300px'>X</mn></mrow></math>");
  const Drawn a = l.of("#a"), b = l.of("#b");
  ASSERT_GT(a.glyph, 1064);
  // The superscript, 56 above its baseline, is on one SuperscriptBaselineDropMax, 23, below the top of the ink.
  EXPECT_NEAR(a.y - l.of("#u").y, 56 - 23, 0.1);
  // The subscript's is SubscriptBaselineDropMin, 16, below the foot of it.
  EXPECT_NEAR(l.of("#w").y - b.y, b.ascent + b.descent + 16 - 56, 0.1);
  EXPECT_EQ(l.of("#u").x, a.width);
  // Over a stretched brace: its ink, 83.5 above the baseline, and StretchStackTopShiftUp, 80.
  Laid o("<math><mover><mo id=a>&#x23DE;</mo><mn id=u>XX</mn></mover></math>");
  EXPECT_NEAR(o.of("#a").ascent, 83.5, 0.1);
  EXPECT_NEAR(o.of("#a").y - o.of("#u").y, 80 + 56, 0.1);
}

TEST(MathScriptBoxes, LimitsMoveInCompactStyle) {
  const double kCorrection = 23; // of the integral, which a subscript is moved back by
  const struct {
    const char * op;
    bool compact, beside;
  } cases[] = {
      {"<mo id=t>&sum;</mo>", true, true},
      {"<mo id=t>&sum;</mo>", false, false},
      {"<mo id=t movablelimits=false>&sum;</mo>", true, false},
      {"<mrow id=t><mo>&sum;</mo></mrow>", true, true},
      {"<mo id=t>&int;</mo>", true, false},
      {"<mo id=t movablelimits=true>&int;</mo>", true, true},
      {"<mo id=t movablelimits=TRUE>+</mo>", true, true},
      {"<mi id=t movablelimits=true>X</mi>", true, false},
      {"<mrow id=t><mo>&sum;</mo><mi>X</mi></mrow>", true, false},
  };
  for (const auto & k : cases) {
    const std::string sheet = std::string("math{math-style:") + (k.compact ? "compact" : "normal") + "}";
    for (const char * name : {"munder", "mover", "munderover"}) {
      const bool both = std::strlen(name) > 6;
      Laid l(std::string("<math><") + name + " id=s>" + k.op + "<mn id=u>X</mn>" + (both ? "<mn id=o>X</mn>" : "") + "</" + name + "></math>", sheet);
      const Drawn t = l.of("#t"), u = l.of("#u"), s = l.of("#s");
      if (k.beside) {
        EXPECT_NEAR(u.x, t.width - (std::strstr(k.op, "int") && std::strcmp(name, "mover") != 0 ? kCorrection : 0), 0.05) << name << k.op;
        EXPECT_NEAR(s.width, t.width + 70 + 4, 0.05) << name << k.op;
      }
      else {
        EXPECT_NEAR(u.x + u.width / 2, t.x + t.width / 2, 0.05) << name << k.op;
        EXPECT_EQ(s.width, std::max(t.width, 70.)) << name << k.op;
      }
      if (std::strcmp(name, "mover") == 0) {
        EXPECT_LT(u.y, t.y) << k.op;
      }
      else {
        EXPECT_GT(u.y, t.y) << k.op;
      }
      if (both) {
        EXPECT_LT(l.of("#o").y, t.y) << k.op;
      }
    }
  }
}

TEST(MathScriptBoxes, AnAccentHasNoGap) {
  // The base is 80 above the baseline and 20 below it, the script 10 of ink. Without `accent` the gap is OverbarVerticalGap,
  // 17.5, and beyond the script is OverbarExtraAscender, 6.8, in both cases; under the base the like.
  const auto ink = [](const std::string & element, const std::string & attribute) {
    const bool both = element == "munderover";
    const std::string script = "<mspace height=10px style='width:5px;height:10px'></mspace>";
    Laid l("<math><" + element + " id=s " + attribute + "><mn>X</mn>" + script + (both ? script : "") + "</" + element + "></math>");
    const Drawn s = l.of("#s");
    return std::pair<double, double>(s.ascent, s.descent);
  };
  const auto near = [](std::pair<double, double> got, double ascent, double descent, const std::string & what) {
    EXPECT_NEAR(got.first, ascent, 0.07) << what;
    EXPECT_NEAR(got.second, descent, 0.07) << what;
  };
  const double far = 80 + 17.5 + 10 + 6.8, close = 80 + 10 + 6.8;
  for (const char * value : {"true", "TRUE", "tRuE"}) {
    near(ink("mover", std::string("accent=") + value), close, 20, value);
    near(ink("munder", std::string("accentunder=") + value), 80, close - 60, value);
  }
  for (const char * value : {"''", "1", "false", "truer", "tru", "accent"}) {
    near(ink("mover", std::string("accent=") + value), far, 20, value);
    near(ink("munder", std::string("accentunder=") + value), 80, far - 60, value);
  }
  near(ink("mover", ""), far, 20, "none");
  near(ink("mover", "accentunder=true"), far, 20, "the other's");
  near(ink("munder", "accent=true"), 80, far - 60, "the other's");
  near(ink("munderover", "accent=true"), close, far - 60, "over");
  near(ink("munderover", "accentunder=true"), far, close - 60, "under");
  // A base lower than AccentBaseHeight, 48, has its accent at that height.
  Laid low("<math><mover id=s accent=true><mspace height=30px style='width:5px;height:30px'></mspace><mspace height=10px style='width:5px;height:10px'></mspace></mover></math>");
  EXPECT_NEAR(low.of("#s").ascent, 48 + 10 + 6.8, 0.07);
}

TEST(MathScriptBoxes, ACompactShiftIsLower) {
  // On an empty base: SuperscriptShiftUp, 36, or SuperscriptShiftUpCramped, 25.2.
  for (const char * name : {"msup", "msubsup", "mmultiscripts"}) {
    for (bool compact : {false, true}) {
      const std::string sub = std::strcmp(name, "msup") == 0 ? "" : "<mspace></mspace>";
      Laid l(std::string("<math><") + name + " id=s><mn></mn>" + sub + "<mspace height=10px style='width:5px;height:10px'></mspace></" + name + "></math>",
          std::string("math{math-shift:") + (compact ? "compact" : "normal") + "}");
      EXPECT_NEAR(l.of("#s").ascent, compact ? 35.2 : 46, 0.07) << name;
    }
  }
}

// With other children than an element asks for it is a row: they stand on one baseline, one after another.
TEST(MathScriptBoxes, OneWithOtherChildrenIsARow) {
  const struct {
    const char * name;
    size_t least, most; // the children that are laid out in its own way
  } cases[] = {{"msub", 2, 2}, {"msup", 2, 2}, {"msubsup", 3, 3}, {"munder", 2, 2}, {"mover", 2, 2}, {"munderover", 3, 3}};
  for (const auto & k : cases) {
    for (size_t n = 0; n < 6; n++) {
      std::string kids;
      for (size_t i = 0; i < n; i++) {
        kids += "<mn id=c" + std::to_string(i) + ">X</mn>";
      }
      // One that makes no box, or is out of the flow, is none.
      kids += "<mn style='display:none'>X</mn><mn style='position:absolute'>X</mn>";
      Laid l(std::string("<math><") + k.name + " id=s>" + kids + "</" + k.name + "></math>");
      if (!n) {
        EXPECT_EQ(l.of("#s").width, 0) << k.name;
        continue;
      }
      double sum = 0;
      bool row = true;
      for (size_t i = 0; i < n; i++) {
        const Drawn c = l.of(("#c" + std::to_string(i)).c_str());
        const Drawn first = l.of("#c0");
        row = row && c.x == sum && std::abs(c.y + c.ascent - first.y - first.ascent) < 0.05;
        sum += c.width;
      }
      EXPECT_EQ(row, n < k.least || n > k.most) << k.name << " of " << n;
    }
  }
}

// "A valid mmultiscripts element": b is the base, s a script, p an mprescripts, n one that makes no box.
TEST(MathScriptBoxes, WhichPrescriptsAreValid) {
  const struct {
    const char * kids;
    int pairs; // -1: it is a row
  } cases[] = {
      {"bss", 1}, {"bssss", 2}, {"bpss", 1}, {"bssp", 1}, {"bssnss", 2}, {"bsspss", 2}, {"bsspssss", 3}, {"bpssss", 2},
      {"bs", -1}, {"bsss", -1}, {"bps", -1}, {"bssps", -1}, {"bsp", -1}, {"bspss", -1}, {"bsspssp", -1}, {"bpssp", -1}, {"bpspss", -1},
      {"bpp", -1}, {"pss", -1}, {"psss", -1},
  };
  for (const auto & k : cases) {
    std::string kids;
    int scripts = -1;
    for (const char * c = k.kids; *c; c++) {
      scripts += *c == 'b' || *c == 's';
      kids += *c == 'p' ? "<mprescripts></mprescripts>" : *c == 'n' ? "<mprescripts style='display:none'></mprescripts>" : "<mn style='font-size:50px'>X</mn>";
    }
    Laid l("<math><mmultiscripts id=s>" + kids + "</mmultiscripts></math>");
    EXPECT_NEAR(l.of("#s").width, k.pairs < 0 ? 50 * (scripts + 1) : 50 + 54 * k.pairs, 0.05) << k.kids;
  }
  // By its name, whatever it is laid out as and whatever it holds.
  Laid l("<math><mmultiscripts id=s><mn style='font-size:50px' id=base>X</mn><mprescripts id=p style='display:block math'><mn style='font-size:50px'>X</mn></mprescripts>"
         "<mn style='font-size:50px' id=a>X</mn><mn style='font-size:50px' id=b>X</mn></mmultiscripts></math>");
  EXPECT_EQ(l.of("#a").x, l.of("#b").x);
  EXPECT_NEAR(l.of("#a").x, 4, 0.05);
  EXPECT_NEAR(l.of("#base").x, 54, 0.05) << "what is ahead of the base makes room for itself";
}

// One edit after another, of attributes, text, styles and children, against a context made from the page as it is.
TEST(MathScriptBoxes, AnEditedFormulaIsLaidOutAsFromScratch) {
  const char * const body = "<div id=e0>XX <math id=e1><mrow id=e2><munderover id=e3><mrow id=e4><mo id=e5>&#x23DE;</mo></mrow><mn id=e6>XX</mn><mo id=e7>&#x2192;</mo></munderover>"
                            "<mmultiscripts id=e8><mo id=e9>(</mo><mn id=e10>X</mn><mi id=e11>X</mi><mprescripts id=e12></mprescripts><mn>X</mn><mn>X</mn></mmultiscripts></mrow>"
                            "<msup id=e13><mo id=e14>&sum;</mo><mn id=e15>X</mn></msup></math></div>";
  const char * const ops[] = {"#e5", "#e7", "#e9", "#e14"};
  const char * const limits[] = {"#e3", "#e4", "#e8", "#e13"};
  const char * const names[] = {"form", "stretchy", "largeop", "movablelimits", "lspace", "minsize"};
  const char * const values[] = {"prefix", "postfix", "true", "false", "3px", "150%", "zz", nullptr};
  const char * const styles[] = {"", "font-size:33px", "font-size:200px", "padding:3px", "border:2px solid", "margin:-3px 4px", "margin:0 90px", "display:none",
      "display:block", "position:absolute", "width:70px", "min-width:90px", "max-width:9px", "direction:rtl", "math-style:normal", "math-shift:compact", "contain:layout",
      "height:9px", "overflow:scroll", "font-family:Ahem", "writing-mode:vertical-rl"};
  const char * const texts[] = {"(", "\xE2\x8F\x9E", "\xE2\x8F\x9F", "\xCC\x82", "\xE2\x88\x91", "\xE2\x88\xAB", "((", "", "\xE2\x86\x92"};
  std::mt19937 rng(20261223);
  size_t hits = 0, compared = 0;
  for (int seq = 0; seq < 40; seq++) {
    Page live(body, kSheet, false, true, fonts()), shadow(body, kSheet, false, true, fonts());
    Context cx(live, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    flatten(live, cx.c);
    for (int step = 0; step < 16; step++) {
      GLAY_Change change{};
      std::string said;
      const unsigned what = rng() % 8;
      const char * const op = ops[rng() % 4];
      if (what < 3) {
        const bool accent = what == 0;
        const char * const at = accent ? limits[rng() % 4] : op;
        const char * const name = accent ? (rng() % 2 ? "accent" : "accentunder") : names[rng() % 6];
        const char * const value = accent ? (rng() % 2 ? "true" : nullptr) : values[rng() % 8];
        for (Page * p : {&live, &shadow}) {
          if (value) {
            ASSERT_EQ(gmark_tree_element_set_attribute(p->el(at), nullptr, nullptr, name, value, std::strlen(value)), GMARK_TREE_OK);
          }
          else {
            gmark_tree_element_remove_attribute(p->el(at), nullptr, name);
          }
          p->sync();
        }
        change = {live.el(at), GLAY_CHANGE_CHILDREN};
        said = std::string(at) + " " + name + "=" + (value ? value : "(none)");
      }
      else if (what == 3) {
        const char * const text = texts[rng() % 9];
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_node_set_data(gmark_tree_node_first_child(p->el(op)), text, std::strlen(text)), GMARK_TREE_OK);
          p->sync();
        }
        change = {gmark_tree_node_first_child(live.el(op)), GLAY_CHANGE_TEXT};
        said = std::string(op) + " text " + text;
      }
      else if (what == 4) {
        // A child moves: the counts of two elements change with it.
        const std::string sel = "#e" + std::to_string(std::vector<int>{5, 6, 7, 9, 10, 12, 14, 15}[rng() % 8]);
        const char * const to = limits[rng() % 4];
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_append_child(p->el(to), p->el(sel.c_str())), GMARK_TREE_OK);
          p->sync();
        }
        change = {live.el("#e1"), GLAY_CHANGE_CHILDREN};
        said = sel + " into " + to;
      }
      else {
        const std::string sel = "#e" + std::to_string(rng() % 16);
        const std::string style = styles[rng() % (sizeof styles / sizeof styles[0])];
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel.c_str()), nullptr, nullptr, "style", style.c_str(), style.size()), GMARK_TREE_OK);
          p->sync();
        }
        change = {live.el(sel.c_str()), GLAY_CHANGE_STYLE};
        said = sel + " " + style;
      }
      ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
      const uint64_t before = glay_context_stats(cx.c).cache_hits;
      const std::vector<int64_t> got = flatten(live, cx.c);
      hits += glay_context_stats(cx.c).cache_hits > before;
      Context fresh(shadow, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
      ASSERT_EQ(got, flatten(shadow, fresh.c)) << "sequence " << seq << " step " << step << ": " << said;
      compared++;
    }
  }
  EXPECT_EQ(compared, 640u);
  EXPECT_GT(hits, 10u);
}

// However deep scripts and limits are nested, a box is laid out at most twice, and a formula of twice the depth takes about
// twice the time.
TEST(MathScriptBoxes, ABoxIsLaidOutTwiceAtMostAtAnyDepth) {
  enum { BRACES, BASES, TALL, SCRIPTS, MIXED, MULTI, SHAPES };
  const char * const brace = "\xE2\x8F\x9E";
  for (int shape = 0; shape < SHAPES; shape++) {
    Cost took[2];
    for (int i = 0; i < 2; i++) {
      const int n = (i ? 2 : 1) * 200;
      uint64_t boxes = 0;
      Page p("", kSheet, false, true, fonts());
      GMARK_Tree_Node * at = append(p, p.el("body"), "math");
      GMARK_Tree_Node * const row = at = append(p, at, "mrow");
      for (int k = 0; k < n; k++) {
        const char * const name = shape == BRACES || shape == BASES ? "mover" : shape == MULTI ? "mmultiscripts" : shape == MIXED && k % 2 ? "munder" : "msup";
        GMARK_Tree_Node * e = append(p, at, name);
        if (shape == SCRIPTS) {
          append(p, e, "mo", "("); // each script is a row that stretches an operator of its own
          at = append(p, e, "mrow");
          append(p, at, "mo", "(");
          boxes += 4;
          continue;
        }
        at = append(p, e, "mrow");
        if (shape == BRACES || (shape == MIXED && k % 2)) {
          append(p, e, "mo", brace);
        }
        else {
          append(p, e, "mi", "X");
        }
        if (shape == MULTI) {
          append(p, e, "mo", "(");
          boxes += 1;
        }
        boxes += 3;
      }
      append(p, at, "mo", shape == TALL || shape == MULTI ? "(" : brace); // the core of all of them
      if (shape == TALL || shape == MULTI) {
        append(p, row, "mn", "X"); // what the whole is stretched to
      }
      p.sync();
      took[i] = cost(p);
      EXPECT_GE(took[i].layouts, boxes) << shape << " of " << n; // (the population: none is left out)
      EXPECT_LE(took[i].layouts, 2 * boxes + 10) << shape << " of " << n;
      EXPECT_LE(took[i].measures, 2 * boxes + 10) << shape << " of " << n;
    }
    EXPECT_LE(took[1].layouts, 2 * took[0].layouts + 10) << shape;
    EXPECT_LT(took[1].seconds, 4 * took[0].seconds) << shape << ": " << took[0].seconds << " s for the half";
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
