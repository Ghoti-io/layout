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

extern "C" {
#include "../../src/flow/inline_internal.h"
#include "../../src/flow/text_internal.h"
}

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <strings.h>
#include <utility>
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

// A query is answered with the pinned families it names, in its order (Ahem and Lato, and the generic monospace as Ahem).
GLAY_Result match_named(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * lists[4][2];
  const GFNT_Face * found[2];
  size_t n = 0;
  out->variations = nullptr;
  out->count = 0;
  out->faces = nullptr;
  for (size_t i = 0; i < query->family_count && n < 2; i++) {
    const GFNT_Face * f = strcasecmp(query->families[i], "Ahem") == 0 || strcasecmp(query->families[i], "monospace") == 0
                              ? pinned("Ahem.ttf")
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
  TextContext(const Page & p, const std::vector<GLAY_HyphenationPatterns> & hyph = {}, bool strict = false,
      const GLAY_Fonts * fonts = nullptr) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = fonts ? fonts : named_fonts();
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

// Liang's patterns for the tests: a break between c and d, nowhere else; or (`other`) between b and c.
GLAY_HyphenationPatterns patterns(const char * language, bool other = false) {
  static const char text[] = "c1d";
  static const char text_other[] = "b1c";
  GLAY_HyphenationPatterns h{};
  h.language = language;
  h.patterns = other ? text_other : text;
  h.patterns_length = (other ? sizeof text_other : sizeof text) - 1;
  return h;
}

const char * const kZoneRefusal = "hyphenate-limit-zone: a calculation other than a length plus a percentage, neither negative "
                                  "(layout-inline takes a length and a fraction of each line's width) (1b)";

// The style of node `n` as a span is given it (glay__text_span()), with the store that keeps what it points at.
struct SpanOf {
  GLAY_TextStore store{};
  GLAYINLINE_TextStyle ts{};
  GMARK_CSS_Computed_Style * style = nullptr;
  SpanOf(Page & p, const void * n) {
    const GLAY_StyledTree * t = p.t();
    uint64_t version = 0;
    GLAY_Error e{};
    GLAY_TextProps props;
    store.a = glay_allocator_default();
    std::memset(&ts, 0, sizeof ts);
    ts.size = 20;
    EXPECT_EQ(t->style(t->user, n, GLAY_PSEUDO_NONE, &style, &version, &e), GLAY_OK);
    EXPECT_EQ(glay__text_props_init(&props, registry(), &e), GLAY_OK);
    GLAY_Lang lang{};
    EXPECT_EQ(glay__text_span(&props, style, nullptr, nullptr, 0, lang, &ts, &store, &e), GLAY_OK);
  }
  SpanOf(const SpanOf &) = delete;
  SpanOf & operator=(const SpanOf &) = delete;
  ~SpanOf() {
    glay__text_store_free(&store);
    gmark_css_computed_free(style);
  }
};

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

// CSS Text 4, #hyphenation: "the content language ... determines the hyphenation dictionary", so each inline box's text
// is broken by its own language's patterns. In 80px (four glyphs) the English "abcdef" breaks between c and d, "abc-" and
// "def"; the German "abcxyz" between b and c ("ab-", "cxyz"), where English patterns have no point and it would stand
// whole, 120px wide, on its own line.
TEST(Hyphens, EachInlineBoxTakesItsLanguagesPatterns) {
  Page p("<div lang=en><span id=e>abcdef</span> <span id=g lang=de>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en"), patterns("de", true)});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#e")).y, 0);
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#g")), R(0, 40, 80, 40));
}

// An inline box in a language no patterns were given for is refused for itself (step `-`) and not hyphenated; the
// block's text around it still is.
TEST(Hyphens, AnInlineBoxInALanguageWithNoPatternsIsNotHyphenated) {
  Page p("<div lang=en><span id=e>abcdef</span> <span id=g lang=fr>abcdef</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused_with("hyphens: auto in a language no hyphenation patterns were given for (-)")) << cx.all();
  EXPECT_EQ(l.at(p.el("#e")).y, 0);
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#g")), R(0, 40, 120, 20));
}

// layout-inline's hyphenator is told a span's language by its OpenType language system: two languages with other patterns
// in one system (here by font-language-override) cannot be told apart, which is refused; the text is laid out with the
// patterns of the first (English's, so the German box's "abcxyz" is not broken).
TEST(Hyphens, TwoLanguagesInOneLanguageSystemAreRefused) {
  Page p("<div lang=en><span id=e>abcdef</span> <span id=g lang=de style='font-language-override:\"ENG\"'>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en"), patterns("de", true)});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused_with("hyphens: auto in text of two languages with other hyphenation patterns that one OpenType "
                              "language system stands for (layout-inline's hyphenator is told a span's language by that "
                              "system alone) (1b)"))
      << cx.all();
  EXPECT_EQ(l.at(p.el("#e")).y, 0);
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#g")), R(0, 40, 120, 20));
  // The same two languages in their own systems: laid out by each one's patterns.
  Page q("<div lang=en><span id=e>abcdef</span> <span id=g lang=de>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cq(q, {patterns("en"), patterns("de", true)});
  Laid m;
  ASSERT_NO_FATAL_FAILURE(lay(cq, m));
  EXPECT_TRUE(cq.refused.features.empty()) << cq.all();
  EXPECT_EQ(m.at(q.el("#g")), R(0, 40, 80, 40));
  // On the first line only, where a ::first-line sets the language system of both: refused as well.
  Page f("<div lang=en>abcdef <span lang=de>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto} div::first-line{font-language-override:\"ENG\"}");
  TextContext cf(f, {patterns("en"), patterns("de", true)});
  Laid o;
  ASSERT_NO_FATAL_FAILURE(lay(cf, o));
  EXPECT_TRUE(cf.refused_with("hyphens: auto in text of two languages with other hyphenation patterns that one OpenType "
                              "language system stands for (layout-inline's hyphenator is told a span's language by that "
                              "system alone) (1b)"))
      << cf.all();
  // Text that holds no word (punctuation and spaces) is asked about by no hyphenator, so its language is no ambiguity.
  Page r("<div lang=en>abcdef<span lang=de style='font-language-override:\"ENG\"'>, </span>abcdef</div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cr(r, {patterns("en"), patterns("de", true)});
  Laid n;
  ASSERT_NO_FATAL_FAILURE(lay(cr, n));
  EXPECT_TRUE(cr.refused.features.empty()) << cr.all();
}

// CSS Text 4, #hyphenate-character: the string a hyphenated line ends with in place of the hyphen, which counts in the
// line's width. The min-content width of "abcdefghijkl" is the wider of the two pieces its hyphenation point leaves:
// "defghijkl", 180px, or "abc" with the string: 200px with seven "=", and with "0123456789", cut to its first 8 characters
// (HyphenateCharacterIsCutAtAClusterWithinEight), 220px (260px uncut).
TEST(Hyphens, HyphenateCharacterEndsTheLine) {
  const struct {
    const char * value;
    int width;
  } cases[] = {{"auto", 180}, {"'=='", 180}, {"'======='", 200}, {"''", 180}, {"'0123456789'", 220}};
  for (const auto & k : cases) {
    Page p("<div id=a lang=en>abcdefghijkl</div>",
        std::string(kAhem) + "div{width:min-content;hyphens:auto;hyphenate-character:" + k.value + "}");
    TextContext cx(p, {patterns("en")});
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.value << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#a")), R(0, 0, k.width, 40)) << k.value;
  }
}

// layout-inline takes at most 8 characters: a longer string is cut to the whole typographic character units that fit
// ("it must not truncate only part of a typographic character unit"), so a cluster that would end past the eighth is
// dropped whole, and a first cluster longer than 8 leaves nothing. `auto` is NULL.
TEST(Hyphens, HyphenateCharacterIsCutAtAClusterWithinEight) {
  const struct {
    const char * value;
    const char * kept; // nullptr: auto
  } cases[] = {
      {"auto", nullptr},
      {"'='", "="},
      {"''", ""},
      {"'01234567'", "01234567"},
      {"'0123456789'", "01234567"},
      // h and U+0301 are one cluster, the eighth and ninth characters.
      {"'abcdefgh\xCC\x81'", "abcdefg"},
      {"'abcdefg\xCC\x81'", "abcdefg\xCC\x81"},
      // e and eight combining acute accents: one cluster of nine.
      {"'e\xCC\x81\xCC\x81\xCC\x81\xCC\x81\xCC\x81\xCC\x81\xCC\x81\xCC\x81'", ""},
  };
  for (const auto & k : cases) {
    Page p("<div id=a>X</div>", std::string("div{hyphenate-character:") + k.value + "}");
    SpanOf s(p, p.el("#a"));
    if (!k.kept) {
      EXPECT_EQ(s.ts.hyphenate_character, nullptr) << k.value;
    } else {
      ASSERT_NE(s.ts.hyphenate_character, nullptr) << k.value;
      EXPECT_STREQ(s.ts.hyphenate_character, k.kept) << k.value;
    }
  }
}

// CSS Text 4, #hyphenate-limit-lines: at most that many successive lines end hyphenated, and a line that could end only
// at a forbidden point overflows. "abcdcdcd" in 80px breaks "abc-", "dc-", "dcd" with no limit; under 1 the second line
// cannot end hyphenated and runs to the word's end ("dcdcd", 100px); under 0 no line may, and the word stands whole.
TEST(Hyphens, LimitLines) {
  const struct {
    const char * style;
    int lines;
  } cases[] = {{"", 3}, {"hyphenate-limit-lines:no-limit", 3}, {"hyphenate-limit-lines:2", 3},
      {"hyphenate-limit-lines:1", 2}, {"hyphenate-limit-lines:0", 1}};
  for (const auto & k : cases) {
    Page p("<div id=a lang=en>abcdcdcd</div>", std::string(kAhem) + "div{width:80px;hyphens:auto;" + k.style + "}");
    TextContext cx(p, {patterns("en")});
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.style << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#a")).h, px(20 * k.lines)) << k.style;
  }
}

// The count goes on across the ::first-line: the first line's paragraph ends "abc-", and the rest, laid out by the
// element's paragraph, is told so (GLAYINLINE_FlowOptions::hyphenated_lines_before), so under a limit of 1 its first line
// does not end hyphenated either.
TEST(Hyphens, LimitLinesCountsAcrossTheFirstLine) {
  Page p("<div id=a lang=en>abcdcdcd</div><div id=b lang=en style='hyphenate-limit-lines:no-limit'>abcdcdcd</div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto;hyphenate-limit-lines:1} div::first-line{font-kerning:none}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#b")).h, px(60));
}

// A justified paragraph under text-fit is laid out again without justification to measure its lines, from where the
// ::first-line's paragraph stopped: told that its line before ended hyphenated, it breaks as the paragraph did ("dcdcd"
// on one line under a limit of 1), and is not found to break differently.
TEST(Hyphens, LimitLinesCountsInTextFitsPlainLayout) {
  Page p("<div id=a lang=en>abcdcdcd</div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto;hyphenate-limit-lines:1;text-align:justify;text-fit:grow per-line}"
                           " div::first-line{font-kerning:none}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
}

// The empty hyphenate-character shows nothing, and a line that ends there still ends at a hyphenation point: the count
// goes on across the ::first-line as it does with a hyphen ("abc", then "dcdcd" overflowing under a limit of 1).
TEST(Hyphens, LimitLinesCountsALineThatShowsNoHyphen) {
  Page p("<div id=a lang=en>abcdcdcd</div><div id=b lang=en style='hyphenate-limit-lines:no-limit'>abcdcdcd</div>",
      std::string(kAhem) +
          "div{width:80px;hyphens:auto;hyphenate-limit-lines:1;hyphenate-character:''} div::first-line{font-kerning:none}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#b")).h, px(60));
}

// hyphenate-limit-zone, -lines and -last apply to block containers (CSS Text 4, 6.4), and a ::first-line takes "any
// typesetting properties that apply to inline elements" (CSS Pseudo 4, 2.4): its values of them do nothing, and are not
// refused. Under the block's limits "abcdcdcd" in 80px breaks "abc-", "dc-", "dcd".
TEST(Hyphens, AFirstLinesLimitsDoNothing) {
  Page p("<div id=a lang=en>abcdcdcd</div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto} div::first-line{hyphenate-limit-lines:0;hyphenate-limit-last:always;"
                           "hyphenate-limit-zone:100%}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")).h, px(60));
}

// CSS Text 4, #hyphenate-limit-last: `always` keeps the last full line (here the first of two) from ending hyphenated, so
// the word stands whole. No column, page or spread break ends a paragraph of layout's yet, so the other values restrict
// nothing.
TEST(Hyphens, LimitLast) {
  const struct {
    const char * value;
    int lines;
  } cases[] = {{"none", 2}, {"always", 1}, {"column", 2}, {"page", 2}, {"spread", 2}};
  for (const auto & k : cases) {
    Page p("<div id=a lang=en>abcdef</div>",
        std::string(kAhem) + "div{width:80px;hyphens:auto;hyphenate-limit-last:" + k.value + "}");
    TextContext cx(p, {patterns("en")});
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.value << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#a")).h, px(20 * k.lines)) << k.value;
  }
}

// CSS Text 4, #hyphenate-limit-zone: a line ends hyphenated only where its last other break would leave more room
// unfilled than the zone, a length or a percentage of the line box's width. In 120px "a abc-" fits; its other break, after
// "a ", leaves at least 80px. A zone of 60px (50%) is less, and the line is hyphenated: "abcdef" is on both lines. One of
// 100px, 90% (108px), or calc(40px + 50%) is not, and "abcdef" goes whole to the second line. A refused zone is laid out
// as 0.
TEST(Hyphens, LimitZone) {
  const struct {
    const char * value;
    bool hyphenated;
    bool refused;
    int zoom;
  } cases[] = {{"0", true, false, 1}, {"60px", true, false, 1}, {"50%", true, false, 1}, {"100px", false, false, 1},
      {"90%", false, false, 1}, {"calc(40px + 50%)", false, false, 1}, {"calc(10px + 25%)", true, false, 1},
      {"calc(10px + 50%)", true, false, 1},
      {"min(100px, 90%)", true, true, 1},
      // Zoomed as every length is (CSS Viewport 1): at zoom 2 the text, the width and a 100px zone all double, so the
      // line is not hyphenated, where an unzoomed 100px zone would be less than the room left.
      {"100px", false, false, 2}, {"calc(20px + 10%)", true, false, 2}};
  for (const auto & k : cases) {
    Page p("<div lang=en><span>a</span> <span id=w>abcdef</span></div>",
        std::string(kAhem) + "div{width:120px;hyphens:auto;zoom:" + std::to_string(k.zoom) + ";hyphenate-limit-zone:" + k.value + "}");
    TextContext cx(p, {patterns("en")});
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    if (k.refused) {
      EXPECT_EQ(cx.refused.features, std::vector<std::string>{kZoneRefusal}) << k.value;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.value << ": " << cx.all();
    }
    EXPECT_EQ(l.at(p.el("#w")).y, k.hyphenated ? 0 : px(20 * k.zoom)) << k.value;
    EXPECT_EQ(l.at(p.el("#w")).h, px((k.hyphenated ? 40 : 20) * k.zoom)) << k.value;
  }
}

// ---- font-variant-emoji, text-transform: math-auto, text-emphasis-skip, text-justify (CSS Fonts 4, CSS Text 4, MathML
// Core, CSS Text Decoration 4) ----

// CSS Fonts 4, #font-variant-emoji-prop: each value is layout-inline's, which presents the emoji presentation
// participating characters by it; laid out without a fallback provider, it is not refused. The choice it makes is not
// tested by geometry: no pinned test font has color glyph tables or a format 14 cmap, so no face prefers either
// presentation.
TEST(TextProperties, FontVariantEmojiReachesTheSpan) {
  const struct {
    const char * value;
    GLAYINLINE_FontVariantEmoji want;
  } cases[] = {{"normal", GLAYINLINE_FONT_VARIANT_EMOJI_NORMAL}, {"text", GLAYINLINE_FONT_VARIANT_EMOJI_TEXT},
      {"emoji", GLAYINLINE_FONT_VARIANT_EMOJI_EMOJI}, {"unicode", GLAYINLINE_FONT_VARIANT_EMOJI_UNICODE}};
  for (const auto & k : cases) {
    Page p("<div id=a>X</div>", std::string("div{font-variant-emoji:") + k.value + "}");
    SpanOf s(p, p.el("#a"));
    EXPECT_EQ(s.ts.font_variant_emoji, k.want) << k.value;
  }
  Page p("<div>X\xE2\x98\xBA</div>", std::string(kAhem) + "div{font-variant-emoji:emoji}");
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
}

// The fallback provider is asked for a face by character alone (GFNT_FontProvider::font_for has no presentation), so
// with one a value other than normal is refused; normal is not.
TEST(TextProperties, FontVariantEmojiIsRefusedWithAFallbackProvider) {
  static GLAY_Fonts with_provider;
  with_provider = *named_fonts();
  with_provider.provider.font_for = [](void *, uint32_t, GFNT_Tag, GFNT_Tag, const GFNT_Face *) -> const GFNT_Face * {
    return nullptr;
  };
  const std::string refusal = "font-variant-emoji other than normal with a fallback font provider (it is asked for a face "
                              "by character, with no presentation to choose by) (1b)";
  for (const char * v : {"text", "emoji", "unicode", "normal"}) {
    Page p("<div>X</div>", std::string(kAhem) + "div{font-variant-emoji:" + v + "}");
    TextContext cx(p, {}, false, &with_provider);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(cx.refused.features,
        std::string(v) == "normal" ? std::vector<std::string>{} : std::vector<std::string>{refusal})
        << v;
  }
}

// MathML Core, "The math-auto transform": "On text nodes containing a single character", a character of the Original
// column becomes its italic: x is U+1D465 (𝑥). A text node of more characters is not transformed, nor is one character of
// it set off by a ::first-letter. Lato has no U+1D465, so the italic is set as a missing glyph, of another width than x's.
TEST(TextProperties, MathAutoTransformsATextNodeOfOneCharacter) {
  Page p("<div class=m id=a style='text-transform:math-auto'>x</div>"
         "<div class=m id=b>x</div>"
         "<div class=m id=c>\xF0\x9D\x91\xA5</div>"
         "<div class=m id=d style='text-transform:math-auto'>xx</div>"
         "<div class=m id=e>xx</div>"
         "<div class=m id=f style='text-transform:math-auto'><span>x</span>x</div>"
         "<div class=m id=g>\xF0\x9D\x91\xA5\xF0\x9D\x91\xA5</div>"
         "<div class=m id=h style='text-transform:math-auto'>xx</div>"
         "<div class=m id=i style='text-transform:math-auto'>x\xCC\x81</div>"
         "<div class=m id=j>x\xCC\x81</div>",
      std::string(kLato) + "#h::first-letter{color:red}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_NE(l.at(p.el("#b")).w, l.at(p.el("#c")).w) << "the test needs x and its italic to differ in width";
  EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#c")).w);
  EXPECT_EQ(l.at(p.el("#d")).w, l.at(p.el("#e")).w);
  EXPECT_EQ(l.at(p.el("#f")).w, l.at(p.el("#g")).w);
  EXPECT_EQ(l.at(p.el("#h")).w, l.at(p.el("#e")).w);
  // x and U+0301 are two characters of one text node: not transformed.
  EXPECT_EQ(l.at(p.el("#i")).w, l.at(p.el("#j")).w);
}

// CSS Text Decoration 4, #text-emphasis-skip: which characters take no mark. Marks are 10px over 20px Ahem text with no
// half-leading, so a line with a mark is 30px tall and one without 20px (Refusals.EmphasisMarksAreRefusedWhere-
// TheHalfLeadingDecides). X is a narrow letter, `.` punctuation, `#` punctuation marked as a symbol (as `%`, `&`, `@`).
TEST(TextProperties, EmphasisSkip) {
  const struct {
    const char * text;
    const char * skip;
    int height;
  } cases[] = {
      {"X", "spaces punctuation", 30}, {"X", "spaces", 30}, {"X", "narrow", 20}, {"X", "symbols", 30},
      {".", "spaces punctuation", 20}, {".", "spaces", 30}, {".", "punctuation narrow", 20},
      {"#", "spaces punctuation", 30}, {"#", "symbols", 20}, {"#", "punctuation", 30},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div id=a>") + k.text + "</div>",
        std::string(kAhem) + "div{text-emphasis-style:dot;text-emphasis-skip:" + k.skip + "}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.text << " " << k.skip << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.height)) << k.text << " " << k.skip;
  }
}

// CSS Text 4, #text-justify-property: `ruby` is layout-inline's RUBY; `no-compress` beside a value is that value, and
// alone `auto` (layout-inline compresses no spacing).
TEST(TextProperties, TextJustifyRubyAndNoCompress) {
  const struct {
    const char * value;
    GLAYINLINE_Justify want;
  } cases[] = {{"auto", GLAYINLINE_JUSTIFY_AUTO}, {"ruby", GLAYINLINE_JUSTIFY_RUBY}, {"ruby no-compress", GLAYINLINE_JUSTIFY_RUBY},
      {"no-compress", GLAYINLINE_JUSTIFY_AUTO}, {"inter-word no-compress", GLAYINLINE_JUSTIFY_INTER_WORD},
      {"no-compress inter-character", GLAYINLINE_JUSTIFY_INTER_CHARACTER}, {"none", GLAYINLINE_JUSTIFY_NONE}};
  for (const auto & k : cases) {
    Page p("<div id=a>X</div>", std::string("div{text-justify:") + k.value + "}");
    const GLAY_StyledTree * t = p.t();
    GMARK_CSS_Computed_Style * style = nullptr;
    uint64_t version = 0;
    GLAY_Error e{};
    ASSERT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_NONE, &style, &version, &e), GLAY_OK);
    GLAY_TextProps props;
    ASSERT_EQ(glay__text_props_init(&props, registry(), &e), GLAY_OK);
    GLAYINLINE_ParagraphOptions po;
    std::memset(&po, 0, sizeof po);
    glay__text_paragraph(&props, style, nullptr, &po);
    EXPECT_EQ(po.justify, k.want) << k.value;
    gmark_css_computed_free(style);
  }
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

// ---- the text properties on a ::first-line (CSS Pseudo 4, 2.4) ----

// The text on the first line inherits them from the ::first-line, and each is a span's own: the first line's word is set
// unkerned, and lowercased with the Turkish mapping (488 units a glyph), and the second line's as its element has it.
TEST(FirstLine, TextPropertiesAreTheLinesOwn) {
  Page p("<div id=a><span id=s>AVAV</span> <span id=t>AVAV</span></div>"
         "<div id=b lang=tr><span id=u>IIII</span> <span id=v>IIII</span></div>"
         "<div class=m id=c>AVAV</div><div class=m id=d style='font-kerning:none'>AVAV</div>",
      std::string(kLato) + "#a,#b{width:10px} #a::first-line{font-kerning:none} #b::first-line{text-transform:lowercase}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  int32_t kerned = l.at(p.el("#c")).w, plain = l.at(p.el("#d")).w;
  ASSERT_LT(kerned, plain);
  EXPECT_EQ(l.at(p.el("#s")).w, plain);
  EXPECT_EQ(l.at(p.el("#t")).w, kerned);
  EXPECT_EQ(l.at(p.el("#u")).w, 4 * 488);
  EXPECT_NE(l.at(p.el("#v")).w, 4 * 488);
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

// ---- the block overflow ellipsis (CSS Overflow 4, `block-ellipsis`), where the font decides ----

namespace {

// The first line of the block container of `node` that holds a block overflow ellipsis: the byte its text starts at in
// the line's text, and its extent along the line (its runs'), px. {SIZE_MAX, -1} with none.
std::pair<size_t, double> ellipsis_in(const GLAY_Fragment * f, const void * node, bool inside = false) {
  for (size_t i = 0; f && i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    size_t ms = 0, me = 0;
    if (inside && !b && glay__inline_fragment_mark(k, &ms, &me)) {
      const GLAYINLINE_Line * line = glay__inline_fragment_line(k, nullptr, nullptr);
      double lo = 1e300, hi = -1e300;
      for (size_t r = 0; line && r < line->run_count; r++) {
        if (line->runs[r].start >= ms && line->runs[r].end <= me) {
          lo = std::min(lo, line->runs[r].pos);
          hi = std::max(hi, line->runs[r].pos + line->runs[r].advance);
        }
      }
      return {ms, hi - lo};
    }
    bool here = b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE;
    std::pair<size_t, double> found = ellipsis_in(k, node, here);
    if (found.first != SIZE_MAX) {
      return found;
    }
  }
  return {SIZE_MAX, -1};
}

} // namespace

// The ellipsis is measured in its line's direction, as it is laid out there ("treated as an anonymous inline with
// unicode-bidi: isolate, with the same embedding level as the bidi paragraph"): in a right-to-left line its "V." is set
// as ".V", the full stop resolving to the paragraph's direction at the end of the isolate (UAX #9, N1 and N2), and Lato
// kerns "V." but not ".V". So the mark is wider right to left, and of the "a"s 105px holds, five fit before it left to
// right and four right to left; measured in the other direction, each would keep the other's count.
TEST(BlockEllipsis, IsMeasuredInItsLinesDirection) {
  Page p("<div id=l>aaaaaaaaaaaaaaaaaaaa aaaa</div><div id=r>aaaaaaaaaaaaaaaaaaaa aaaa</div>",
      "body{font:31.25px/40px Lato} div{width:105px;line-clamp:1;word-break:break-all;block-ellipsis:'V.'}"
      " #r{direction:rtl}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  std::pair<size_t, double> ltr = ellipsis_in(glay_layout_result_fragment(l.result), p.el("#l"));
  std::pair<size_t, double> rtl = ellipsis_in(glay_layout_result_fragment(l.result), p.el("#r"));
  EXPECT_EQ(ltr.first, 5u);
  EXPECT_EQ(rtl.first, 4u);
  EXPECT_GT(rtl.second, ltr.second);
}

// ---- tab-size (CSS Text 4, #tab-size-property) ----

// A number is that many space advances (Ahem's space is 1em, 20px); a length is itself, zoomed.
TEST(TabSize, NumberAndLength) {
  Page p("<div id=a>a\tb<span id=s>b</span></div><div id=b style='tab-size:2'>a\tb<span id=t>b</span></div>"
         "<div id=c style='tab-size:50px'>a\tb<span id=u>b</span></div>"
         "<div id=d style='tab-size:50px;zoom:2'>a\tb<span id=v>b</span></div>",
      std::string(kAhem) + "div{white-space:pre}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#s")).x, px(180)); // stops every 160px: the tab ends at 160, b, then s
  EXPECT_EQ(l.at(p.el("#t")).x, px(60));  // every 40px
  EXPECT_EQ(l.at(p.el("#u")).x, px(70));  // every 50px
  // A length is multiplied by the effective zoom (CSS Viewport 1), as the font is: stops every 100px, a and b 40px.
  EXPECT_EQ(l.at(p.el("#v")).x, px(140));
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

// A block with a ::first-line: its first line is a paragraph of its own, and the two are one block's lines. Under
// `consistent` all of them take the smallest factor ("all lines in the container are scaled with a single scaling
// factor"); under `per-line` the first line is left where it ends at a forced break ("lines that end in a forced
// break are not scaled"), and `per-line-all` scales it.
TEST(TextFit, WithAFirstLine) {
  struct T {
    const char * fit;
    Rect f, g, s;
  } cases[] = {
      // The first line, 80px at 10px, grows by 2; the second fills its room; the last, 80px, grows by 2 but under
      // per-line.
      {"grow per-line-all", R(0, 0, 160, 20), R(0, 20, 160, 20), R(0, 40, 160, 40)},
      {"grow per-line", R(0, 0, 160, 20), R(0, 20, 160, 20), R(0, 40, 80, 20)},
      // The full second line's 1 is the smallest.
      {"grow", R(0, 0, 80, 10), R(0, 10, 160, 20), R(0, 30, 80, 20)},
      {"grow consistent", R(0, 0, 80, 10), R(0, 10, 160, 20), R(0, 30, 80, 20)},
      // Measured without justification, in the flows the two paragraphs were laid in.
      {"grow per-line-all;text-align:justify", R(0, 0, 160, 20), R(0, 20, 160, 20), R(0, 40, 160, 40)},
  };
  for (const T & k : cases) {
    Page p("<div id=a><span id=f>XXXXXXXX</span> <span id=g>XXXXXXXX</span> <span id=s>XXXX</span></div>",
        std::string(kAhem) + "#a{width:160px;text-fit:" + k.fit + "} #a::first-line{font-size:10px}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.fit << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#f")), k.f) << k.fit;
    EXPECT_EQ(l.at(p.el("#g")), k.g) << k.fit;
    EXPECT_EQ(l.at(p.el("#s")), k.s) << k.fit;
  }
  // The ordinary paragraph's lines are the block's lines after the first: the first-line indent stays on the first.
  {
    Page p("<div id=a><span id=f>XXXX</span> <span id=g>XXXXXXXX</span> <span id=s>XX</span></div>",
        std::string(kAhem) + "#a{width:160px;text-indent:40px;text-fit:grow per-line-all} #a::first-line{font-size:10px}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
    EXPECT_EQ(l.at(p.el("#f")), R(40, 0, 120, 30)); // 40px of text and 80px of room: by 3
    EXPECT_EQ(l.at(p.el("#g")), R(0, 30, 160, 20));
    EXPECT_EQ(l.at(p.el("#s")), R(0, 50, 160, 80));
  }
  // And a hanging indent stays off the first line only: the ordinary paragraph's first line, laid again, is indented.
  {
    Page p("<div id=a><span id=f>XXXXXXXXXXXXXXXX</span> <span id=g>XXXX</span> <span id=s>XX</span></div>",
        std::string(kAhem) +
            "#a{width:160px;text-indent:40px hanging;text-fit:grow per-line-all} #a::first-line{font-size:10px}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
    EXPECT_EQ(l.at(p.el("#f")), R(0, 0, 160, 10)); // a full first line, not indented
    EXPECT_EQ(l.at(p.el("#g")), R(40, 10, 120, 30)); // 80px of text in 120px of room: by 1.5
    EXPECT_EQ(l.at(p.el("#s")), R(40, 40, 120, 60));
  }
  // A first line that ends at a forced break.
  struct U {
    const char * fit;
    Rect f, s;
  } breaks[] = {
      {"grow per-line", R(0, 0, 40, 10), R(0, 10, 40, 20)},
      {"grow per-line-all", R(0, 0, 160, 40), R(0, 40, 160, 80)},
  };
  for (const U & k : breaks) {
    Page p("<div id=a><span id=f>XXXX</span><br><span id=s>XX</span></div>",
        std::string(kAhem) + "#a{width:160px;text-fit:" + k.fit + "} #a::first-line{font-size:10px}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.fit << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#f")), k.f) << k.fit;
    EXPECT_EQ(l.at(p.el("#s")), k.s) << k.fit;
  }
}

// ---- refused by name ----

// Every value layout does not build is refused with the step that owns it (design.md §12).
TEST(Refusals, TextValuesAreRefusedByName) {
  struct Case {
    const char * body;
    const char * style;
    const char * refusal;
  } cases[] = {
      {"<div>X</div>", "div{text-autospace:punctuation}",
          "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)"},
      {"<div>X</div>", "div{white-space-trim:discard-before}", "white-space-trim (1b)"},
      {"<div>X</div>", "div{word-space-transform:ideographic-space}", "word-space-transform (1b)"},
      {"<div><span style='wrap-before:avoid'>X</span></div>", "", "wrap-before and wrap-after other than auto (1b)"},
      {"<div><span style='wrap-inside:avoid'>X</span></div>", "", "wrap-inside: avoid (1b)"},
      {"<div>X</div>", "div{line-padding:2px}", "line-padding (1b)"},
      {"<div>X</div>", "div{line-fit-edge:text}", "line-fit-edge (1b)"},
      // A zone that is no length plus a fraction of the line (Hyphens.LimitZone lays the rest out).
      {"<div>X</div>", "div{hyphenate-limit-zone:min(8px, 10%)}", kZoneRefusal},
      {"<div>X</div>", "div{hyphenate-limit-zone:calc(20px - 5%)}", kZoneRefusal},
      {"<div>X</div>", "div{text-group-align:start}", "text-group-align (1b)"},
      {"<div>X <span style='word-break:break-all'>X</span></div>", "",
          "word-break: an inline box's other than its block container's (1b)"},
      {"<div>X <span style='text-justify:inter-character'>X</span></div>", "",
          "text-justify: an inline box's other than its block container's (1b)"},
      // A ::first-line's text is checked as its element's is (FirstLine.TextPropertiesAreTheLinesOwn).
      {"<div>X</div>", "div::first-line{word-space-transform:ideographic-space}", "word-space-transform (1b)"},
      {"<div>X</div>", "div::first-line{word-break:break-all}", "::first-line: word-break other than its element's (1b)"},
      {"<div>X</div>", "div::first-line{text-wrap-style:balance}", "::first-line: text-wrap-style other than its element's (1b)"},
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
      "div{hyphenate-limit-zone:calc(4px + 10%);hyphenate-limit-lines:2;hyphenate-limit-last:always}",
      "div{hyphenate-limit-last:spread} span{hyphenate-limit-zone:5px;hyphenate-limit-lines:1;hyphenate-limit-last:page}",
      "div{text-justify:ruby no-compress}",
      "div{word-break:manual}",
      "div{text-transform:math-auto}",
      "div::first-line{text-transform:math-auto}",
      "div{hyphenate-character:'=';text-emphasis:dot;text-emphasis-skip:narrow symbols}",
      "div{font-variant-emoji:emoji} span{font-variant-emoji:text}",
      "div::first-line{font-variant-emoji:unicode}",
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

// ---- font-variant-alternates through @font-feature-values (CSS Fonts 4, 6.8 and 6.9) ----

namespace {

const char * const kAlt = "gaQRy0123456789&amp;$@";
const char * const kLatoAlternates = "@font-feature-values Lato { @stylistic { alt: 1; } @styleset { four: 4; } }";

std::string alt_div(const char * id, const char * style) {
  return std::string("<div class=m id=") + id + " style=\"" + style + "\">" + kAlt + "</div>";
}

// The styled tree with its feature_values replaced (or taken away): `g_ffv_version` is the version it reports, and while
// `g_ffv_hide` is set it answers that no family has any rule.
const GLAY_StyledTree * g_ffv_inner = nullptr;
uint64_t g_ffv_version = 1;
bool g_ffv_hide = false;

GLAY_Result stand_feature_values(void * user, const char * family, size_t length, uint32_t context,
    const GMARK_CSS_Feature_Values ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_Result r = g_ffv_inner->feature_values(user, family, g_ffv_hide ? 0 : length, context, out, version, error);
  *version = g_ffv_version;
  return r;
}

struct FfvPage : Page {
  GLAY_StyledTree wrapped{};
  FfvPage(const std::string & body, const std::string & sheet, bool with_callback) : Page(body, sheet) {
    g_ffv_inner = glay_markup_tree_interface(adapter);
    wrapped = *g_ffv_inner;
    wrapped.feature_values = with_callback ? &stand_feature_values : nullptr;
    tree = &wrapped;
  }
};

} // namespace

// A functional value selects the feature index its name has in the family's rule: stylistic(alt) is salt 1, as
// font-feature-settings gives it, and styleset(four) is ss04; a name the family does not define selects nothing.
TEST(Alternates, ANamedValueSelectsItsFeature) {
  Page p(alt_div("a", "") + alt_div("b", "font-variant-alternates:stylistic(alt)") +
             alt_div("c", "font-feature-settings:'salt' 1") + alt_div("d", "font-variant-alternates:styleset(four)") +
             alt_div("e", "font-feature-settings:'ss04' 1") + alt_div("f", "font-variant-alternates:stylistic(nope)"),
      std::string(kLato) + kLatoAlternates);
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_NE(l.at(p.el("#a")).w, l.at(p.el("#b")).w);
  EXPECT_EQ(l.at(p.el("#b")).w, l.at(p.el("#c")).w);
  EXPECT_EQ(l.at(p.el("#d")).w, l.at(p.el("#e")).w);
  EXPECT_NE(l.at(p.el("#a")).w, l.at(p.el("#d")).w);
  EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#f")).w);
}

// The values apply to the faces of the family that defines them only ("ignored if fallback occurs"), and layout-inline
// takes one list of features for a span: where another family the table gives a face for selects other features (Ahem,
// with no rule), the value is refused for layout-inline; where every such family selects the same ones, or the other
// families have no face (Nothing, and the generic serif here), it is laid out.
TEST(Alternates, FamiliesThatSelectDifferentlyAreRefused) {
  const std::string refusal = "font-variant-alternates: a value @font-feature-values defines differently for the families a "
                              "span can be set in (a span's faces are shaped with one list of features; one per face is the font library's to give) (font)";
  {
    Page p(alt_div("a", "font-family:Lato, Ahem; font-variant-alternates:stylistic(alt)") + alt_div("b", ""),
        std::string(kLato) + kLatoAlternates);
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused_with(refusal)) << cx.all();
    EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#b")).w) << "refused, the span is set without the indices";
  }
  Page p(alt_div("a", "font-family:Lato, Ahem; font-variant-alternates:stylistic(alt)") +
             alt_div("b", "font-family:Lato, Nothing, serif; font-variant-alternates:stylistic(alt)") +
             alt_div("c", "font-feature-settings:'salt' 1"),
      std::string(kLato) + "@font-feature-values Lato, Ahem { @stylistic { alt: 1; } }");
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#c")).w);
  EXPECT_EQ(l.at(p.el("#b")).w, l.at(p.el("#c")).w);
}

// A fallback provider's faces belong to no family the list names, so they take no indices: with one, a value that selects
// any is refused, and the span is set without them; one that selects none is laid out.
TEST(Alternates, AFallbackProviderTakesNone) {
  static GLAY_Fonts with_provider;
  with_provider = *named_fonts();
  with_provider.provider.font_for = [](void *, uint32_t, GFNT_Tag, GFNT_Tag, const GFNT_Face *) -> const GFNT_Face * {
    return nullptr;
  };
  Page p(alt_div("a", "font-variant-alternates:stylistic(alt)") + alt_div("b", "") +
             alt_div("c", "font-variant-alternates:stylistic(nope)"),
      std::string(kLato) + kLatoAlternates);
  TextContext cx(p, {}, false, &with_provider);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 1u) << cx.all();
  EXPECT_TRUE(cx.refused_with("font-variant-alternates: a value @font-feature-values defines differently for the families a "
                              "span can be set in (a span's faces are shaped with one list of features; one per face is the font library's to give) (font)"))
      << cx.all();
  EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#b")).w);
  EXPECT_EQ(l.at(p.el("#c")).w, l.at(p.el("#b")).w);
}

// A generic family takes no indices ("These values never apply to generic font families"), even a rule written for a
// family of its name: Lato's salt and the generic monospace's none differ, so the value is refused; the quoted family
// "monospace" is a family name, and takes the rule's.
TEST(Alternates, AGenericFamilyTakesNone) {
  const std::string refusal = "font-variant-alternates: a value @font-feature-values defines differently for the families a "
                              "span can be set in (a span's faces are shaped with one list of features; one per face is the font library's to give) (font)";
  Page p(alt_div("a", "font-family:Lato, monospace; font-variant-alternates:stylistic(alt)"),
      std::string(kLato) + "@font-feature-values Lato, \"monospace\" { @stylistic { alt: 1; } }");
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused_with(refusal)) << cx.all();
}

// What each function takes from a family's values (CSS Fonts 4, 6.8 and #multi-value-features): stylistic() salt n,
// styleset() ssNN for each index from 1 to 99 (0 and 100 enable nothing), character-variant() cvNN set to its second
// value or 1, swash() swsh and cswh n, ornaments() ornm n, annotation() nalt n; a name with more values than its type
// takes selects nothing, and with no values a family selects nothing.
TEST(Alternates, EachFunctionsFeatures) {
  Page p("<div id=a style='font-variant-alternates: stylistic(s) styleset(ss, big) character-variant(c1, c2, c3) swash(w) "
         "ornaments(o) annotation(n)'>X</div><div id=b style='font-variant-alternates: stylistic(s2) swash(w2)'>X</div>",
      kAhem);
  const GLAY_StyledTree * t = p.t();
  GMARK_CSS_Computed_Style * style = nullptr;
  uint64_t version = 0;
  GLAY_Error e{};
  ASSERT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_NONE, &style, &version, &e), GLAY_OK);
  GLAY_TextProps props;
  ASSERT_EQ(glay__text_props_init(&props, registry(), &e), GLAY_OK);
  const uint32_t three[] = {3}, ss[] = {2, 0, 100, 17}, big[] = {104}, five[] = {5}, twelve[] = {12, 3}, many[] = {1, 2, 3},
                 two[] = {2}, pair[] = {1, 2}, four[] = {4}, six[] = {6};
  auto name = [](const char * n) { return GMARK_CSS_String{n, std::strlen(n)}; };
  const GMARK_CSS_Feature_Value stylistic[] = {{name("s"), three, 1}, {name("s2"), pair, 2}};
  const GMARK_CSS_Feature_Value styleset[] = {{name("ss"), ss, 4}, {name("big"), big, 1}};
  const GMARK_CSS_Feature_Value cv[] = {{name("c1"), five, 1}, {name("c2"), twelve, 2}, {name("c3"), many, 3}};
  const GMARK_CSS_Feature_Value swash[] = {{name("w"), two, 1}, {name("w2"), pair, 2}};
  const GMARK_CSS_Feature_Value ornaments[] = {{name("o"), four, 1}};
  const GMARK_CSS_Feature_Value annotation[] = {{name("n"), six, 1}};
  GMARK_CSS_Feature_Values values{};
  values.values[GMARK_CSS_FEATURE_STYLISTIC] = stylistic;
  values.value_count[GMARK_CSS_FEATURE_STYLISTIC] = 2;
  values.values[GMARK_CSS_FEATURE_STYLESET] = styleset;
  values.value_count[GMARK_CSS_FEATURE_STYLESET] = 2;
  values.values[GMARK_CSS_FEATURE_CHARACTER_VARIANT] = cv;
  values.value_count[GMARK_CSS_FEATURE_CHARACTER_VARIANT] = 3;
  values.values[GMARK_CSS_FEATURE_SWASH] = swash;
  values.value_count[GMARK_CSS_FEATURE_SWASH] = 2;
  values.values[GMARK_CSS_FEATURE_ORNAMENTS] = ornaments;
  values.value_count[GMARK_CSS_FEATURE_ORNAMENTS] = 1;
  values.values[GMARK_CSS_FEATURE_ANNOTATION] = annotation;
  values.value_count[GMARK_CSS_FEATURE_ANNOTATION] = 1;
  GFNT_ShapeFeature out[16];
  size_t n = glay__text_alternates(&props, style, &values, out, 16);
  std::string got;
  for (size_t i = 0; i < n; i++) {
    char tag[5] = {(char)(out[i].tag >> 24), (char)(out[i].tag >> 16), (char)(out[i].tag >> 8), (char)out[i].tag, 0};
    got += std::string(tag) + "=" + std::to_string(out[i].value) + " ";
  }
  EXPECT_EQ(got, "salt=3 ss02=1 ss17=1 cv05=1 cv12=3 swsh=2 cswh=2 ornm=4 nalt=6 ");
  EXPECT_EQ(glay__text_alternates(&props, style, nullptr, out, 16), 0u);
  gmark_css_computed_free(style);
  ASSERT_EQ(t->style(t->user, p.el("#b"), GLAY_PSEUDO_NONE, &style, &version, &e), GLAY_OK);
  EXPECT_TRUE(glay__text_alternates_named(&props, style));
  EXPECT_EQ(glay__text_alternates(&props, style, &values, out, 16), 0u);
  gmark_css_computed_free(style);
}

// Every feature a span is given reaches the span, however many: a styleset name enabling all 99 sets, a character-variant
// name, and eighty entries of font-feature-settings, with the keywords' and letter-spacing's.
TEST(Alternates, NoFeatureIsDropped) {
  std::string settings;
  for (int i = 0; i < 80; i++) {
    settings += std::string(settings.empty() ? "" : ", ") + "'x" + std::to_string(10 + i) + "a' 1";
  }
  Page p("<div id=a style=\"letter-spacing:1px; font-kerning:none; font-variant-ligatures:none; "
         "font-variant-east-asian:jis04 full-width ruby; font-variant-alternates:historical-forms styleset(all) "
         "character-variant(v); font-feature-settings:" +
             settings + "\">X</div>",
      kAhem);
  const GLAY_StyledTree * t = p.t();
  GMARK_CSS_Computed_Style * style = nullptr;
  uint64_t version = 0;
  GLAY_Error e{};
  ASSERT_EQ(t->style(t->user, p.el("#a"), GLAY_PSEUDO_NONE, &style, &version, &e), GLAY_OK);
  GLAY_TextProps props;
  ASSERT_EQ(glay__text_props_init(&props, registry(), &e), GLAY_OK);
  uint32_t sets[99];
  for (uint32_t i = 0; i < 99; i++) {
    sets[i] = i + 1;
  }
  const uint32_t seven[] = {7};
  const GMARK_CSS_Feature_Value styleset[] = {{{"all", 3}, sets, 99}};
  const GMARK_CSS_Feature_Value cv[] = {{{"v", 1}, seven, 1}};
  GMARK_CSS_Feature_Values values{};
  values.values[GMARK_CSS_FEATURE_STYLESET] = styleset;
  values.value_count[GMARK_CSS_FEATURE_STYLESET] = 1;
  values.values[GMARK_CSS_FEATURE_CHARACTER_VARIANT] = cv;
  values.value_count[GMARK_CSS_FEATURE_CHARACTER_VARIANT] = 1;
  GFNT_ShapeFeature alternates[204];
  size_t n = glay__text_alternates(&props, style, &values, alternates, 204);
  ASSERT_EQ(n, 100u);
  GLAY_TextStore store{};
  store.a = glay_allocator_default();
  GLAYINLINE_TextStyle ts;
  std::memset(&ts, 0, sizeof ts);
  ts.letter_spacing = 1;
  ts.size = 20;
  GLAY_Lang lang{};
  ASSERT_EQ(glay__text_span(&props, style, nullptr, alternates, n, lang, &ts,
                &store, &e),
      GLAY_OK);
  // liga clig dlig hlig calt kern; jp04 fwid ruby; hist; 100 alternates; 80 settings.
  EXPECT_EQ(ts.feature_count, 6u + 3u + 1u + 100u + 80u);
  glay__text_store_free(&store);
  gmark_css_computed_free(style);
}

// Without the optional feature_values a functional value is refused for the caller, and `historical-forms`, a plain
// feature, is not.
TEST(Alternates, WithoutTheCallbackANamedValueIsRefused) {
  FfvPage p(alt_div("a", "font-variant-alternates:stylistic(alt)") + alt_div("b", "font-variant-alternates:historical-forms"),
      std::string(kLato) + kLatoAlternates, false);
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 1u) << cx.all();
  EXPECT_TRUE(cx.refused_with(
      "font-variant-alternates: a value named by @font-feature-values (the styled tree has no feature_values) (-)"))
      << cx.all();
}

// The rules are an input of the layout: text that read them is laid out again when their version moves, and not while
// it stays.
TEST(Alternates, ANewVersionLaysTheTextOutAgain) {
  g_ffv_version = 1;
  g_ffv_hide = false;
  FfvPage p(alt_div("a", "font-variant-alternates:stylistic(alt)") + alt_div("b", ""), std::string(kLato) + kLatoAlternates, true);
  TextContext cx(p);
  int32_t with, without;
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    with = l.at(p.el("#a")).w;
    without = l.at(p.el("#b")).w;
    ASSERT_NE(with, without);
  }
  g_ffv_hide = true;
  {
    Laid l; // the version has not moved: what was laid out is kept
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(l.at(p.el("#a")).w, with);
  }
  g_ffv_version = 2;
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(l.at(p.el("#a")).w, without);
  }
  g_ffv_hide = false;
  g_ffv_version = 1;
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
