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

// Operators in a formula: what each is stretched to and the glyph it is drawn as, which children of a row wait for the
// others, that an edit lays out as from scratch, and what nested and hostile operators cost. The numbers are worked out from
// MathML Core and STIX Two Math's own at 100px: axis 25.8, "(" 73.6 above the baseline and 19.6 below it, its larger forms
// 118.7, 142.7, 166.7, 190.7, 214.5... tall (glyphs 1301, 1302, ...). Where the boxes stand is the corpus's (math-op-*).

#include "../math_fonts.h"
#include "../test_helpers.h"

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/core/box_math.h"
#include "../../src/flow/flow_internal.h"
}

#include <ghoti.io/layout/math.h>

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
      : page(body, kSheet + sheet, false, true), context(page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts()) {
    const GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  Drawn of(const char * selector) const {
    const void * node = page.el(selector);
    std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(result));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      const GLAY_Box * box = glay_fragment_box(f); // NULL for a line's
      if (box && glay_box_node(box) == node && glay__box_math(box)) {
        Drawn d;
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
        todo.push_back(glay_fragment_child(f, i));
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

// A parenthesis of a font size beside a square of Ahem of so many em, whose ink it is stretched to.
Drawn parenthesis(double size, double target) {
  const Laid l("<math><mrow><mo id=t symmetric=false>(</mo><mn style='font-size:" + std::to_string(target) + "em'>X</mn></mrow></math>",
      "math{font-size:" + std::to_string(size) + "px}");
  return l.of("#t");
}

} // namespace

// A token's and a large operator's ink reaches whole device px from the baseline, each way; an operator is then centered on the
// axis. Chromium 159's boxes in device px, recorded with hinting off, so that its ink is the font's outline.
TEST(MathOperators, InkIsOutToWholeDevicePixels) {
  const struct {
    double ratio, size;
    const char * text;
    double ascent, descent;
  } rows[] = {
      {1, 17, "∑", 15.88, 7.125}, {1, 17, "∫", 24.88, 16.12}, {1, 17, "b", 12, 1}, {1, 17, "g", 9, 4},
      {1, 17, "4", 11, 0}, {1, 17, "Q", 12, 3}, {1, 17, "=", 7, -2}, {1, 17, "−", 5, -3},
      {1, 40, "∑", 37.31, 16.69}, {1, 40, "∫", 57.81, 37.19}, {1, 40, "b", 29, 1}, {1, 40, "g", 20, 10},
      {1, 40, "4", 26, 0}, {1, 40, "Q", 27, 7}, {1, 40, "=", 16, -4}, {1, 40, "−", 12, -9},
      {1.5, 17, "∑", 24.08, 10.92}, {1.5, 17, "∫", 37.08, 23.92}, {1.5, 17, "b", 18, 1}, {1.5, 17, "g", 13, 6},
      {1.5, 17, "4", 17, 0}, {1.5, 17, "Q", 18, 5}, {1.5, 17, "=", 11, -3}, {1.5, 17, "−", 8, -5},
      {1.5, 40, "∑", 55.97, 25.03}, {1.5, 40, "∫", 86.47, 55.53}, {1.5, 40, "b", 43, 1}, {1.5, 40, "g", 30, 15},
      {1.5, 40, "4", 39, 0}, {1.5, 40, "Q", 41, 11}, {1.5, 40, "=", 24, -7}, {1.5, 40, "−", 18, -13},
      {2, 17, "∑", 31.77, 14.23}, {2, 17, "∫", 49.27, 31.73}, {2, 17, "b", 24, 1}, {2, 17, "g", 17, 8},
      {2, 17, "4", 22, 0}, {2, 17, "Q", 23, 6}, {2, 17, "=", 14, -4}, {2, 17, "−", 10, -7},
      {2, 40, "∑", 74.12, 32.88}, {2, 40, "∫", 115.1, 73.88}, {2, 40, "b", 57, 1}, {2, 40, "g", 39, 19},
      {2, 40, "4", 52, 0}, {2, 40, "Q", 54, 14}, {2, 40, "=", 32, -9}, {2, 40, "−", 24, -18},
  };
  for (const auto & row : rows) {
    SCOPED_TRACE(::testing::Message() << row.text << " of " << row.size << "px at " << row.ratio);
    const AtRatio at(row.ratio);
    const Laid l("<math display=block><mo id=t>" + std::string(row.text) + "</mo></math>",
        "math{font-size:" + std::to_string(row.size) + "px}");
    const Drawn d = l.of("#t");
    EXPECT_NEAR(d.ascent, row.ascent, 0.051); // four digits were kept
    EXPECT_NEAR(d.descent, row.descent, 0.051);
  }
}

// So does the ink of the one glyph a stretched operator is drawn with, about its own baseline and before it is centered.
// The font's parentheses of 1427 and 2625 units, which 1.3em and 2.45em ask for, have ink of 983 and 443, 1582 and 1042 units
// above and below the baseline: 40px at 1 has 39.32 and 17.72, 40 and 18 px, and at 1.5, 58.98 and 26.58, 59 and 27.
TEST(MathOperators, AStretchedGlyphIsOutToWholeDevicePixels) {
  const struct {
    double ratio, size, target, height;
  } rows[] = {
      {1, 17, 1.3, 17 + 8}, {1, 17, 2.45, 27 + 18}, {1, 40, 1.3, 40 + 18}, {1, 40, 2.45, 64 + 42},
      {1.5, 17, 1.3, 26 + 12}, {1.5, 17, 2.45, 41 + 27}, {1.5, 40, 1.3, 59 + 27}, {1.5, 40, 2.45, 95 + 63},
      {2, 17, 1.3, 34 + 16}, {2, 17, 2.45, 54 + 36}, {2, 40, 1.3, 79 + 36}, {2, 40, 2.45, 127 + 84},
  };
  for (const auto & row : rows) {
    SCOPED_TRACE(::testing::Message() << row.size << "px at " << row.ratio << ", " << row.target << "em");
    const AtRatio at(row.ratio);
    const Drawn d = parenthesis(row.size, row.target);
    EXPECT_EQ(d.glyphs, 1u);
    EXPECT_EQ(d.ascent + d.descent, row.height);
  }
}

// An assembly of parts is as tall as they come out. 212.156 and 90.484 device px are what Chromium 159 gives at each ratio for
// the same size in device px.
TEST(MathOperators, AnAssemblyIsNotRoundedToDevicePixels) {
  for (double ratio : {1., 1.5, 2.}) {
    for (const auto & [size, height] : {std::pair{17., 90.484}, std::pair{40., 212.156}}) {
      SCOPED_TRACE(::testing::Message() << size << " device px at " << ratio);
      const AtRatio at(ratio);
      const Drawn d = parenthesis(size / ratio, 4.8);
      const double tall = d.ascent + d.descent;
      EXPECT_GT(d.glyphs, 1u);
      EXPECT_NEAR(tall, height, 0.4); // (the overlap of its parts is held in 1/64 px here)
      EXPECT_GT(std::abs(tall - std::round(tall)), 0.05);
    }
  }
}

// The second form is of 1187 units and its ink of 863 and 323, 35 and 13 px at 40px, and the first's 30 and 8: they are taken up
// to targets of 48 and 38, as in Chromium 159. The mn is a square of Ahem, of whole px above and below its baseline.
TEST(MathOperators, AFormIsAsTallAsItsBoxWhenItIsChosen) {
  for (const auto & [target, height] : {std::pair{30, 38}, std::pair{40, 48}, std::pair{50, 58}}) {
    const Laid l("<math><mrow><mo id=t symmetric=false>(</mo><mn style='font-size:" + std::to_string(target) + "px'>X</mn></mrow></math>",
        "math{font-size:40px}");
    const Drawn d = l.of("#t");
    EXPECT_EQ(d.ascent + d.descent, height) << target;
  }
  for (const auto & [least, height] : {std::pair{"38px", 38}, std::pair{"38.1px", 48}, std::pair{"48px", 48}, std::pair{"48.1px", 58}}) {
    const Laid l(std::string("<math><mrow><mo id=t minsize=") + least + ">(</mo></mrow></math>", "math{font-size:40px}");
    const Drawn d = l.of("#t");
    EXPECT_EQ(d.ascent + d.descent, height) << least;
  }
}

// With nothing beside it a parenthesis is stretched to its own ink, which its glyph covers at every size.
TEST(MathOperators, AnOperatorAloneKeepsItsSize) {
  for (double size : {10., 17., 40., 71.}) {
    const Laid l("<math><mrow><mo id=t>(</mo></mrow></math>", "math{font-size:" + std::to_string(size) + "px}");
    const Drawn d = l.of("#t");
    EXPECT_EQ(d.ascent + d.descent, std::ceil(size * 0.736) + std::ceil(size * 0.196)) << size;
  }
}

// Which text a painter draws unhinted: a formula's, in a token or in another element in it, and nothing beside it.
TEST(MathOperators, TheTextOfAFormulaIsMathText) {
  const Laid l("<p id=p>X</p><math><mi id=i>X</mi><mo id=o>=</mo><mtext id=h><span id=s>X</span></mtext>"
               "<semantics><mi></mi><annotation id=a style=display:inline>X</annotation></semantics>"
               "<mtable><mtr><mtd id=c><mtext id=m>X</mtext></mtd></mtr></mtable></math>");
  GLAY_ContextView view{};
  glay__context_view(l.context.c, &view);
  std::map<const void *, bool> said;
  std::vector<const GLAY_Box *> todo(1, glay_box_tree_root(view.boxes));
  while (!todo.empty()) {
    const GLAY_Box * b = todo.back();
    todo.pop_back();
    if (glay_box_text(b, nullptr) && glay_box_parent(b)) {
      const GLAY_Box * in = glay_box_parent(b);
      while (glay_box_anonymous(in)) {
        in = glay_box_parent(in);
      }
      said[glay_box_node(in)] = glay_box_math_text(b);
    }
    else {
      EXPECT_FALSE(glay_box_math_text(b));
    }
    for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
      todo.push_back(k);
    }
  }
  const std::map<const void *, bool> want = {
      {l.page.el("#p"), false}, {l.page.el("#i"), true}, {l.page.el("#o"), true},
      {l.page.el("#s"), true}, {l.page.el("#a"), true}, {l.page.el("#m"), true}};
  EXPECT_EQ(said, want);
  EXPECT_FALSE(glay_box_math_text(nullptr));
}

TEST(MathOperators, AFenceIsStretchedToItsRow) {
  const struct {
    const char * row;
    int glyph;
    double width, ascent, descent;
  } cases[] = {
      // Each glyph's ink is out to whole px above and below its baseline, then centered: "(" is 74 and 20, 47 on each side of the axis.
      // A form is as tall as that when it is chosen.
      // The Ahem letter reaches 80 above and 20 below. Symmetric about the axis: 54.2 each way, so 108.4.
      {"<mo id=t>(</mo><mn>X</mn>", 1301, 38.1, 60 + 25.8, 60 - 25.8},
      {"<mn>X</mn><mo id=t form=prefix>(</mo>", 1301, 38.1, 85.8, 34.2},
      // Not symmetric: 100 tall, and the middle of the glyph at the middle of the letter, 30 above the baseline.
      {"<mo id=t symmetric=false>(</mo><mn>X</mn>", 1301, 38.1, 90, 30},
      // Nothing beside it, or only others that stretch: 0, then what that gives; the character's own height is its least size.
      {"<mo id=t>(</mo>", 1064, 35.7, 47 + 25.8, 47 - 25.8},
      {"<mo id=t>(</mo><mo>)</mo>", 1064, 35.7, 72.8, 21.2},
      // The others are laid out as they are first: this one is 188 tall, and 239.6 is asked for.
      {"<mo id=t>(</mo><mo style='font-size:200px'>(</mo>", 1306, -1, 120 + 25.8, 120 - 25.8},
      // minsize: 59.6 is asked for. The first form of 200 or more is 214.5 tall.
      {"<mo id=t minsize=200px>(</mo><mi>X</mi>", 1305, 47.3, 108 + 25.8, 108 - 25.8},
      {"<mo id=t minsize=200px maxsize=100px>(</mo><mi>X</mi>", 1305, 47.3, 133.8, 82.2},
      {"<mo id=t minsize=2em>(</mo><mi>X</mi>", 1305, 47.3, 133.8, 82.2},
      // Nothing to be stretched to: minsize about the axis.
      {"<mo id=t symmetric=false minsize=200px>(</mo><mn></mn>", 1305, 47.3, 133.8, 82.2},
      // maxsize: 428.4 is asked for.
      {"<mo id=t maxsize=120px>(</mo><mn style='font-size:300px'>X</mn>", 1301, 38.1, 85.8, 34.2},
      {"<mo id=t maxsize=121px>(</mo><mn style='font-size:300px'>X</mn>", 1302, -1, 72 + 25.8, 72 - 25.8},
      {"<mo id=t maxsize=150%>(</mo><mn style='font-size:300px'>X</mn>", 1302, -1, 97.8, 46.2}, // 141
      {"<mo id=t minsize=-4em maxsize=0>(</mo><mn>X</mn>", 1064, 35.7, 72.8, 21.2},
      // An operator in rows of its own is told the same.
      {"<mrow><mstyle><mo id=t>(</mo></mstyle></mrow><mn>X</mn>", 1301, 38.1, 85.8, 34.2},
      // A row that is no embellished operator stretches its own.
      {"<mrow><mo id=t>(</mo><mi>X</mi></mrow><mn>X</mn>", 1064, 35.7, 72.8, 21.2},
      // A child's ink is what counts, a border among it and neither margins nor padding; and a comment is no text.
      {"<mo id=t>(<!-- --></mo><mi style='margin-top:92px'>X</mi>", 1064, 35.7, 72.8, 21.2},
      {"<mo id=t>(</mo><mi style='padding-top:92px'>X</mi>", 1064, 35.7, 72.8, 21.2},
      {"<mo id=t>(</mo><mi style='border-top:92px solid'>X</mi>", 1303, -1, 84 + 25.8, 84 - 25.8},
  };
  for (const auto & k : cases) {
    Laid l(std::string("<math><mrow>") + k.row + "</mrow></math>");
    const Drawn d = l.of("#t");
    EXPECT_EQ(d.glyph, k.glyph) << k.row;
    if (k.width >= 0) {
      EXPECT_NEAR(d.width, k.width, 0.07) << k.row;
    }
    EXPECT_NEAR(d.ascent, k.ascent, 0.07) << k.row;
    EXPECT_NEAR(d.descent, k.descent, 0.07) << k.row;
  }
}

// What holds a stretched operator is as narrow as that, and what it draws as wide as itself is too.
TEST(MathOperators, AFractionIsAsWideAsWhatIsDrawnInIt) {
  Laid l("<math><mfrac id=f><mrow><mo id=a>(</mo><mn id=x>X</mn></mrow><mn>X</mn></mfrac>"
         "<msqrt id=r><mo id=b>(</mo><mn id=y>X</mn></msqrt>"
         "<mfrac id=w style='width:400px'><mrow><mo>(</mo><mn>X</mn></mrow><mn>X</mn></mfrac>"
         "<mfrac id=three><mo id=c>(</mo><mn id=z style='font-size:200px'>X</mn><mn>X</mn></mfrac></math>");
  EXPECT_GT(l.of("#a").glyph, 0);
  EXPECT_EQ(l.of("#f").width, l.of("#a").width + l.of("#x").width + 2); // (the user agent sheet pads it)
  EXPECT_EQ(l.of("#f").bar, l.of("#f").width - 2);
  EXPECT_EQ(l.of("#w").bar, 400);
  EXPECT_GT(l.of("#b").glyph, 0);
  EXPECT_EQ(l.of("#r").bar, l.of("#b").width + l.of("#y").width);
  // One is not as narrow as a part of it that is a part of its width.
  Laid p("<math id=m><mfrac id=f style='width:50%'><mn id=x>XX</mn><mn>X</mn></mfrac></math>");
  EXPECT_EQ(p.of("#m").width, p.of("#x").width + 2);
  // One that is laid out as a row stretches as a row.
  EXPECT_GT(l.of("#c").ascent + l.of("#c").descent, 200);
}

TEST(MathOperators, OneThatIsNotAGlyphIsText) {
  for (const char * row : {
           "<mo id=t>((</mo><mn>X</mn>",                         // two characters
           "<mo id=t> ( </mo><mn>X</mn>",                        // three
           "<mo id=t></mo><mn>X</mn>",                           // none
           "<mo id=t stretchy=true>+</mo><mn>X</mn>",            // the font has no form of it
           "<mo id=t stretchy=true>&rarr;</mo><mn>X</mn>",       // stretched along the inline axis only
           "<mo id=t stretchy=false>(</mo><mn>X</mn>",
           "<mi>X</mi><mo id=t form=infix>(</mo><mn>X</mn>",     // an infix one is not in the dictionary
           "<mo id=t style='font-family:Ahem'>(</mo><mn>X</mn>", // a font with neither a MATH table nor the pieces
       }) {
    Laid l(std::string("<math><mrow>") + row + "</mrow></math>");
    EXPECT_EQ(l.of("#t").glyph, -1) << row;
  }
}

TEST(MathOperators, ALargeOperatorIsLargeInDisplayStyle) {
  // At least 180 tall is asked for. The largest form of the sum (glyph 1647) has ink 91.9 above its baseline and 40.6 below: 92 and 41
  // in whole px, so 66.5 on each side of the axis.
  Laid l("<math display=block><mo id=e1>&sum;</mo><mo id=e2 largeop=false>&sum;</mo><mstyle style='math-style:compact'><mo id=e3>&sum;</mo></mstyle>"
         "<mo id=e4 symmetric=false>&int;</mo><mo id=e7>&int;</mo><mo id=e5 largeop=true>+</mo></math><math><mo id=e6>&sum;</mo></math>");
  const Drawn d = l.of("#e1");
  EXPECT_EQ(d.glyph, 1647);
  EXPECT_NEAR(d.ascent, 66.5 + 25.8, 0.04);
  EXPECT_NEAR(d.descent, 66.5 - 25.8, 0.04);
  for (const char * id : {"#e2", "#e3", "#e5", "#e6"}) {
    EXPECT_EQ(l.of(id).glyph, -1) << id;
  }
  const Drawn own = l.of("#e4"), centered = l.of("#e7");
  EXPECT_EQ(own.glyph, 1699);
  EXPECT_NEAR((centered.ascent - centered.descent) / 2, 25.8, 0.04);
  EXPECT_NEAR(own.ascent + own.descent, centered.ascent + centered.descent, 0.04);
  EXPECT_GT(std::abs(own.ascent - centered.ascent), 0.1) << "it stands where its glyph does";
}

// "0.16666666666666666em" of 16px is 170.67 units, and the same length in the dictionary is no wider than in the attribute.
TEST(MathOperators, ASpaceOfTheDictionaryIsTheLengthThatItIs) {
  Laid l("<math><mrow id=a><mn>X</mn><mo form=prefix>&#x2202;</mo><mn>X</mn></mrow></math>"
         "<math><mrow id=b><mn>X</mn><mo form=prefix lspace='0.16666666666666666em' rspace=0>&#x2202;</mo><mn>X</mn></mrow></math>",
      "math { font-size: 16px }");
  EXPECT_EQ(l.of("#a").width, l.of("#b").width);
}

// A length the tree cannot compute refuses the operator by what the tree names, and lays the rest out.
TEST(MathOperators, ALengthTheTreeCannotComputeRefusesTheOperator) {
  for (const char * name : {"lspace", "rspace", "minsize", "maxsize"}) {
    Page p("<math id=m><mo id=t>(</mo><mn id=n>X</mn></math>", kSheet, false, true);
    static const char * asked;
    static const GLAY_StyledTree * real;
    asked = name;
    real = p.t();
    GLAY_StyledTree tree = *real;
    tree.math_length = [](void * user, GLAY_Node element, const char * which, const GMARK_CSS_Computed_Style * style, const GLAY_Unit * basis,
                           GLAY_LengthKind * kind, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
      if (std::strcmp(which, asked) != 0) {
        return real->math_length(user, element, which, style, basis, kind, out, clamped, error);
      }
      error->field = "a length of the test";
      return GLAY_ERR_UNSUPPORTED;
    };
    Refused refused;
    GLAY_ContextOptions o = glay_context_options_default();
    GLAY_Context * c = nullptr;
    o.fonts = fonts();
    o.tree = &tree;
    o.registry = registry();
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &refused;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    const GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK) << name;
    EXPECT_EQ(refused.features, std::vector<std::string>{"a length of the test (-)"}) << name;
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// More sizes than forms are kept for, there and back.
TEST(MathOperators, WhatIsKeptOfAFontIsThatSizes) {
  std::string body;
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < 400; i++) {
      body += "<math style='font-size:" + std::to_string(20 + i) + "px'><mo id=t" + std::to_string(pass * 400 + i) + ">(</mo></math> ";
    }
  }
  Laid l(body);
  for (int i = 0; i < 800; i += 7) {
    EXPECT_NEAR(l.of(("#t" + std::to_string(i)).c_str()).width, .357 * (20 + i % 400), 0.04) << i;
  }
}

namespace {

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

// What an operator was stretched to is part of what its layout is kept under: beside a sibling that has grown it is laid out
// again, and beside one of the same size it is not (the text of the sibling never is).
TEST(MathOperators, AKeptOperatorIsTheOneOfItsSiblings) {
  Page p("<math><mrow><mo id=t>(</mo><mrow id=n><mn>X</mn></mrow></mrow></math>", kSheet, false, true);
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
  const std::vector<int64_t> small = flatten(p, cx.c);
  for (const char * style : {"border-top:90px solid", "padding-top:3px;border-top:87px solid", ""}) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#n"), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
    p.sync();
    const GLAY_Change change = {p.el("#n"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    const uint64_t before = glay_context_stats(cx.c).cache_hits;
    const std::vector<int64_t> got = flatten(p, cx.c);
    EXPECT_EQ(glay_context_stats(cx.c).cache_hits - before, *style == 'b' ? 1u : 2u) << style;
    Context fresh(p, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    EXPECT_EQ(got, flatten(p, fresh.c)) << style;
    EXPECT_EQ(got == small, !*style) << style;
  }
}

// One edit after another, of attributes, text, styles and children, against a context made from the page as it is.
TEST(MathOperators, AnEditedOperatorIsLaidOutAsFromScratch) {
  const char * const body = "<div id=e0>XX <math id=e1><mrow id=e2><mo id=e3>(</mo><mrow id=e4><mi id=e5>X</mi><mo id=e6>+</mo><mn id=e7>X</mn></mrow>"
                            "<mrow id=e8><mo id=e9>)</mo></mrow></mrow><mo id=e10>&sum;</mo><mn id=e11>X</mn></math></div>";
  const char * const ops[] = {"#e3", "#e6", "#e9", "#e10"};
  const char * const names[] = {"form", "stretchy", "symmetric", "largeop", "lspace", "rspace", "minsize", "maxsize"};
  const char * const values[] = {"prefix", "infix", "postfix", "true", "false", "3px", "2em", "150%", "-10px", "0", "zz", nullptr};
  const char * const styles[] = {"", "font-size:33px", "font-size:200px", "padding:3px", "border:2px solid", "margin:-3px 4px", "border-top:80px solid", "display:none",
      "display:block", "position:absolute", "width:70px", "min-width:90px", "max-width:9px", "direction:rtl", "math-style:normal", "contain:layout",
      "height:9px", "overflow:scroll", "font-family:Ahem", "writing-mode:vertical-rl"};
  const char * const texts[] = {"(", ")", "|", "+", "\xE2\x88\x91", "\xE2\x88\xAB", "((", "", "\xE2\x86\x92"};
  std::mt19937 rng(20261222);
  size_t hits = 0, compared = 0;
  for (int seq = 0; seq < 25; seq++) {
    Page live(body, kSheet, false, true), shadow(body, kSheet, false, true);
    Context cx(live, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
    flatten(live, cx.c);
    for (int step = 0; step < 16; step++) {
      GLAY_Change change{};
      std::string said;
      const unsigned what = rng() % 8;
      const char * const op = ops[rng() % 4];
      if (what < 3) {
        const char * const name = names[rng() % 8];
        const char * const value = values[rng() % 12];
        for (Page * p : {&live, &shadow}) {
          if (value) {
            ASSERT_EQ(gmark_tree_element_set_attribute(p->el(op), nullptr, nullptr, name, value, std::strlen(value)), GMARK_TREE_OK);
          }
          else {
            gmark_tree_element_remove_attribute(p->el(op), nullptr, name);
          }
          p->sync();
        }
        change = {live.el(op), GLAY_CHANGE_CHILDREN};
        said = std::string(op) + " " + name + "=" + (value ? value : "(none)");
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
        // A child moves, and every place and form with it.
        const std::string sel = "#e" + std::to_string(std::vector<int>{3, 5, 6, 7, 8, 9}[rng() % 6]);
        const char * const to = std::vector<const char *>{"#e1", "#e2", "#e4"}[rng() % 3];
        for (Page * p : {&live, &shadow}) {
          ASSERT_EQ(gmark_tree_append_child(p->el(to), p->el(sel.c_str())), GMARK_TREE_OK);
          p->sync();
        }
        change = {live.el("#e1"), GLAY_CHANGE_CHILDREN};
        said = sel + " into " + to;
      }
      else {
        const std::string sel = "#e" + std::to_string(rng() % 12);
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
  EXPECT_EQ(compared, 400u);
  EXPECT_GT(hits, 10u);
}

// Every box is laid out at most twice, an operator for two sizes, however deep it is and however many there are: twice the
// formula is twice the layouts and twice the work, but for
// what the text of each fence asks the elements around it: its language.
TEST(MathOperators, AnOperatorIsStretchedTwiceAtMost) {
  enum { FENCES, CHAIN, FENCED_CHAINS, LONG };
  for (int shape : {FENCES, CHAIN, FENCED_CHAINS, LONG}) {
    Work took[2];
    for (int i = 0; i < 2; i++) {
      const int n = (i ? 2 : 1) * (shape == FENCED_CHAINS ? 100 : shape == LONG ? 1000 : 400);
      uint64_t boxes = 0;
      Page p("", kSheet, false, true);
      GMARK_Tree_Node * at = append(p, p.el("body"), "math");
      if (shape == LONG) {
        at = append(p, at, "mrow");
      }
      for (int k = 0; k < n; k++) {
        if (shape == LONG) {
          append(p, at, "mo", "|"); // the first and the last stretch
          boxes += 1;
          continue;
        }
        GMARK_Tree_Node * row = append(p, at, "mrow");
        boxes += 1;
        if (shape == FENCES) {
          append(p, row, "mo", "(");
          at = append(p, row, "mrow");
          append(p, row, "mo", ")");
          boxes += 3;
        }
        else if (shape == FENCED_CHAINS) {
          // An operator in ten rows, beside the rest.
          GMARK_Tree_Node * in = row;
          for (int j = 0; j < 10; j++) {
            in = append(p, in, "mrow");
          }
          append(p, in, "mo", "(");
          at = append(p, row, "mrow");
          boxes += 12;
        }
        else {
          at = row;
        }
      }
      if (shape == CHAIN) {
        append(p, at, "mo", "(");
      }
      if (shape != CHAIN) { // (alone, it is laid out before it is stretched, and once more)
        append(p, at, "mi", "X");
      }
      p.sync();
      Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, fonts());
      took[i] = glay_test_work(cx, viewport(800, 600));
      EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
      EXPECT_LE(took[i].layouts, 2 * boxes + 10) << shape << " of " << n;
      EXPECT_LE(took[i].measures, 2 * boxes + 10) << shape << " of " << n;
    }
    glay_test_expect_linear(took[0], took[1], 2, "shape " + std::to_string(shape));
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
