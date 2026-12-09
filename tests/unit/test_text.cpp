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

// The text properties (design.md §12, "The text properties"): what layout passes to layout-inline from markup's computed
// values (src/flow/text.c), the content language (the tree's `lang` callback), hyphenation patterns per language,
// `inline-sizing`, `text-fit`, and every value refused by name with the step that owns it. Text is set in Ahem (every
// glyph a 1em square, ascent 0.8em, descent 0.2em) where a length is worked by hand, and in the pinned Lato (2000 units
// per em, so at 31.25px a unit is 1/64 px) where a font's own tables decide.

#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <strings.h>
#include <vector>

namespace {

// ---- fonts: the pinned files by family ----

struct Face {
  GFNT_Blob * blob = nullptr;
  GFNT_Face * face = nullptr;
  ~Face() {
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
};

const GFNT_Face * pinned(const char * file) {
  static std::map<std::string, Face> faces;
  Face & f = faces[file];
  if (!f.face) {
    std::string path = std::string("third_party/fonts/") + file;
    if (gfnt_blob_create_file(path.c_str(), nullptr, nullptr, &f.blob, nullptr) != GFNT_OK ||
        gfnt_face_load(f.blob, 0, nullptr, nullptr, &f.face, nullptr) != GFNT_OK) {
      ADD_FAILURE() << "The test font " << path << " cannot be loaded: run tools/fonts/fetch.sh";
      f.face = nullptr;
    }
  }
  return f.face;
}

// A query is answered with the pinned families it names, in its order (Ahem and Lato).
GLAY_Result match_named(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * lists[4][2];
  const GFNT_Face * found[2];
  size_t n = 0;
  out->variations = nullptr;
  out->count = 0;
  out->faces = nullptr;
  for (size_t i = 0; i < query->family_count && n < 2; i++) {
    const GFNT_Face * f = strcasecmp(query->families[i], "Ahem") == 0   ? pinned("Ahem.ttf")
                          : strcasecmp(query->families[i], "Lato") == 0 ? pinned("Lato-Medium.ttf")
                                                                        : nullptr;
    if (f && (n == 0 || found[0] != f)) {
      found[n++] = f;
    }
  }
  if (!n) {
    return GLAY_OK;
  }
  for (auto & l : lists) {
    if (!l[0] || (l[0] == found[0] && l[1] == (n > 1 ? found[1] : nullptr))) {
      l[0] = found[0];
      l[1] = n > 1 ? found[1] : nullptr;
      out->faces = l;
      out->count = n;
      return GLAY_OK;
    }
  }
  ADD_FAILURE() << "more font lists than the test keeps";
  return GLAY_OK;
}

const GLAY_Fonts * named_fonts() {
  static GLAY_Fonts t;
  t.size = sizeof t;
  t.match = &match_named;
  return &t;
}

// ---- a context with the text options, and what it laid out ----

struct TextContext {
  GLAY_Context * c = nullptr;
  Refused refused;
  TextContext(const Page & p, const std::vector<GLAY_HyphenationPatterns> & hyph = {}, bool strict = false) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = named_fonts();
    o.tree = p.t();
    o.registry = registry();
    o.strict = strict;
    o.hyphenation = hyph.empty() ? nullptr : hyph.data();
    o.hyphenation_count = hyph.size();
    if (!strict) {
      o.refused = &Refused::fn;
      o.refused_user = &refused;
    }
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  }
  TextContext(const TextContext &) = delete;
  TextContext & operator=(const TextContext &) = delete;
  ~TextContext() {
    glay_context_destroy(c);
  }
  bool refused_with(const std::string & feature_and_step) const {
    for (const std::string & f : refused.features) {
      if (f == feature_and_step) {
        return true;
      }
    }
    return false;
  }
  std::string all() const {
    std::string s;
    for (const std::string & f : refused.features) {
      s += "[" + f + "] ";
    }
    return s;
  }
};

// Each node's border boxes (an inline box has one a line), by node, from the result's fragments.
struct Laid {
  std::map<const void *, std::vector<Rect>> rects;
  GLAY_LayoutResult * result = nullptr;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  Rect at(const void * n) const {
    auto it = rects.find(n);
    if (it == rects.end() || it->second.empty()) {
      return Rect{0, 0, 0, 0};
    }
    // In 64 bits: a saturated box sits at the largest length, and its end is past what an int32_t holds.
    int64_t x0 = INT64_MAX, y0 = INT64_MAX, x1 = INT64_MIN, y1 = INT64_MIN;
    for (const Rect & r : it->second) {
      x0 = std::min<int64_t>(x0, r.x);
      y0 = std::min<int64_t>(y0, r.y);
      x1 = std::max<int64_t>(x1, (int64_t)r.x + r.w);
      y1 = std::max<int64_t>(y1, (int64_t)r.y + r.h);
    }
    return Rect{(int32_t)x0, (int32_t)y0, (int32_t)std::min<int64_t>(x1 - x0, INT32_MAX),
        (int32_t)std::min<int64_t>(y1 - y0, INT32_MAX)};
  }
};

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, Laid & out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  GLAY_LogicalSize own = glay_fragment_size(f);
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalRect lr{};
    lr.offset = glay_fragment_child_offset(f, i);
    lr.size = glay_fragment_size_in(k, flow);
    GLAY_PhysicalRect pr{};
    bool c = false;
    EXPECT_EQ(glay_logical_to_physical(flow, own.inline_size, own.block_size, &lr, &pr, &c), GLAY_OK);
    Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out.rects[glay_box_node(b)].push_back(r);
    }
    collect(k, r.x, r.y, out);
  }
}

void lay(TextContext & cx, Laid & out) {
  GLAY_Error e{};
  GLAY_Environment env = viewport();
  ASSERT_EQ(glay_context_layout(cx.c, &env, &out.result, &e), GLAY_OK) << (e.message ? e.message : "");
  collect(glay_layout_result_fragment(out.result), 0, 0, out);
}

const char * const kAhem = "body{font:20px/1 Ahem}";
const char * const kLato = "body{font:31.25px/40px Lato} .m{width:max-content}";

// Liang's patterns for the tests: a break between c and d, nowhere else.
GLAY_HyphenationPatterns patterns(const char * language) {
  static const char text[] = "c1d";
  GLAY_HyphenationPatterns h{};
  h.language = language;
  h.patterns = text;
  h.patterns_length = sizeof text - 1;
  return h;
}

} // namespace

// ---- hyphenation and the content language (CSS Text 4, #hyphenation; HTML's lang attribute) ----

// `hyphens: auto` breaks a word where the language's patterns allow; the entry is chosen by the content language, the
// longest prefix ending at a subtag.
TEST(Hyphens, AutoUsesTheLanguagesPatterns) {
  Page p("<div id=a lang=en-US>abcdef</div><div id=b lang=en-US style='hyphens:manual'>abcdef</div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  // "abc-" fits in 80px (four 20px glyphs) and "def" goes on: two lines. Under manual the word is not broken.
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 80, 40));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 40, 80, 20));
}

// No entry serves the language: refused by name, step `-` (the caller's data decides it), and laid out as manual.
TEST(Hyphens, ALanguageWithNoPatternsIsRefused) {
  Page p("<div id=a lang=fr>abcdef</div>", std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused_with("hyphens: auto in a language no hyphenation patterns were given for (-)")) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 80, 20));
}

// The paragraph is hyphenated with its block container's language: an inline box in another, served by other patterns,
// is refused (layout-inline takes one hyphenator a paragraph).
TEST(Hyphens, AnInlineBoxInAnotherLanguageIsRefused) {
  Page p("<div lang=en>abcdef <span lang=de>abcdef</span></div>", std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en"), patterns("de")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused_with("hyphens: auto in text whose language is not its block container's (1b)")) << cx.all();
}

// The language sets the case mapping: Turkish lowercases I to the dotless ı (488 units in Lato) and English to i (487).
TEST(Language, TextTransformUsesTheLanguagesCaseMapping) {
  Page p("<div class=m id=a lang=tr style='text-transform:lowercase'>IIII</div>"
         "<div class=m id=b lang=en style='text-transform:lowercase'>IIII</div>",
      kLato);
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#a")).w, 4 * 488);
  EXPECT_EQ(l.at(p.el("#b")).w, 4 * 487);
}

// ---- font features (CSS Fonts 4, #font-kerning-prop, #font-variant-ligatures-prop) ----

// Kerning is on by default and off under `font-kerning: none` and `font-feature-settings: "kern" 0`, which is applied
// last; an inline box's setting is its own text's.
TEST(Features, KerningAndItsOverrides) {
  Page p("<div class=m id=a>AVAV</div><div class=m id=b style='font-kerning:none'>AVAV</div>"
         "<div class=m id=c style='font-feature-settings:\"kern\" 0'>AVAV</div>"
         "<div class=m id=d style='font-kerning:none;font-feature-settings:\"kern\" 1'>AVAV</div>"
         "<div class=m id=e>AV<span style='font-kerning:none'>AV</span></div>",
      kLato);
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  int32_t kerned = l.at(p.el("#a")).w, plain = l.at(p.el("#b")).w;
  EXPECT_LT(kerned, plain);
  EXPECT_EQ(l.at(p.el("#c")).w, plain);
  EXPECT_EQ(l.at(p.el("#d")).w, kerned);
  EXPECT_GT(l.at(p.el("#e")).w, kerned);
  EXPECT_LT(l.at(p.el("#e")).w, plain);
}

// Letter-spacing other than zero turns the optional ligatures off (CSS Text 4, #letter-spacing-property), so "fi" is two
// glyphs each spaced; `font-variant-ligatures: none` turns them off without the spacing.
TEST(Features, LetterSpacingTurnsLigaturesOff) {
  Page p("<div class=m id=a>fi</div><div class=m id=b style='font-variant-ligatures:none'>fi</div>"
         "<div class=m id=c style='letter-spacing:1px'>fi</div>",
      kLato);
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_NE(l.at(p.el("#a")).w, l.at(p.el("#b")).w);
  EXPECT_EQ(l.at(p.el("#c")).w, l.at(p.el("#b")).w + 2 * 64);
}

// ---- tab-size (CSS Text 4, #tab-size-property) ----

// A number is that many space advances (Ahem's space is 1em, 20px); a length is itself.
TEST(TabSize, NumberAndLength) {
  Page p("<div id=a>a\tb<span id=s>b</span></div><div id=b style='tab-size:2'>a\tb<span id=t>b</span></div>"
         "<div id=c style='tab-size:50px'>a\tb<span id=u>b</span></div>",
      std::string(kAhem) + "div{white-space:pre}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#s")).x, px(180)); // stops every 160px: the tab ends at 160, b, then s
  EXPECT_EQ(l.at(p.el("#t")).x, px(60));  // every 40px
  EXPECT_EQ(l.at(p.el("#u")).x, px(70));  // every 50px
}

// ---- inline-sizing (CSS Inline 3, #inline-sizing) ----

// `stretch` makes an inline box's margin box fill its line box in the block axis; the line box is not changed.
TEST(InlineSizing, StretchFillsTheLineBox) {
  Page p("<div id=a><span id=s>X</span></div><div id=b><span id=t style='inline-sizing:stretch'>X</span></div>"
         "<div id=c><span id=u style='inline-sizing:stretch;margin-top:5px;padding-bottom:3px'>X</span></div>",
      std::string(kAhem) + "div{line-height:40px}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 10, 20, 20)); // its content area, centered in the 40px line
  EXPECT_EQ(l.at(p.el("#t")), R(0, 40, 20, 40));
  EXPECT_EQ(l.at(p.el("#u")), R(0, 85, 20, 35)); // its border box: the line less the 5px top margin
  EXPECT_EQ(l.at(p.el("#c")).h, px(40));
}

// ---- text-fit (CSS Text 5, #text-fit-property) ----

// Each line is laid again at its factor: "XX X" (80px) in 160px grows by 2, its text and its inline boxes with it;
// shrink brings 200px of text into 100px; consistent takes the smallest factor of the lines (a full line's 1); a limit
// clamps the factor.
TEST(TextFit, LinesAreLaidAgainAtTheirFactor) {
  Page p("<div id=a style='text-fit:grow per-line-all'>XX <span id=s>X</span></div>"
         "<div id=b style='width:100px;text-fit:shrink'><span id=t>XXXXXXXXXX</span></div>"
         "<div id=c style='text-fit:grow'>XXXXXXXX <span id=u>XXXX</span></div>"
         "<div id=d style='text-fit:grow per-line-all 150%'>XX <span id=v>X</span></div>"
         "<div id=e style='text-fit:grow per-line'>XXXXXX XX <span id=w>X</span></div>",
      "body{font:20px Ahem} div{width:160px}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#s")), R(120, 0, 40, 40));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 160, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 40, 100, 10));
  EXPECT_EQ(l.at(p.el("#u")), R(0, 70, 80, 20)); // the first line fills its room: 1 for both
  EXPECT_EQ(l.at(p.el("#v")), R(90, 90, 30, 30));
  // per-line leaves the last line: "XXXXXX" (120px) grows to 160px, its line 20px * 4/3 = 1706.67/64 px, which
  // layout-inline's grid takes up to 1707/64; "XX X" stays.
  EXPECT_EQ(l.at(p.el("#e")).h, 1707 + px(20));
  EXPECT_EQ(l.at(p.el("#w")), (Rect{px(60), px(120) + 1707, px(20), px(20)}));
}

// Justification comes after the fit: the factor is measured on the lines laid without it.
TEST(TextFit, JustifyIsAppliedAfter) {
  Page p("<div id=a style='text-fit:grow per-line-all;text-align:justify'>XX <span id=s>XX</span> XXXXXXXXX</div>",
      "body{font:20px Ahem} div{width:200px}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // "XX XX" (100px, the line before the break) grows by 2: the second XX at 120px.
  EXPECT_EQ(l.at(p.el("#s")), R(120, 0, 80, 40));
}

// A block with a ::first-line is refused text-fit (its first line is a paragraph of its own).
TEST(TextFit, AFirstLineIsRefused) {
  Page p("<div id=a>XX X</div>", std::string(kAhem) + "#a{width:160px;text-fit:grow} #a::first-line{color:red}");
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused_with("text-fit in a block with a ::first-line (3.9d1)")) << cx.all();
}

// ---- refused by name ----

// Every value layout does not build is refused with the step that owns it (design.md §12).
TEST(Refusals, TextValuesAreRefusedByName) {
  struct Case {
    const char * body;
    const char * style;
    const char * refusal;
  } cases[] = {
      {"<div>X</div>", "div{font-variant-emoji:emoji}", "font-variant-emoji (1b)"},
      {"<div>X</div>", "div{font-variant-alternates:stylistic(foo)}",
          "font-variant-alternates: a value named by @font-feature-values (3.9d1)"},
      {"<div>X</div>", "div{text-transform:math-auto}", "text-transform: math-auto (1b)"},
      {"<div>X</div>", "div{hyphenate-character:'='}", "hyphenate-character: a string (1b)"},
      {"<div>X</div>", "div{text-autospace:punctuation}",
          "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)"},
      {"<div>X</div>", "div{white-space-trim:discard-before}", "white-space-trim (1b)"},
      {"<div>X</div>", "div{word-space-transform:ideographic-space}", "word-space-transform (1b)"},
      {"<div><span style='wrap-before:avoid'>X</span></div>", "", "wrap-before and wrap-after other than auto (1b)"},
      {"<div><span style='wrap-inside:avoid'>X</span></div>", "", "wrap-inside: avoid (1b)"},
      {"<div>X</div>", "div{line-padding:2px}", "line-padding (1b)"},
      {"<div>X</div>", "div{line-fit-edge:text}", "line-fit-edge (1b)"},
      {"<div>X</div>", "div{text-justify:ruby}", "text-justify: ruby or no-compress (1b)"},
      {"<div>X</div>", "div{word-break:manual}", "word-break: manual (1b)"},
      {"<div>X</div>", "div{hyphenate-limit-lines:2}", "hyphenate-limit-lines (1b)"},
      {"<div>X</div>", "div{hyphenate-limit-last:always}", "hyphenate-limit-last (1b)"},
      {"<div>X</div>", "div{hyphenate-limit-zone:4px}", "hyphenate-limit-zone (1b)"},
      {"<div>X</div>", "div{text-group-align:start}", "text-group-align (1b)"},
      {"<div>X <span style='word-break:break-all'>X</span></div>", "",
          "word-break: an inline box's other than its block container's (1b)"},
      {"<div>X <span style='text-justify:inter-character'>X</span></div>", "",
          "text-justify: an inline box's other than its block container's (1b)"},
      {"<div>X</div>", "div::first-line{text-transform:uppercase}", "::first-line: text-transform other than its element's (3.9d1)"},
  };
  for (const Case & k : cases) {
    Page p(k.body, std::string(kAhem) + k.style);
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused_with(k.refusal)) << k.body << " " << k.style << ": " << cx.all();
  }
}

// Emphasis marks, 10px over 20px Ahem text, take room as ruby does (CSS Ruby 1, 3.6): they stand in their own line's
// half-leading and the previous line's, and the line grows only past twice its half-leading, by an amount the
// specification gives and on a side it does not name. Within that (none, and 5px to 15px of half-leading) the marks
// are laid out, in a paragraph with inline boxes too; past it (4.5px, 2px) and under a line-height below the content area
// the half-leading is named.
TEST(Refusals, EmphasisMarksAreRefusedWhereTheHalfLeadingDecides) {
  const std::string leading = "text-emphasis-style: marks taller than twice the text's half-leading where it has some (CSS "
                              "Ruby 1, 3.6 adds leading for the rest without naming the side; layout-inline adds it on the "
                              "marks' side) (1b)";
  const struct {
    const char * line_height;
    bool differs;
  } cases[] = {{"20px", false}, {"40px", false}, {"50px", false}, {"39px", false}, {"30px", false}, {"29px", true}, {"24px", true}, {"10px", true}};
  for (const auto & k : cases) {
    Page p("<div>X</div>", std::string(kAhem) + "div{text-emphasis-style:dot;line-height:" + k.line_height + "}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(cx.refused.features, k.differs ? std::vector<std::string>{leading} : std::vector<std::string>{})
        << k.line_height;
  }
  // A paragraph with inline boxes and marks: the line grows by the 10px marks over the span with no half-leading, the
  // boxes keep their edges, and the marks under the second span stand in its own 10px half-leading.
  Page p("<div id=a><span id=s style='text-emphasis:dot'>XX</span><span id=t style='padding:0 5px'>Y</span></div>"
         "<div id=b style='line-height:40px'>X<span id=u style='text-emphasis:dot;text-emphasis-position:under;"
         "padding:0 3px'>XX</span></div>",
      kAhem);
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 30));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(40, 10, 30, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 30, 1280, 40));
  EXPECT_EQ(l.at(p.el("#u")), R(20, 40, 46, 20));
  // A 5px half-leading: the 10px marks stand in it and the previous line's, and the 30px line does not grow (CSS Ruby 1,
  // 3.6).
  Page q("<div id=c style='line-height:30px;text-emphasis-style:dot'>X</div><div id=d>X</div>", kAhem);
  TextContext cq(q);
  Laid m;
  ASSERT_NO_FATAL_FAILURE(lay(cq, m));
  EXPECT_TRUE(cq.refused.features.empty()) << cq.all();
  EXPECT_EQ(m.at(q.el("#c")), R(0, 0, 1280, 30));
  EXPECT_EQ(m.at(q.el("#d")), R(0, 30, 1280, 20));
}

// The values layout builds are not refused, and a value an inline box shares with its container is not either.
TEST(Refusals, BuiltValuesAreNotRefused) {
  const char * styles[] = {
      "div{font-variant-alternates:historical-forms}",
      "div{text-emphasis-style:none;text-emphasis-skip:spaces}",
      "div{word-break:keep-all}",
      "div{text-transform:uppercase full-width full-size-kana}",
      "div{hyphenate-limit-zone:0}",
      "div{text-justify:inter-character}",
      "div{word-break:break-all} span{word-break:break-all}",
      "div{text-combine-upright:all}",
      "div{font-optical-sizing:none;font-variation-settings:'wght' 500;font-size-adjust:0.5}",
      "div{text-wrap-style:balance;line-break:anywhere;overflow-wrap:anywhere;text-spacing-trim:trim-both}",
  };
  for (const char * s : styles) {
    Page p("<div>X <span>X</span></div>", std::string(kAhem) + s);
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << s << ": " << cx.all();
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
