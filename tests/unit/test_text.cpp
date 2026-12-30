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

#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/outline.h>

extern "C" {
#include "../../src/flow/inline_internal.h"
#include "../../src/flow/text_internal.h"
}

#include <algorithm>
#include <array>
#include <cstdint>
#include <list>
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

// A query is answered with the pinned families it names, in its order (Ahem and Lato, the generic monospace as Ahem and
// the generic cursive as Lato).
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
                          : strcasecmp(query->families[i], "Lato") == 0 || strcasecmp(query->families[i], "cursive") == 0
                              ? pinned("Lato-Medium.ttf")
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
    const GLAY_FontMatch match{};
    EXPECT_EQ(glay__text_span(&props, style, nullptr, nullptr, lang, &match, &ts, &store, &e), GLAY_OK);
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

// Text whose content language is unknown is not hyphenated automatically, and there are no patterns to ask the caller for.
TEST(Hyphens, TextInNoLanguageIsHyphenatedByHandAndNotRefused) {
  Page p("<div id=a>abcdef</div><div id=b lang=''>abcdef</div>", std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en")});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 80, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 80, 20));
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

// Two languages with other patterns in one OpenType language system (here by font-language-override) are each broken by
// their own: layout-inline's hyphenator is told a span's patterns by its hyphenation key, not by its language system.
TEST(Hyphens, TwoLanguagesInOneLanguageSystemTakeTheirOwnPatterns) {
  Page p("<div lang=en><span id=e>abcdef</span> <span id=g lang=de style='font-language-override:\"ENG\"'>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cx(p, {patterns("en"), patterns("de", true)});
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  EXPECT_EQ(l.at(p.el("#e")).y, 0);
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#g")), R(0, 40, 80, 40));
  // The same two languages in their own systems.
  Page q("<div lang=en><span id=e>abcdef</span> <span id=g lang=de>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto}");
  TextContext cq(q, {patterns("en"), patterns("de", true)});
  Laid m;
  ASSERT_NO_FATAL_FAILURE(lay(cq, m));
  EXPECT_TRUE(cq.refused.features.empty()) << cq.all();
  EXPECT_EQ(m.at(q.el("#g")), R(0, 40, 80, 40));
  // On the first line only, where a ::first-line sets the language system of both.
  Page f("<div lang=en>abcdef <span id=g lang=de>abcxyz</span></div>",
      std::string(kAhem) + "div{width:80px;hyphens:auto} div::first-line{font-language-override:\"ENG\"}");
  TextContext cf(f, {patterns("en"), patterns("de", true)});
  Laid o;
  ASSERT_NO_FATAL_FAILURE(lay(cf, o));
  EXPECT_TRUE(cf.refused.features.empty()) << cf.all();
  EXPECT_EQ(o.at(f.el("#g")), R(0, 40, 80, 40));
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

// CSS Text 4, #hyphenate-limit-chars: the word, its part before the break and its part after it each at least so many
// characters. "abcdcdcd" in 80px breaks "abc-", "dc-", "dcd".
TEST(Hyphens, LimitChars) {
  const struct {
    const char * style;
    int lines;
  } cases[] = {{"", 3}, {"hyphenate-limit-chars:8 3 3", 3}, {"hyphenate-limit-chars:9", 1},
      {"hyphenate-limit-chars:auto auto 4", 2}, {"hyphenate-limit-chars:auto 4 auto", 2},
      // An omitted third value is the second: after "abcdc-" only three characters are left.
      {"hyphenate-limit-chars:auto 4", 1}};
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
// 100px, 90% (108px), or calc(40px + 50%) is not, and "abcdef" goes whole to the second line. A calculation that is no
// length plus a percentage is resolved against each line's width.
TEST(Hyphens, LimitZone) {
  const struct {
    const char * value;
    bool hyphenated;
    int zoom;
  } cases[] = {{"0", true, 1}, {"60px", true, 1}, {"50%", true, 1}, {"100px", false, 1},
      {"90%", false, 1}, {"calc(40px + 50%)", false, 1}, {"calc(10px + 25%)", true, 1},
      {"calc(10px + 50%)", true, 1},
      // Calculations that are no length plus a fraction, resolved against each line's width; below 0 is 0.
      {"min(100px, 90%)", false, 1}, {"min(60px, 90%)", true, 1}, {"max(90px, 10%)", true, 1}, {"max(100px, 10%)", false, 1},
      {"max(10px, 10%)", true, 1}, {"calc(100% - 200px)", true, 1}, {"calc(100% - 20px)", false, 1},
      {"min(100px, 90%)", false, 2},
      // Zoomed as every length is (CSS Viewport 1): at zoom 2 the text, the width and a 100px zone all double, so the
      // line is not hyphenated, where an unzoomed 100px zone would be less than the room left.
      {"100px", false, 2}, {"calc(20px + 10%)", true, 2}};
  for (const auto & k : cases) {
    Page p("<div lang=en><span>a</span> <span id=w>abcdef</span></div>",
        std::string(kAhem) + "div{width:120px;hyphens:auto;zoom:" + std::to_string(k.zoom) + ";hyphenate-limit-zone:" + k.value + "}");
    TextContext cx(p, {patterns("en")});
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.value << ": " << cx.all();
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

// A copy of Ahem with a `CBDT` table, which makes it a face of color glyphs (its outlines are Ahem's).
const GFNT_Face * color_ahem() {
  static Face f;
  static std::vector<uint8_t> bytes;
  if (!f.face) {
    FILE * in = fopen("third_party/fonts/Ahem.ttf", "rb");
    if (!in) {
      ADD_FAILURE() << "third_party/fonts/Ahem.ttf cannot be read: run tools/fonts/fetch.sh";
      return nullptr;
    }
    std::vector<uint8_t> raw;
    for (int c; (c = fgetc(in)) != EOF;) {
      raw.push_back((uint8_t)c);
    }
    fclose(in);
    auto u32 = [](const uint8_t * p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; };
    auto put32 = [](std::vector<uint8_t> & v, uint32_t x) {
      for (int shift = 24; shift >= 0; shift -= 8) {
        v.push_back((uint8_t)(x >> shift));
      }
    };
    const size_t n = (size_t)raw[4] << 8 | raw[5];
    const size_t data = 12 + 16 * n;
    bytes.assign(raw.begin(), raw.begin() + 12);
    bytes[5] = (uint8_t)(n + 1);
    const uint32_t cbdt = GFNT_TAG('C', 'B', 'D', 'T');
    bool put = false;
    const size_t end = (raw.size() + 3) & ~(size_t)3;
    for (size_t i = 0; i < n; i++) {
      const uint8_t * r = &raw[12 + 16 * i];
      if (!put && u32(r) > cbdt) {
        put32(bytes, cbdt);
        put32(bytes, 0);
        put32(bytes, (uint32_t)end + 16);
        put32(bytes, 4);
        put = true;
      }
      put32(bytes, u32(r));
      put32(bytes, u32(r + 4));
      put32(bytes, u32(r + 8) + 16);
      put32(bytes, u32(r + 12));
    }
    if (!put) {
      put32(bytes, cbdt);
      put32(bytes, 0);
      put32(bytes, (uint32_t)end + 16);
      put32(bytes, 4);
    }
    bytes.insert(bytes.end(), raw.begin() + (long)data, raw.end());
    bytes.resize(end + 16);
    put32(bytes, 0x00030000);
    if (gfnt_blob_create_memory(bytes.data(), bytes.size(), GFNT_BLOB_BORROWED, nullptr, nullptr, &f.blob, nullptr) != GFNT_OK ||
        gfnt_face_load(f.blob, 0, nullptr, nullptr, &f.face, nullptr) != GFNT_OK) {
      ADD_FAILURE() << "The color copy of Ahem cannot be loaded";
      f.face = nullptr;
    }
  }
  return f.face;
}

// The named fonts, and the generic family `emoji` as the color face.
GLAY_Result match_with_emoji(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) {
  static const GFNT_Face * color[1];
  if (query->family_count == 1 && strcasecmp(query->families[0], "emoji") == 0) {
    color[0] = color_ahem();
    out->faces = color;
    out->variations = nullptr;
    out->count = 1;
    return GLAY_OK;
  }
  return match_named(user, query, out, error);
}

struct PresentationAsked {
  std::vector<std::pair<uint32_t, bool>> asked;
  const GFNT_Face * answer = nullptr;
};

// CSS Fonts 4, `font-variant-emoji`: the fallback takes the presentation asked for. "#" (a participating code point) is
// set in Lato, which draws it without color; under `emoji` a face of color glyphs is taken: the caller's answer, else one
// of the generic family `emoji`. The color copy of Ahem sets "#" 20px wide, Lato 11.6px.
TEST(TextProperties, FontVariantEmojiTakesAFaceOfThePresentationAskedFor) {
  static GLAY_Fonts emoji_family;
  emoji_family = *named_fonts();
  emoji_family.match = &match_with_emoji;
  auto width = [](const GLAY_Fonts * fonts, const char * value, const char * family) {
    Page p("<div><span id=s>#</span></div>",
        std::string("body{font:20px/1 ") + family + "} span{font-variant-emoji:" + value + "}");
    TextContext cx(p, {}, false, fonts);
    Laid l;
    lay(cx, l);
    EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
    return l.at(p.el("#s")).w;
  };
  const int32_t lato = width(named_fonts(), "normal", "Lato");
  ASSERT_NE(lato, px(20));
  EXPECT_EQ(width(&emoji_family, "emoji", "Lato"), px(20));
  EXPECT_EQ(width(&emoji_family, "normal", "Lato"), lato);
  EXPECT_EQ(width(named_fonts(), "emoji", "Lato"), lato) << "no color face anywhere: the text's own";
  // The caller's own answer, for either presentation.
  static PresentationAsked asked;
  static GLAY_Fonts own;
  own = *named_fonts();
  own.user = &asked;
  own.presentation = [](void * user, uint32_t cp, GFNT_Tag, GFNT_Tag, const GFNT_Face *, bool emoji) -> const GFNT_Face * {
    auto * a = static_cast<PresentationAsked *>(user);
    a->asked.push_back({cp, emoji});
    return a->answer;
  };
  asked.answer = color_ahem();
  EXPECT_EQ(width(&own, "emoji", "Lato"), px(20));
  ASSERT_FALSE(asked.asked.empty());
  EXPECT_EQ(asked.asked.front(), (std::pair<uint32_t, bool>{'#', true}));
  // A face of the other presentation is not taken.
  asked.answer = pinned("Ahem.ttf");
  EXPECT_EQ(width(&own, "emoji", "Lato"), lato);
  asked.asked.clear();
  asked.answer = nullptr;
  EXPECT_EQ(width(&own, "text", "Lato"), lato);
  EXPECT_TRUE(asked.asked.empty()) << "Lato draws '#' as text already";
}

// A table of the size one had before `presentation` is taken, its `presentation` not read.
TEST(TextProperties, AShorterFontsTableHasNoPresentationCallback) {
  GLAY_Fonts old = *named_fonts();
  old.size = offsetof(GLAY_Fonts, presentation);
  old.presentation = [](void *, uint32_t, GFNT_Tag, GFNT_Tag, const GFNT_Face *, bool) -> const GFNT_Face * {
    ADD_FAILURE() << "read past the table's size";
    return nullptr;
  };
  Page p("<div>#</div>", std::string("body{font:20px/1 Lato} div{font-variant-emoji:emoji}"));
  TextContext cx(p, {}, false, &old);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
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
    GLAY_TextZone zone;
  glay__text_paragraph(&props, style, style, nullptr, &zone, &po);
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

// CSS Text 3, 2.1.1: Dutch titlecases "ij" as one letter, so "ijij" capitalized begins "IJ" in Dutch and "Ij" elsewhere.
TEST(Language, DutchCapitalizesIJTogether) {
  Page p("<div class=m id=a lang=nl style='text-transform:capitalize'>ijs</div>"
         "<div class=m id=b lang=nl>IJs</div><div class=m id=c lang=en style='text-transform:capitalize'>ijs</div>"
         "<div class=m id=d lang=en>Ijs</div>",
      kLato);
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#b")).w);
  EXPECT_EQ(l.at(p.el("#c")).w, l.at(p.el("#d")).w);
  EXPECT_NE(l.at(p.el("#b")).w, l.at(p.el("#d")).w);
}

// CSS Text 3, 5.1: there is no line break between an atomic inline and a word joiner beside it.
TEST(AtomicInlines, NoLineEndsBesideAWordJoiner) {
  const std::string box = "<span style='display:inline-block;width:20px;height:20px'></span>";
  Page p("<div id=a>x" + box + "</div><div id=b>x\xE2\x81\xA0" + box + "</div><div id=c>" + box + "\xE2\x81\xA0x</div>",
      std::string(kAhem) + "div{width:20px}");
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#a")).h, px(44)); // two lines, the box's above the descent
  EXPECT_EQ(l.at(p.el("#b")).h, px(24)); // one
  EXPECT_EQ(l.at(p.el("#c")).h, px(24));
}

// ---- the text properties on a ::first-line (CSS Pseudo 4, 2.4) ----

// CSS Text 3, 5.3 and Appendix F: a line may begin with U+301C where the writing system is Chinese or Japanese and nowhere
// else, and the writing system is the script the tag states, or else the language's usual one. Two ideographs, the dash
// and an ideograph in two glyphs' room: the first line is 40px wide where the dash may begin the second, else 20px.
TEST(Language, LinesBreakByTheWritingSystem) {
  const struct {
    const char * lang;
    bool dash;
  } cases[] = {
      {"ja", true}, {"zh", true}, {"zh-Hant", true}, {"yue", true}, {"JA-jp", true}, {"en-Hrkt", true}, {"en-hira", true},
      {"ko-Hani", true}, {"en-Bopo", true}, {"zh-yue-Hant", true}, {"", false}, {"en", false}, {"ko", false}, {"ja-Hang", false},
      {"ja-Latn", false}, {"zh-Latn-pinyin", false}, {"ja-x-jpan", true}, {"en-x-jpan", false},
  };
  const std::string two = "\xE4\xB8\x80\xE4\xB8\x80", rest = "\xE3\x80\x9C\xE4\xB8\x80";
  for (const auto & k : cases) {
    SCOPED_TRACE(k.lang);
    const std::string lang = std::string(" lang='") + k.lang + "'";
    // The block's language, and an inline box's of its own inside a block of the other kind.
    Page p("<div" + lang + "><span id=a>" + two + "</span>" + rest + "</div><div lang=" + (k.dash ? "en" : "ja") + "><b" + lang +
               "><span id=b>" + two + "</span>" + rest + "</b></div>",
        std::string(kAhem) + "div{width:40px} b{font:inherit}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.dash ? 20 : 40));
    EXPECT_EQ(l.at(p.el("#b")).h, px(k.dash ? 20 : 40));
  }
}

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

// The spacing's word is after `font-variant-ligatures` and before `font-feature-settings` (CSS Fonts 4, 7.2, steps 10, 11
// and 13): the first cannot keep a ligature in spaced text, and the second can.
TEST(Features, LetterSpacingIsAfterTheVariantsAndBeforeTheSettings) {
  auto width = [](const std::string & style) {
    Page p("<div class=m id=a style='" + style + "'>fi</div>", kLato);
    TextContext cx(p, {}, true);
    Laid l;
    lay(cx, l);
    return l.at(p.el("#a")).w;
  };
  const std::string spaced = "letter-spacing:1px";
  const auto split = width(spaced);
  EXPECT_EQ(width(spaced + ";font-variant-ligatures:common-ligatures"), split);
  EXPECT_LT(width(spaced + ";font-feature-settings:\"liga\""), split);
  EXPECT_EQ(width(spaced + ";font-variant-ligatures:common-ligatures;font-feature-settings:\"liga\" 0"), split);
}

// And justification that puts the spaces between letters turns them off, where there is some: "fi" is as wide as two glyphs,
// in a box of the width of its text, which no space is added to.
TEST(Features, JustifyingBetweenLettersTurnsLigaturesOff) {
  const char * apart = "text-justify:inter-character", * words = "text-justify:inter-word";
  auto width = [](const std::string & style) {
    Page p("<div class=m id=a style='" + style + "'>fi</div>", kLato);
    TextContext cx(p, {}, true);
    Laid l;
    lay(cx, l);
    return l.at(p.el("#a")).w;
  };
  const auto joined = width(""), split = width("font-variant-ligatures:none");
  ASSERT_NE(joined, split);
  EXPECT_EQ(width(std::string(apart) + ";text-align:justify"), split);
  EXPECT_EQ(width(std::string(apart) + ";text-align-last:justify"), split);
  EXPECT_EQ(width(apart), joined);
  EXPECT_EQ(width(std::string(words) + ";text-align:justify"), joined);
}

// ---- leader() (CSS Generated Content 3) ----

namespace {

struct LeaderRun {
  double pos;      // where its first copy starts, px along the line
  size_t count;    // how many copies the line shows
  std::string text; // the leader string
  double line;     // the line's top in its block
  bool operator==(const LeaderRun & o) const {
    return pos == o.pos && count == o.count && text == o.text && line == o.line;
  }
};

std::ostream & operator<<(std::ostream & out, const LeaderRun & l) {
  return out << "{" << l.pos << ", " << l.count << ", \"" << l.text << "\", " << l.line << "}";
}

void leaders_in(const GLAY_Fragment * f, double y, std::vector<LeaderRun> & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    double ky = y + glay_unit_to_px(glay_fragment_child_offset(f, i).block_offset);
    const GLAYINLINE_Line * line = glay_fragment_box(k) ? nullptr : glay__inline_fragment_line(k, nullptr, nullptr);
    for (size_t r = 0; line && r < line->run_count; r++) {
      const char * text = nullptr;
      size_t length = 0;
      const GLAYINLINE_Line * string = glay__inline_fragment_leader(k, line->runs[r].start, &text, &length);
      EXPECT_EQ(string != nullptr, line->runs[r].leader_count > 0);
      if (string) {
        out.push_back({line->runs[r].leader_pos, line->runs[r].leader_count, std::string(text, length), ky});
      }
    }
    leaders_in(k, ky, out);
  }
}

// The leaders of `#a::before{content:CONTENT}` in a 200px block, with `style` besides, and the block's height.
std::vector<LeaderRun> leaders_of(const std::string & content, const std::string & style = "", double * height = nullptr) {
  Page p("<div id=a></div>", std::string(kAhem) + " #a{width:200px} #a::before{content:" + content + "}" + style);
  TextContext cx(p, {}, true);
  Laid l;
  lay(cx, l);
  std::vector<LeaderRun> out;
  if (l.result) {
    leaders_in(glay_layout_result_fragment(l.result), 0, out);
    if (height) {
      *height = l.at(p.el("#a")).h / 64.0;
    }
  }
  return out;
}

using Leaders = std::vector<LeaderRun>;

} // namespace

// A leader takes the room its line has left, and its copies stand on a grid from the line's end edge. `dotted`, `solid`
// and `space` are ".", "_" and " ".
TEST(Leader, FillsTheLineBetweenWhatIsBeforeAndAfterIt) {
  EXPECT_EQ(leaders_of("'ab' leader('.') 'c'"), (Leaders{{40, 7, ".", 0}}));
  EXPECT_EQ(leaders_of("'ab' leader(dotted) 'c'"), (Leaders{{40, 7, ".", 0}}));
  EXPECT_EQ(leaders_of("'ab' leader(solid) 'c'"), (Leaders{{40, 7, "_", 0}}));
  EXPECT_EQ(leaders_of("'ab' leader(space) 'c'"), (Leaders{{40, 7, " ", 0}}));
  EXPECT_EQ(leaders_of("leader('abc')"), (Leaders{{20, 3, "abc", 0}}));
  // Two share it: 100px are left over, half to each.
  EXPECT_EQ(leaders_of("'a' leader('.') 'b' leader('.') 'c'"), (Leaders{{20, 3, ".", 0}, {120, 3, ".", 0}}));
  // Under right-to-left its grid starts at the left.
  EXPECT_EQ(leaders_of("'ab' leader('.') 'c'", " #a{direction:rtl}"), (Leaders{{40, 7, ".", 0}}));
}

// "The leader string must appear in full at least once": with no room for a copy it goes to the next line, with what
// follows it.
TEST(Leader, BreaksBeforeItselfWhereOneCopyDoesNotFit) {
  double h = 0;
  EXPECT_EQ(leaders_of("'abcdefghij' leader('.') 'c'", "", &h), (Leaders{{0, 9, ".", 20}}));
  EXPECT_EQ(h, 40);
}

// Line breaks in the string are ignored, and its white space is as white space is: collapsed, or kept by `pre`.
TEST(Leader, StringFollowsWhiteSpaceAndDropsLineBreaks) {
  EXPECT_EQ(leaders_of("'ab' leader('.\\A ') 'c'"), (Leaders{{40, 7, ".", 0}}));
  EXPECT_EQ(leaders_of("'ab' leader('.  ') 'c'"), (Leaders{{40, 3, ". ", 0}}));
  EXPECT_EQ(leaders_of("'ab' leader('.  ') 'c'", " #a::before{white-space:pre}"), (Leaders{{80, 1, ".  ", 0}})); // (on the grid from the end edge)
  EXPECT_EQ(leaders_of("'ab' leader('\\A') 'c'"), Leaders{});
  EXPECT_EQ(leaders_of("'ab' leader('') 'c'"), Leaders{});
}

// It is text of its box: its style shapes each copy, and its line height counts on its line; and it is one copy wide
// where the line is sized by its content.
TEST(Leader, IsTextOfItsBox) {
  double h = 0;
  EXPECT_EQ(leaders_of("'ab' leader('.') 'c'", " #a::before{letter-spacing:10px}"), (Leaders{{80, 3, ".", 0}}));
  EXPECT_EQ(leaders_of("leader('.')", " #a::before{line-height:50px}", &h), (Leaders{{0, 10, ".", 0}}));
  EXPECT_EQ(h, 50);
  EXPECT_EQ(leaders_of("leader('.')", " #a::before{display:block}", &h), (Leaders{{0, 10, ".", 0}}));
  EXPECT_EQ(h, 20);
  EXPECT_EQ(leaders_of("'ab' leader('.') 'c'", " #a{width:max-content}"), (Leaders{{40, 1, ".", 0}}));
  EXPECT_EQ(leaders_of("'ab' leader('.') 'c'", " #a{width:min-content}"), (Leaders{{0, 1, ".", 20}}));
  // A leader before any letter is content before it: there is no first letter.
  EXPECT_EQ(leaders_of("leader('.') 'abc'", " #a::first-letter{font-size:40px}", &h), (Leaders{{0, 7, ".", 0}}));
  EXPECT_EQ(h, 20);
}

// ---- an initial letter (CSS Inline 3, 7), where the font decides ----

namespace {

const GLAY_Fragment * fragment_of(const GLAY_Fragment * f, const void * node) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
    return f;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    if (const GLAY_Fragment * k = fragment_of(glay_fragment_child(f, i), node)) {
      return k;
    }
  }
  return nullptr;
}

} // namespace

// "Its content box is sized to fit both" the space between its alignment points and its glyphs' outlines (Sizing the Initial
// Letter Box), and its margin edge is kept below the block's content edge: Lato's ascent (0.987em) is far over its
// capitals (0.718em), and does not push the lines down nor reach the fourth. The letter's cap height is 48px and that of
// 16px, 59.49px, at 82.85px; "H" is as tall as its capitals and "O" passes them by 0.0075em at both ends; padding is outside of
// it. A letter of one line that is three tall is raised, by what it is taller.
TEST(InitialLetterInLato, ItsBoxHoldsItsCapitalsAndNotItsAscent) {
  struct Case { const char * letter, * css; double top, height, shift; size_t beside; };
  const double cap = 0.718 * 16, base = 18, over = 0.0075 * (48 / 0.718 + 16);
  for (const Case & c : {
           Case{"H", "initial-letter:3", base - cap, 48 + cap, 0, 3},
           // (What overshoots the capitals' top is ignored without padding or a border there.)
           Case{"O", "initial-letter:3", base - cap, 48 + cap + over, 0, 3},
           Case{"O", "initial-letter:3;padding:2px 0", base - cap - over - 2, 48 + cap + 2 * over + 4, 0, 3},
           Case{"H", "initial-letter:3;padding:2px 0", base - cap - 2, 48 + cap + 4, 0, 3},
           // (Raised: the lines go down by whole line heights, three less the one it sinks, so the letter stands as far down as a sunken one.)
           Case{"H", "initial-letter:3 1", base - cap, 48 + cap, 48, 1}}) {
    SCOPED_TRACE(std::string(c.letter) + " " + c.css);
    Page p((std::string("<div id=a>") + c.letter + "x xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx xx</div>").c_str(),
        std::string("body{font:16px/24px Lato} #a{width:160px} #a::first-letter{") + c.css + "}");
    TextContext cx(p, {}, true);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    double first = -1, top = -1, height = -1;
    size_t beside = 0;
    const GLAY_Fragment * a = fragment_of(glay_layout_result_fragment(l.result), p.el("#a"));
    ASSERT_NE(a, nullptr);
    for (size_t i = 0; i < glay_fragment_child_count(a); i++) {
      const GLAY_Fragment * f = glay_fragment_child(a, i);
      const GLAYINLINE_Line * line = glay__inline_fragment_line(f, nullptr, nullptr);
      ASSERT_NE(line, nullptr);
      ASSERT_GT(line->run_count, 0u);
      if (!i) {
        first = glay_unit_to_px(glay_fragment_child_offset(a, i).block_offset);
        ASSERT_EQ(glay_fragment_child_count(f), 1u); // (the letter)
        top = first + glay_unit_to_px(glay_fragment_child_offset(f, 0).block_offset);
        height = glay_unit_to_px(glay_fragment_size(glay_fragment_child(f, 0)).block_size);
      }
      beside += !i || line->runs[0].pos > 30;
    }
    EXPECT_NEAR(top, c.top, 0.1);
    EXPECT_NEAR(height, c.height, 0.1);
    EXPECT_NEAR(first, c.shift, 0.1);
    EXPECT_EQ(beside, c.beside);
  }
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

// The spaces are counted as the text has them, at the size `font-size-adjust` sets the face at: half of it for .4, as Ahem's
// ex-height is .8.
TEST(TabSize, ANumberIsOfSpacesAtTheSizeTheFaceIsSetAt) {
  Page p("<div id=a style='tab-size:2'>a\tb<span id=s>b</span></div>",
      std::string(kAhem) + "div{white-space:pre;font-size-adjust:.4}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#s")).x, px(30)); // stops every 20px, and letters of 10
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
  // per-line leaves the last line: "XXXXXX" (120px) grows to 160px, at 26.67px with an ascent of 21.33px and a
  // descent of 5.33px, 21px and 5px on whole pixels; "XX X" stays.
  EXPECT_EQ(l.at(p.el("#e")).h, px(26 + 20));
  EXPECT_EQ(l.at(p.el("#w")), R(60, 120 + 26, 20, 20));
}

// Spacing given as a percentage is proportional to the size and grows with the text; a length does not.
TEST(TextFit, PercentageSpacingGrowsWithTheText) {
  Page p("<div id=a style='letter-spacing:50%'><span id=s>XX</span></div>"
         "<div id=b style='letter-spacing:10px'><span id=t>XX</span></div>",
      "body{font:20px Ahem} div{width:180px;text-fit:grow}");
  TextContext cx(p, {}, true);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // Two letters and two spacings: 60px grow by 3; with lengths only the 40px of letters grow, by 4.
  EXPECT_EQ(l.at(p.el("#s")), R(0, 0, 180, 60));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 60, 180, 80));
}

// What follows a last forced break is no line box: the lines before it are laid at their factor, the last too, whose flow
// has that empty line after it, and it is none of the lines whose smallest factor `consistent` takes. A blank line is one,
// with nothing to scale, and holds the others at 1.
TEST(TextFit, TheEmptyLineAfterALastBreakIsNoLine) {
  struct T {
    const char * fit;
    const char * text;
    const char * more;
    Rect s;
    int h;
  } cases[] = {
      {"shrink", "XXXXXXXXXXXXXXXX\n<span id=s>XX</span>\n", "", R(0, 10, 20, 10), 20},
      {"shrink per-line-all", "XX\n<span id=s>XXXXXXXXXXXXXXXX</span>\n", "", R(0, 20, 160, 10), 30},
      {"grow", "XX\n<span id=s>XXXX</span>\n", "", R(0, 40, 160, 40), 80},
      {"grow", "<span id=s>XXXX</span>\n", "#a::first-line{font-size:10px}", R(0, 0, 160, 40), 40},
      {"grow", "XX\n\n<span id=s>XXXX</span>\n", "", R(0, 40, 80, 20), 60},
      {"grow", "<span id=s></span>\n", "", R(0, 0, 0, 20), 20},
      {"grow", "<span id=s>XXXX</span>\n ", "#a{white-space:pre-line}", R(0, 0, 160, 40), 40}, // a line of collapsed white space
  };
  for (const T & k : cases) {
    Page p(std::string("<div id=a>") + k.text + "</div>",
        std::string(kAhem) + "#a{width:160px;white-space:pre;text-fit:" + k.fit + "}" + k.more);
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l)) << k.fit << " " << k.text;
    EXPECT_TRUE(cx.refused.features.empty()) << k.fit << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#s")), k.s) << k.fit << " " << k.text << k.more;
    EXPECT_EQ(l.at(p.el("#a")).h, px(k.h)) << k.fit << " " << k.text << k.more;
  }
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

// ---- what layout-inline takes per span and per box ----

// Ahem 20px on 20px lines: every glyph a 20px square. `#d` is 200px wide unless a case says otherwise.
struct Measured {
  Page page;
  TextContext cx;
  Laid l;
  Measured(const std::string & body, const std::string & style, const std::vector<GLAY_HyphenationPatterns> & hyph = {})
      : page(body, std::string(kAhem) + "div{width:200px}" + style), cx(page, hyph) {
    lay(cx, l);
    EXPECT_TRUE(cx.refused.features.empty()) << body << " " << style << ": " << cx.all();
  }
  Rect at(const char * id) const {
    return l.at(page.el(id));
  }
};

// CSS Text 4, white-space-trim: discard-before and -after collapse the collapsible white space outside an element, and
// discard-inner the white space inside it: a span's both ends, a block's up to and from a segment break.
TEST(WhiteSpaceTrim, AnInlineBoxAndABlockTrimTheirOwnEnds) {
  const std::string body = "<div id=d>a <span id=s> b </span> c</div>";
  EXPECT_EQ(Measured(body, "").at("#s"), R(40, 0, 40, 20));
  // The span's own leading space is inside it, and follows "a" alone.
  EXPECT_EQ(Measured(body, "span{white-space-trim:discard-before}").at("#s"), R(20, 0, 60, 20));
  EXPECT_EQ(Measured(body, "span{white-space-trim:discard-inner}").at("#s"), R(40, 0, 20, 20));
  EXPECT_EQ(Measured(body, "span{white-space-trim:discard-before discard-after discard-inner}").at("#s"), R(20, 0, 20, 20));
  // A block: with its line feeds preserved, those at its start and end. (`white-space` resets the property.)
  const std::string pre = "<div id=d style='white-space-collapse:preserve'>\n\nab\n\n</div>";
  EXPECT_EQ(Measured(pre, "").at("#d").h, px(80));
  EXPECT_EQ(Measured(pre, "div{white-space-trim:discard-inner}").at("#d").h, px(20));
  // Of nothing but white space with a segment break in it, nothing is left, and there is no line; without one it is kept.
  EXPECT_EQ(Measured("<div id=d>\n  \n </div>", "div{white-space:pre;white-space-trim:discard-inner}").at("#d").h, px(0));
  EXPECT_EQ(Measured("<div id=d>  </div>", "div{white-space:pre;white-space-trim:discard-inner}").at("#d").h, px(20));
  EXPECT_EQ(Measured("<div id=d><span>  </span></div>", "div{white-space:pre}span{white-space-trim:discard-inner}").at("#d").h, px(0));
  // Of an element's anonymous block boxes, the first has its start and the last its end.
  const std::string mixed = "<div id=d style='white-space-collapse:preserve'>\n\nab<p id=p>c</p>de\n\n</div>";
  EXPECT_EQ(Measured(mixed, "p{margin:0}").at("#d").h, px(120));
  EXPECT_EQ(Measured(mixed, "p{margin:0} #d{white-space-trim:discard-inner}").at("#d").h, px(60));
}

// An atomic inline's discard-before and -after collapse the white space outside it.
TEST(WhiteSpaceTrim, AnAtomicInlineTrimsOutsideItself) {
  const std::string body = "<div id=d>a <b id=s>b</b> c</div>";
  const std::string block = "b{display:inline-block;font-weight:normal}";
  EXPECT_EQ(Measured(body, block).at("#s"), R(40, 0, 20, 20));
  EXPECT_EQ(Measured(body, block + "b{white-space-trim:discard-before}").at("#s"), R(20, 0, 20, 20));
  EXPECT_EQ(Measured("<div id=d>a <b>b</b> <span id=s>c</span></div>", block + "b{white-space-trim:discard-after}").at("#s"),
      R(60, 0, 20, 20));
  // In a ruby base, and in a box.
  EXPECT_EQ(Measured("<div id=d><ruby>a <b id=s>b</b><rt>x</rt></ruby></div>", block + "b{white-space-trim:discard-before}")
                .at("#s")
                .x,
      px(20));
  EXPECT_EQ(Measured("<div id=d><span>a <b id=s>b</b></span></div>", block + "b{white-space-trim:discard-before}").at("#s").x,
      px(20));
  // A flex container is no block container, so the property does not apply to it.
  EXPECT_EQ(Measured(body, "b{display:inline-flex;font-weight:normal;white-space-trim:discard-before}").at("#s"), R(40, 0, 20, 20));
}

// CSS Text 3, 4.1: a carriage return is as a space; it is in a document from a character reference alone.
TEST(CarriageReturn, IsASpace) {
  EXPECT_EQ(Measured("<div id=d><span id=s>a&#13;b</span></div>", "").at("#s"), R(0, 0, 60, 20));
  EXPECT_EQ(Measured("<div id=d><span id=s>a&#13; &#13;b</span></div>", "").at("#s"), R(0, 0, 60, 20));
  EXPECT_EQ(Measured("<div id=d><span id=s>a&#13;&#13;b</span></div>", "div{white-space:pre}").at("#s"), R(0, 0, 80, 20));
  EXPECT_EQ(Measured("<div id=d><span id=s>&#13;b</span></div>", "").at("#s"), R(0, 0, 20, 20));
}

// CSS Text 3, 4.1.2: tab stops are counted from the block container's starting content edge, not from the line's room.
TEST(Tabs, AreCountedFromTheContainersEdge) {
  const std::string body = "<div id=d><b></b>\t<span id=s>x</span></div>", sheet = "div{white-space:pre;tab-size:4}";
  EXPECT_EQ(Measured(body, sheet).at("#s").x, px(80));
  EXPECT_EQ(Measured(body, sheet + "b{float:left;width:30px;height:9px}").at("#s").x, px(80));
  EXPECT_EQ(Measured(body, sheet + "b{float:left;width:90px;height:9px}").at("#s").x, px(160));
  EXPECT_EQ(Measured(body, sheet + "div{text-indent:30px}").at("#s").x, px(80));
}

// A width is cut to whole units of 1/64 px and the text's is not: what fits before the cut is on one line, and no more is.
TEST(LineRoom, HoldsTheTextItsWidthWasCutUnder) {
  const std::string body = "<div id=d>ab c</div>", font = "div{font-size:11.111px;line-height:20px;";
  EXPECT_EQ(Measured(body, font + "width:4em}").at("#d").h, px(20));
  EXPECT_EQ(Measured(body, font + "width:calc(4em - 0.04px)}").at("#d").h, px(40));
}

// CSS Text 4, word-space-transform: a U+200B, and a wbr, become a space or an ideographic space.
TEST(WordSpaceTransform, AZeroWidthSpaceAndAWbrAreExpanded) {
  for (const char * text : {"ab\xE2\x80\x8B" "cd", "ab<wbr>cd"}) {
    const std::string body = std::string("<div id=d><span id=s>") + text + "</span></div>";
    EXPECT_EQ(Measured(body, "").at("#s").w, px(80)) << text;
    EXPECT_EQ(Measured(body, "div{word-space-transform:space}").at("#s").w, px(100)) << text;
    EXPECT_EQ(Measured(body, "span{word-space-transform:ideographic-space}").at("#s").w, px(100)) << text;
  }
}

// `auto-phrase` puts a separator at a phrase boundary of Japanese text; at one between two boxes it is the value of the
// box that holds both, here the block, and the separator is in that box (css-text-4 4.4): between the two spans, in neither.
TEST(WordSpaceTransform, APhraseBoundaryBetweenBoxesTakesTheBlocksValue) {
  const std::string body = "<div id=d lang=ja><span id=a>\xE4\xBB\x8A\xE6\x97\xA5\xE3\x81\xAF</span>"
                           "<span id=s>\xE5\xA4\xA9\xE6\xB0\x97\xE3\x81\xA7\xE3\x81\x99</span></div>";
  const Rect plain = Measured(body, "").at("#s");
  const Rect spaced = Measured(body, "div{word-space-transform:space auto-phrase}").at("#s");
  EXPECT_EQ(spaced.x, plain.x + px(20));
  EXPECT_EQ(spaced.w, plain.w);
}

// CSS Text 4, wrap-before, wrap-after and wrap-inside, on inline boxes and atomic inlines.
TEST(Wrapping, WrapBeforeAfterAndInside) {
  // 80px: "aa " and "bb" fit, "cc" does not.
  const std::string body = "<div id=d style='width:100px'>aa <span id=s>bb cc</span></div>";
  EXPECT_EQ(Measured(body, "").at("#s"), R(0, 0, 100, 40));
  EXPECT_EQ(Measured(body, "span{wrap-inside:avoid}").at("#s"), R(0, 20, 100, 20));
  const std::string before = "<div id=d style='width:100px'>a <i id=i style='font-style:normal'>bb</i> <span id=s>cc</span></div>";
  EXPECT_EQ(Measured(before, "").at("#i"), R(40, 0, 40, 20));
  EXPECT_EQ(Measured(before, "span{wrap-before:avoid}").at("#i"), R(0, 20, 40, 20));
  EXPECT_EQ(Measured("<div id=d>aa <span id=s>bb</span> cc</div>", "span{wrap-before:line}").at("#s"), R(0, 20, 40, 20));
  EXPECT_EQ(Measured("<div id=d>aa <span id=s>bb</span> cc</div>", "span{wrap-after:line}").at("#d").h, px(40));
  const std::string atomic = "<div id=d>aa <b id=s>bb</b> cc</div>";
  const std::string block = "b{display:inline-block;font-weight:normal}";
  EXPECT_EQ(Measured(atomic, block).at("#d").h, px(20));
  EXPECT_EQ(Measured(atomic, block + "b{wrap-before:line}").at("#s"), R(0, 20, 40, 20));
  EXPECT_EQ(Measured(atomic, block + "b{wrap-after:line}").at("#d").h, px(40));
}

// CSS Text 4, line-padding: the room between a line's start or end and the content of its innermost inline box, or of
// the block where it is in none.
TEST(LinePadding, TheInnermostBoxsAndTheBlocks) {
  EXPECT_EQ(Measured("<div id=d><span id=s>ab</span></div>", "span{line-padding:5px}").at("#s"), R(0, 0, 50, 20));
  EXPECT_EQ(Measured("<div id=d>x<span id=s>ab</span></div>", "span{line-padding:5px}").at("#s"), R(20, 0, 45, 20));
  EXPECT_EQ(Measured("<div id=d><span id=s>ab</span>x</div>", "div{line-padding:5px}").at("#s"), R(0, 0, 45, 20));
  // A display:contents element's text takes the line-padding of the box it is in, not its own.
  EXPECT_EQ(Measured("<div id=d><span id=s><i style='display:contents;line-padding:9px'>ab</i></span></div>",
                "span{line-padding:5px}")
                .at("#s"),
      R(0, 0, 50, 20));
}

// CSS Inline 3, line-fit-edge: other than leading, an inline box's layout bounds are its font's edges and its margin,
// border and padding, and no half-leading is added.
TEST(LineFitEdge, TheBoundsOfAnInlineBoxAreItsFontsAndItsEdges) {
  const std::string body = "<div id=d>x<span id=s>ab</span></div>";
  // Under `line-height: 40px`: the box's 40px of leading against its 20px of text.
  const std::string tall = "span{line-height:40px}";
  EXPECT_EQ(Measured(body, tall).at("#d").h, px(40));
  EXPECT_EQ(Measured(body, tall + "span{line-fit-edge:text}").at("#d").h, px(20));
  EXPECT_EQ(Measured(body, tall + "span{line-fit-edge:text;padding:6px 0;border:1px solid}").at("#d").h, px(34));
  EXPECT_EQ(Measured(body, tall + "span{line-fit-edge:leading;padding:6px 0}").at("#d").h, px(40));
  // The baseline and alphabetic edge: Ahem's descent is 4px of 20.
  EXPECT_EQ(Measured("<div id=d style='line-height:0'><span id=s>ab</span></div>",
                "span{line-fit-edge:ex alphabetic;line-height:40px}")
                .at("#d")
                .h,
      px(16));
  // It is the spans' in a box: a display:contents element's own does nothing.
  EXPECT_EQ(Measured("<div id=d><span><i style='display:contents;line-fit-edge:text'>ab</i></span></div>",
                "span{line-height:40px}")
                .at("#d")
                .h,
      px(40));
  // `text-box-edge: auto` is line-fit-edge's edges, leading read as text.
  EXPECT_EQ(Measured("<div id=d>ab</div>", "#d{line-height:40px;text-box-trim:trim-both}").at("#d").h, px(20));
  EXPECT_EQ(Measured("<div id=d>ab</div>",
                "#d{line-height:40px;text-box-trim:trim-both;line-fit-edge:ex alphabetic}")
                .at("#d")
                .h,
      px(16));
}

// hanging-punctuation is the text's: an inline element's own decides whether the mark in it hangs, whatever the block's says.
TEST(TextRules, HangingPunctuationIsTheElementsTheMarkIsIn) {
  const std::string closing = "<div id=d>aaaa aaaa<span>)</span></div>", opening = "<div id=d><span>(a</span>aaa</div>",
                    stop = "<div id=d>aaaa aaaa<span>.</span></div>";
  const std::string base = "body{font:20px/20px Ahem} #d{width:80px;overflow-wrap:anywhere}";
  EXPECT_EQ(Measured(closing, base).at("#d").h, px(60));
  EXPECT_EQ(Measured(closing, base + "span{hanging-punctuation:last}").at("#d").h, px(40));
  EXPECT_EQ(Measured(closing, base + "#d{hanging-punctuation:last}").at("#d").h, px(40));
  EXPECT_EQ(Measured(closing, base + "#d{hanging-punctuation:last}span{hanging-punctuation:none}").at("#d").h, px(60));
  EXPECT_EQ(Measured(opening, base).at("#d").h, px(40));
  EXPECT_EQ(Measured(opening, base + "span{hanging-punctuation:first}").at("#d").h, px(20));
  EXPECT_EQ(Measured(stop, base + "span{hanging-punctuation:force-end}").at("#d").h, px(40));
  EXPECT_EQ(Measured(stop, base + "span{hanging-punctuation:allow-end}").at("#d").h, px(40));
}

// CSS Text 4, 8.1: a mark that hangs is still inside its inline box, which is drawn under it, and is ink overflow, not what is scrolled to.
TEST(TextRules, TheInlineBoxOfAHangingMarkReachesOverIt) {
  for (const bool rtl : {false, true}) {
    Measured m("<div id=d><b id=b>aaa<span id=s>a)</span></b></div>",
        std::string("body{font:20px/20px Ahem} #d{width:80px;hanging-punctuation:last}") + (rtl ? "#d{direction:rtl}*{unicode-bidi:bidi-override}#s{direction:rtl}#b{direction:rtl}" : ""));
    const Rect d = m.at("#d");
    EXPECT_EQ(m.at("#s").w, px(40)) << rtl;
    EXPECT_EQ(m.at("#b"), d) << rtl << ": the negative margin is the span's alone";
    if (!rtl) {
      EXPECT_EQ(m.at("#s").x, d.x + px(60));
    }
    const GLAY_Fragment * f = glay_layout_result_fragment(m.l.result);
    while (glay_fragment_child_count(f) && (!glay_fragment_box(f) || glay_box_node(glay_fragment_box(f)) != m.page.el("#d"))) {
      f = glay_fragment_child(f, 0);
    }
    EXPECT_EQ(glay_unit_to_px(glay_fragment_size(f).inline_size), 80) << rtl;
    EXPECT_EQ(glay_unit_to_px(glay_fragment_overflow(f).size.inline_size), 80) << rtl;
  }
}

// CSS Text 3, 8.2: where a mark that hangs stands. #s holds the mark alone, so its rectangle is the mark's.
static std::string hanging(const char * style) {
  return std::string("body{font:20px/20px Ahem} #d{width:200px} p{margin:0} #d{") + style + "}";
}

// `first` is the element's first formatted line and `last` its last: not those of each anonymous block box in it.
TEST(HangingPunctuation, AnAnonymousBlockThatHasNeitherLineOfItsElementHangsNothing) {
  const std::string opening = "<span id=s>(</span>ab", closing = "ab<span id=s>)</span>";
  const std::string first = hanging("hanging-punctuation:first"), last = hanging("hanging-punctuation:last;text-align:right");
  EXPECT_EQ(Measured("<div id=d>" + opening + "</div>", first).at("#s").x, px(-20));
  EXPECT_EQ(Measured("<div id=d><p>x</p>" + opening + "</div>", first).at("#s").x, px(0));
  // A block with no line in it comes before them all the same: the element then has no first formatted line (CSS Pseudo 4, 2.1.1).
  EXPECT_EQ(Measured("<div id=d><p></p>" + opening + "</div>", first).at("#s").x, px(0));
  EXPECT_EQ(Measured("<div id=d>" + opening + "<p>x</p></div>", first).at("#s").x, px(-20));
  EXPECT_EQ(Measured("<div id=d>" + closing + "</div>", last).at("#s").x, px(200));
  EXPECT_EQ(Measured("<div id=d>" + closing + "<p>x</p></div>", last).at("#s").x, px(180));
  EXPECT_EQ(Measured("<div id=d>" + closing + "<p></p></div>", last).at("#s").x, px(180));
  // Nor is a line before a block inside an inline box the element's last.
  EXPECT_EQ(Measured("<div id=d><span>" + closing + "<p>x</p></span></div>", last).at("#s").x, px(180));
  EXPECT_EQ(Measured("<div id=d><span><p>x</p></span>" + opening + "</div>", first).at("#s").x, px(0));
  EXPECT_EQ(Measured("<div id=d><p>x</p>" + closing + "</div>", last).at("#s").x, px(200));
  // A block that is itself a child has lines of its own to be first and last.
  EXPECT_EQ(Measured("<div id=d><p>x</p><p>" + opening + "</p></div>", first).at("#s").x, px(-20));
  EXPECT_EQ(Measured("<div id=d><p>" + closing + "</p><p>x</p></div>", last).at("#s").x, px(200));
}

// White space that collapses away, and what takes no room in the line, is not between a mark and the line's edge.
TEST(HangingPunctuation, CollapsedSpaceAndBoxesOutOfFlowAreNotBetweenTheMarkAndTheEdge) {
  const std::string first = hanging("hanging-punctuation:first"), last = hanging("hanging-punctuation:last;text-align:right");
  const std::string out = "<b style='position:absolute'>y</b>", floated = "<b style='float:left;width:30px;height:20px'></b>";
  EXPECT_EQ(Measured("<div id=d>\n  <span id=s>(</span>ab\n</div>", first).at("#s").x, px(-20));
  EXPECT_EQ(Measured("<div id=d>ab<span id=s>)</span>\n  </div>", last).at("#s").x, px(200));
  EXPECT_EQ(Measured("<div id=d>ab<span id=s>)</span> <br></div>", last).at("#s").x, px(200));
  EXPECT_EQ(Measured("<div id=d>" + out + "<span id=s>(</span>ab</div>", first).at("#s").x, px(-20));
  EXPECT_EQ(Measured("<div id=d>ab<span id=s>)</span>" + out + "</div>", last).at("#s").x, px(200));
  EXPECT_EQ(Measured("<div id=d>ab<span id=s>)</span> " + out + "</div>", last).at("#s").x, px(200));
  EXPECT_EQ(Measured("<div id=d>" + floated + "<span id=s>(</span>ab</div>", first).at("#s").x, px(10));
  EXPECT_EQ(Measured("<div id=d>ab<span id=s>)</span>" + floated + "</div>", last).at("#s").x, px(200));
  // An atomic box is content: the mark beside it is not at the edge.
  EXPECT_EQ(Measured("<div id=d>ab<span id=s>)</span><b style='display:inline-block;width:20px'></b></div>", last).at("#s").x,
      px(160));
  // Padding between the mark and the edge holds it in; a margin does too.
  EXPECT_EQ(Measured("<div id=d>ab<span><span id=s>)</span></span></div>", last + "#d>span{padding-right:5px}").at("#s").x,
      px(175));
  EXPECT_EQ(Measured("<div id=d>ab<span><span id=s>)</span></span></div>", last + "#d>span{margin-right:5px}").at("#s").x,
      px(175));
}

// It hangs into the indent, and justification fills the line with what does not hang.
TEST(HangingPunctuation, AgreesWithTheIndentAndJustification) {
  EXPECT_EQ(Measured("<div id=d><span id=s>(</span>ab</div>", hanging("hanging-punctuation:first;text-indent:40px")).at("#s").x,
      px(20));
  const Measured m("<div id=d>XX <span id=t>XX</span><span id=s>.</span> XXXXXXXXXX</div>",
      hanging("hanging-punctuation:force-end;text-align:justify"));
  EXPECT_EQ(m.at("#t").x, px(160));
  EXPECT_EQ(m.at("#s").x, px(200));
}

// css-text-3 8.2: what hangs without condition is in neither intrinsic size; what hangs conditionally is in the max-content
// size and not in the min-content one.
TEST(HangingPunctuation, IntrinsicSizes) {
  const std::string body = "<div id=d>XXX. XX,</div>";
  auto width = [&](const char * style, const char * size) {
    return Measured(body, hanging(style) + "#d{width:" + size + "}").at("#d").w;
  };
  EXPECT_EQ(width("", "min-content"), px(80));
  EXPECT_EQ(width("", "max-content"), px(160));
  EXPECT_EQ(width("hanging-punctuation:force-end", "min-content"), px(60));
  EXPECT_EQ(width("hanging-punctuation:force-end", "max-content"), px(140));
  EXPECT_EQ(width("hanging-punctuation:allow-end", "min-content"), px(60));
  EXPECT_EQ(width("hanging-punctuation:allow-end", "max-content"), px(160));
  EXPECT_EQ(Measured(body, hanging("hanging-punctuation:allow-end") + "#d{width:min-content}").at("#d").h, px(40));
}

// What fits because its stop hangs is not text that overflows, and in a right-to-left line the start edge is the right one.
TEST(HangingPunctuation, EllipsisAndRightToLeft) {
  EXPECT_EQ(Measured("<div id=d>XXXXX<span id=s>.</span></div>",
                hanging("hanging-punctuation:force-end;width:100px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis"))
                .at("#s")
                .x,
      px(100));
  const Measured m("<div id=d><span id=s>(</span>ab</div>",
      hanging("hanging-punctuation:first;direction:rtl;unicode-bidi:bidi-override"));
  EXPECT_EQ(m.at("#s").x, px(200));
}

// Where a mark stands is all that changes: the line's text, which a selection copies, is what it was.
TEST(HangingPunctuation, TheTextOfTheLineIsUnchanged) {
  auto text = [](const char * style) {
    Measured m("<div id=d>(ab.)</div>", hanging(style));
    const GLAY_Fragment * f = glay_layout_result_fragment(m.l.result);
    GLAY_LineText line = {};
    while (f && !glay_fragment_line_text(f, &line)) {
      f = glay_fragment_child_count(f) ? glay_fragment_child(f, 0) : nullptr;
    }
    return std::string(line.text ? line.text : "", line.length);
  };
  EXPECT_EQ(text(""), "(ab.)");
  EXPECT_EQ(text("hanging-punctuation:first last force-end"), "(ab.)");
}

// What applies to text and CSS sets per element is each inline box's own.
TEST(TextRules, EachInlineBoxAndTheFirstLineHaveTheirOwn) {
  // 100px: "aaaaaaaa" is 160px and breaks only where a box's word-break or overflow-wrap say.
  const std::string long_word = "<div id=d style='width:100px'><span id=s>aaaaaaaa</span></div>";
  EXPECT_EQ(Measured(long_word, "").at("#d").h, px(20));
  EXPECT_EQ(Measured(long_word, "span{word-break:break-all}").at("#d").h, px(40));
  EXPECT_EQ(Measured(long_word, "span{overflow-wrap:anywhere}").at("#d").h, px(40));
  EXPECT_EQ(Measured(long_word, "span{line-break:anywhere}").at("#d").h, px(40));
  // tab-size: a number counts the block's spaces.
  const std::string tab = "<div id=d style='white-space:pre'><span id=s>a\tb</span></div>";
  EXPECT_EQ(Measured(tab, "").at("#s").w, px(180));
  EXPECT_EQ(Measured(tab, "span{tab-size:2}").at("#s").w, px(60));
  EXPECT_EQ(Measured(tab, "span{tab-size:100px}").at("#s").w, px(120));
  // text-justify, on the justified lines of a box.
  const std::string just = "<div id=d style='width:110px;text-align:justify'><span id=s>\xE6\x97\xA5\xE6\x97\xA5 \xE6\x97\xA5\xE6\x97\xA5 </span>x</div>";
  EXPECT_EQ(Measured(just, "span{text-justify:none}").at("#d").h, px(40));
  // display:contents: a box of its own where its rules differ.
  EXPECT_EQ(Measured("<div id=d style='width:100px'><i style='display:contents'>aaaaaaaa</i></div>",
                "i{word-break:break-all}")
                .at("#d")
                .h,
      px(40));
}

// The properties of white space, wrapping, breaking and emphasis marks do not apply to a ::first-line: both pinned
// browsers leave them out, and web-platform-tests asks it of `word-break`. The line has the element's.
TEST(FirstLine, WhiteSpaceAndBreakingAreTheElementsOnTheLine) {
  const std::string lines = "<div id=d style='width:100px'>aaaaaaaa aaaaaaaa</div>";
  for (const char * d : {"color:red", "word-break:break-all", "overflow-wrap:anywhere", "line-break:anywhere", "all:initial;font:inherit"}) {
    EXPECT_EQ(Measured(lines, std::string("#d::first-line{") + d + "}").at("#d").h, px(40)) << d;
  }
  EXPECT_EQ(Measured(lines, "#d{word-break:break-all}").at("#d").h, px(80)) << "the control: the element's applies";
  const std::string spaces = "<div id=d style='width:160px'>aa    bb cc</div>";
  EXPECT_EQ(Measured(spaces, "").at("#d").h, px(20));
  EXPECT_EQ(Measured(spaces, "#d::first-line{white-space-collapse:preserve}").at("#d").h, px(20));
  EXPECT_EQ(Measured(spaces, "#d{white-space-collapse:preserve}").at("#d").h, px(40)) << "the control";
  const std::string words = "<div id=d style='width:100px'>aaaa bbbb</div>";
  EXPECT_EQ(Measured(words, "#d::first-line{text-wrap-mode:nowrap}").at("#d").h, px(40));
  EXPECT_EQ(Measured(words, "#d::first-line{white-space:pre}").at("#d").h, px(40)) << "nor through the shorthand";
  EXPECT_EQ(Measured(words, "#d{text-wrap-mode:nowrap}").at("#d").h, px(20)) << "the control";
}

// CSS Text 4, text-group-align: every line box of a block formatting context under it is padded by the shortest room
// left on any of them, on the side it names, and `text-align` works in what is left. (Padding a line's left side is
// refused: TextGroupAlign.PaddingALinesLeftSideIsRefused.)
TEST(TextGroupAlign, TheLinesOfTheFormattingContextAreAlignedTogether) {
  // 200px: "aaaa" (80px) and "aa" (40px), so the shortest room is 120px.
  const std::string body = "<div id=d><p id=a><span id=s>aaaa</span></p><p><span id=t>aa</span></p></div>";
  auto at = [&](const std::string & style, const char * id) {
    return Measured(body, "p{margin:0}" + style).at(id);
  };
  EXPECT_EQ(at("p{text-align:right}", "#t").x, px(160));
  EXPECT_EQ(at("#d{text-group-align:start}p{text-align:right}", "#t").x, px(40));
  EXPECT_EQ(at("#d{text-group-align:left}p{text-align:right}", "#t").x, px(40));
  EXPECT_EQ(at("#d{text-group-align:left}p{text-align:center}", "#s").x, 0);
  // The block boxes are as they were.
  EXPECT_EQ(at("#d{text-group-align:start}", "#a"), R(0, 0, 200, 20));
  // A box that begins a formatting context of its own is skipped, for the room and for the padding.
  const std::string skipped = "<div id=d><p><span id=s>aaaa</span></p><p class=f><span id=t>aaaaaaaa</span></p></div>";
  const std::string end = "p{margin:0;text-align:right} #d{text-group-align:start}";
  EXPECT_EQ(Measured(skipped, end).at("#s").x, px(80));
  EXPECT_EQ(Measured(skipped, end + ".f{display:flow-root}").at("#s").x, 0);
  EXPECT_EQ(Measured(skipped, end + ".f{display:flow-root}").at("#t").x, px(40));
  // Not inherited, and the nearest box that has it governs its lines; the outer's room counts them.
  const std::string nested = "<div id=d><p><span id=s>aa</span></p><div id=i><p><span id=t>aaaaaa</span></p></div></div>";
  EXPECT_EQ(Measured(nested, end).at("#s").x, px(80));
  EXPECT_EQ(Measured(nested, end + "#i{text-group-align:left}").at("#s").x, px(80));
  EXPECT_EQ(Measured(nested, end + "#d{text-group-align:none}#i{text-group-align:left}").at("#t").x, 0);
  EXPECT_EQ(Measured(nested, end + "#d{text-group-align:none}#i{text-group-align:left}").at("#s").x, px(160));
  // A block's own lines and its anonymous block's are one group.
  const std::string mixed = "<div id=d><span id=s>aa</span><p>aaaaaa</p></div>";
  EXPECT_EQ(Measured(mixed, end + "#d{text-align:right}").at("#s").x, px(80));
  // In a right-to-left block, `end` pads the right.
  EXPECT_EQ(Measured(body, "p{margin:0;text-align:left} #d{text-group-align:end;direction:rtl}").at("#s").x, 0);
  // A line that overflows leaves no room.
  EXPECT_EQ(Measured("<div id=d><p>aaaaaaaaaaaaaaa</p><p><span id=t>aa</span></p></div>", end).at("#t").x, px(160));
}

// The group's room is found again at each layout: a change of one line's text moves the others, and laying out again
// without one gives the same.
TEST(TextGroupAlign, AChangedLineMovesTheGroup) {
  Page p("<div id=d><p><span id=s>aa</span></p><p><span id=t>aaaa</span></p></div>",
      std::string(kAhem) + "div{width:200px} p{margin:0;text-align:right} #d{text-group-align:start} #t.w{font-size:40px}");
  TextContext cx(p);
  for (int i = 0; i < 2; i++) {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(l.at(p.el("#s")).x, px(40));
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#t"), nullptr, nullptr, "class", "w", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change change{p.el("#t"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#s")).x, px(120));
}

// Padding on a line's left (top) side moves the line's glyphs, boxes and atomic inlines with its box.
TEST(TextGroupAlign, PaddingALinesLeftSide) {
  const struct {
    const char * style;
    Rect text;
  } cases[] = {
      {"#d{text-group-align:end}", R(160, 0, 40, 20)},
      {"#d{text-group-align:center}", R(80, 0, 40, 20)},
      {"#d{text-group-align:right}", R(160, 0, 40, 20)},
      {"#d{text-group-align:start;direction:rtl}", R(160, 0, 40, 20)},
      {"#d{text-group-align:start} p{unicode-bidi:plaintext}", R(0, 0, 40, 20)},
  };
  for (const auto & k : cases) {
    Page p("<div id=d><p><span id=t>aa</span></p></div>", std::string(kAhem) + "#d{width:200px} p{margin:0}" + k.style);
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.style << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#t")), k.text) << k.style;
  }
  Page p("<div id=d><p><span id=t>aa</span><span id=a></span></p><p>aaaaaa</p></div>",
      std::string(kAhem) + "#d{width:200px;text-group-align:end} p{margin:0} #a{display:inline-block;width:10px;height:10px}");
  TextContext cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.at(p.el("#t")), R(80, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")), R(120, 6, 10, 10));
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
// half-leading and the previous line's, and past twice its half-leading h the line grows by the rest, R - 2h for R of
// marks (a negative h included), on the marks' side, the "appropriate side(s)" the section leaves open. Within that
// (5px to 15px of half-leading) the line keeps its height; with none, 2px, 4.5px or -5px of it, it is 30px. In a
// paragraph with inline boxes too.
TEST(Refusals, EmphasisMarksGrowTheLinePastTwiceTheHalfLeading) {
  const struct {
    const char * line_height;
    int32_t height;
  } cases[] = {{"20px", 30}, {"40px", 40}, {"50px", 50}, {"39px", 39}, {"30px", 30}, {"29px", 30}, {"24px", 30}, {"10px", 30}};
  for (const auto & k : cases) {
    Page p("<div id=d>X</div>", std::string(kAhem) + "div{text-emphasis-style:dot;line-height:" + k.line_height + "}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.line_height << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#d")).h, px(k.height)) << k.line_height;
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

// CSS Text Decoration 4, #text-emphasis-position-property: in vertical-rl and vertical-lr the right or left keyword gives
// the marks' side, not over or under. A column of 20px line height grows by the 10px of the marks on that side, so the
// base stands 10px further in when they are on the left than when they are on the right.
TEST(Refusals, EmphasisSideInVerticalTextIsRightOrLeft) {
  const struct {
    const char * mode;
    const char * position;
    int32_t x;
  } cases[] = {{"vertical-rl", "under right", -20}, {"vertical-rl", "over left", -10}, {"vertical-rl", "under", -20},
      {"vertical-lr", "under right", 0}, {"vertical-lr", "over left", 10}};
  for (const auto & k : cases) {
    Page p("<div id=d><span id=s>X</span></div>", std::string(kAhem) + "div{writing-mode:" + k.mode +
        ";text-emphasis-style:dot;line-height:20px;text-emphasis-position:" + k.position + "}");
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(l.at(p.el("#s")).x, px(k.x)) << k.mode << " " << k.position;
  }
}

// `word-break: keep-hangul` (css-text-4 6.1) keeps a line from ending between Hangul syllables, and only there.
TEST(WordBreak, KeepHangulKeepsAHangulWordWhole) {
  const std::string body = "<div id=a>\xed\x85\x8c\xec\x8a\xa4\xed\x8a\xb8</div>";
  const std::string sheet = std::string(kAhem) + "div{width:5px;line-height:20px}";
  const Rect broken = Measured(body, sheet).at("#a");
  const Rect kept = Measured(body, sheet + "div{word-break:keep-hangul}").at("#a");
  EXPECT_EQ(broken.h, px(60));
  EXPECT_EQ(kept.h, px(20));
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

// The optical size of a font is its size in CSS px (CSS Fonts 4, "Optical sizing"), so the ratio chooses no other design of it.
TEST(TextProperties, TheOpticalSizeIsInCssPxAtAnyRatio) {
  static GLAY_Fonts variable;
  variable = *named_fonts();
  variable.match = [](void *, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) {
    static const GFNT_Face * face;
    face = pinned("RobotoExtremo-VF.subset.ttf");
    *out = GLAY_FontMatch{};
    out->faces = &face;
    out->count = face ? 1 : 0;
    return GLAY_OK;
  };
  for (double ratio : {1.0, 1.5, 2.0}) {
    const AtRatio at(ratio);
    const auto width = [](const char * more) {
      Page p("<div><span id=s>eeeeeeeeee</span></div>", std::string("body{font:20px/1 R} span{") + more + "}");
      TextContext cx(p, {}, false, &variable);
      Laid l;
      lay(cx, l);
      return l.at(p.el("#s")).w;
    };
    EXPECT_EQ(width(""), width("font-variation-settings:'opsz' 20")) << ratio;
    EXPECT_NE(width(""), width("font-variation-settings:'opsz' 40")) << "the axis is seen in the widths";
  }
}

// A used line height is a whole number of 1/64 device px, so that lines stand as far apart as they are high: a length to the nearest,
// a multiple of the font size down. The heights are those Chromium gives three lines at each ratio.
TEST(TextProperties, ALineHeightIsInWholeUnits) {
  const struct {
    double ratio;
    int32_t length, small, large;
  } rows[] = {{1, 3321, 3495, 3684}, {1.25, 4152, 4371, 4608}, {1.5, 4983, 5247, 5529}, {2, 6642, 6993, 7371}, {3, 9966, 10494, 11058}};
  for (const auto & row : rows) {
    const AtRatio at(row.ratio);
    for (const char * mode : {"horizontal-tb", "vertical-rl", "vertical-lr;text-orientation:upright", "sideways-lr"}) {
      SCOPED_TRACE(::testing::Message() << mode << " at " << row.ratio);
      const bool across = std::string(mode) != "horizontal-tb";
      Page p("<div id=a>X<br>X<br>X</div><div id=b>X<br>X<br>X</div><div id=c>X<br>X<br>X</div>",
          std::string("#a{font:10px/17.3px Ahem}#b{font:13.3px/1.37 Ahem}#c{font:16px/1.2 Ahem}div{writing-mode:") + mode + "}");
      TextContext cx(p);
      Laid l;
      lay(cx, l);
      const auto lines = [&](const char * id) { return across ? l.at(p.el(id)).w : l.at(p.el(id)).h; };
      EXPECT_EQ(lines("#a"), row.length);
      EXPECT_EQ(lines("#b"), row.small);
      EXPECT_EQ(lines("#c"), row.large);
    }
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

// Characters Ahem lacks and Lato has, whose Lato glyphs `salt` widens by 80 units (1.25px at 31.25px).
const char * const kSalted = "XX&#x11d;&#x11f;&#x121;&#x123;";

std::string salted_div(const char * id, const char * style) {
  return std::string("<div class=m id=") + id + " style=\"" + style + "\">" + kSalted + "</div>";
}

// The width of each of `ids` laid out on `p` with `fonts` (NULL: the named fonts), nothing refused.
std::vector<int32_t> widths(const Page & p, const std::vector<const char *> & ids, const GLAY_Fonts * fonts = nullptr) {
  std::vector<int32_t> out;
  TextContext cx(p, {}, false, fonts);
  Laid l;
  lay(cx, l);
  EXPECT_TRUE(cx.refused.features.empty()) << cx.all();
  for (const char * id : ids) {
    out.push_back(l.at(p.el(id)).w);
  }
  return out;
}

// The values apply to the faces of the family that defines them ("ignored if fallback occurs"): each face of a list takes
// its own family's. Lato's salt widens what Lato sets, first or second in the list, and Ahem's rule changes nothing that
// Lato sets; font-feature-settings still comes after on every face.
TEST(Alternates, EachFaceTakesItsOwnFamilys) {
  const std::string rules = "@font-feature-values Lato { @stylistic { lato: 1; } } "
                            "@font-feature-values Ahem { @stylistic { ahem: 1; } }";
  Page p(salted_div("plain", "font-family:Ahem, Lato") +
             salted_div("salt", "font-family:Ahem, Lato; font-feature-settings:'salt' 1") +
             salted_div("second", "font-family:Ahem, Lato; font-variant-alternates:stylistic(lato)") +
             salted_div("other", "font-family:Ahem, Lato; font-variant-alternates:stylistic(ahem)") +
             salted_div("off", "font-family:Ahem, Lato; font-variant-alternates:stylistic(lato); "
                               "font-feature-settings:'salt' 0") +
             salted_div("first", "font-family:Lato, Ahem; font-variant-alternates:stylistic(lato)") +
             salted_div("firstsalt", "font-family:Lato, Ahem; font-feature-settings:'salt' 1") +
             salted_div("firstother", "font-family:Lato, Ahem; font-variant-alternates:stylistic(ahem)") +
             salted_div("firstplain", "font-family:Lato, Ahem"),
      std::string(kLato) + rules);
  const std::vector<int32_t> w =
      widths(p, {"#plain", "#salt", "#second", "#other", "#off", "#first", "#firstsalt", "#firstother", "#firstplain"});
  ASSERT_NE(w[0], w[1]);
  ASSERT_NE(w[8], w[6]);
  EXPECT_EQ(w[2], w[1]) << "the second face takes its own family's";
  EXPECT_EQ(w[3], w[0]) << "and no other family's";
  EXPECT_EQ(w[4], w[0]);
  EXPECT_EQ(w[5], w[6]);
  EXPECT_EQ(w[7], w[8]);
}

// Families that have no face (Nothing, and the generic serif here) give nothing to a face of another, and are not refused
// for the values they define.
TEST(Alternates, AFamilyWithNoFaceGivesNone) {
  Page p(salted_div("a", "font-family:Nothing, serif, Lato; font-variant-alternates:stylistic(alt)") +
             salted_div("b", "font-family:Lato; font-feature-settings:'salt' 1") + salted_div("c", "font-family:Lato"),
      std::string(kLato) + "@font-feature-values Lato, Nothing { @stylistic { alt: 1; } }");
  const std::vector<int32_t> w = widths(p, {"#a", "#b", "#c"});
  ASSERT_NE(w[1], w[2]);
  EXPECT_EQ(w[0], w[1]);
}

// Tables that break the rule that a family's face is the same object alone and in a list: a new face for every query,
// and a list that holds only its first family's face.
GLAY_Result match_fresh(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static std::list<Face> faces;
  static std::list<std::array<const GFNT_Face *, 2>> lists;
  std::array<const GFNT_Face *, 2> found = {nullptr, nullptr};
  size_t n = 0;
  for (size_t i = 0; i < query->family_count && n < 2; i++) {
    const char * file = strcasecmp(query->families[i], "Ahem") == 0   ? "third_party/fonts/Ahem.ttf"
                        : strcasecmp(query->families[i], "Lato") == 0 ? "third_party/fonts/Lato-Medium.ttf"
                                                                      : nullptr;
    if (file) {
      Face & f = faces.emplace_back();
      EXPECT_EQ(gfnt_blob_create_file(file, nullptr, nullptr, &f.blob, nullptr), GFNT_OK);
      EXPECT_EQ(gfnt_face_load(f.blob, 0, nullptr, nullptr, &f.face, nullptr), GFNT_OK);
      found[n++] = f.face;
    }
  }
  lists.push_back(found);
  out->faces = n ? lists.back().data() : nullptr;
  out->variations = nullptr;
  out->count = n;
  return GLAY_OK;
}

GLAY_Result match_first_only(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) {
  GLAY_Result r = match_named(user, query, out, error);
  out->count = out->count > 1 ? 1 : out->count;
  return r;
}

const char * const kUnattributed = "font-variant-alternates: a face a family gives alone is not in its list's faces "
                                   "(GLAY_Fonts::match gives the same face object in both) (-)";

// Where a value would be lost that way it is refused, and the text is set without it; a value that selects nothing, and a
// list of one family (the one query), lose nothing.
TEST(Alternates, AValueNoFaceOfTheListCanBeGivenIsRefused) {
  static GLAY_Fonts fresh, first_only;
  fresh = *named_fonts();
  fresh.match = &match_fresh;
  first_only = *named_fonts();
  first_only.match = &match_first_only;
  const std::string rules = "@font-feature-values Lato { @stylistic { alt: 1; } }";
  for (const GLAY_Fonts * fonts : {&fresh, &first_only}) {
    SCOPED_TRACE(fonts == &fresh ? "new faces" : "first family only");
    Page p(salted_div("a", "font-family:Ahem, Lato; font-variant-alternates:stylistic(alt)") +
               salted_div("b", "font-family:Ahem, Lato"),
        std::string(kLato) + rules);
    TextContext cx(p, {}, false, fonts);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused_with(kUnattributed)) << cx.all();
    EXPECT_EQ(l.at(p.el("#a")).w, l.at(p.el("#b")).w);
    TextContext strict(p, {}, true, fonts);
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(strict.c, &env, &res, &e), GLAY_ERR_UNSUPPORTED) << (e.message ? e.message : "");
    glay_layout_result_unref(res);
  }
  Page p(salted_div("unnamed", "font-family:Ahem, Lato; font-variant-alternates:stylistic(nope)") +
             salted_div("one", "font-family:Lato; font-variant-alternates:stylistic(alt)") +
             salted_div("salt", "font-family:Lato; font-feature-settings:'salt' 1") + salted_div("plain", "font-family:Lato"),
      std::string(kLato) + rules);
  const std::vector<int32_t> w = widths(p, {"#one", "#salt", "#plain"}, &fresh);
  ASSERT_NE(w[1], w[2]);
  EXPECT_EQ(w[0], w[1]);
}

// A fallback provider's faces belong to no family the list names, so they take none, whether the list's faces take the
// same values or not; the list's own faces take theirs.
TEST(Alternates, AFallbackProviderTakesNone) {
  static GLAY_Fonts with_provider;
  with_provider = *named_fonts();
  with_provider.provider.font_for = [](void *, uint32_t, GFNT_Tag, GFNT_Tag, const GFNT_Face *) -> const GFNT_Face * {
    return pinned("Lato-Medium.ttf");
  };
  const std::string rules = "@font-feature-values Ahem, Lato { @stylistic { alt: 1; } }";
  Page p(salted_div("plain", "font-family:Ahem") +
             salted_div("provided", "font-family:Ahem; font-variant-alternates:stylistic(alt)") +
             salted_div("listed", "font-family:Lato; font-variant-alternates:stylistic(alt)") +
             salted_div("salt", "font-family:Lato; font-feature-settings:'salt' 1") + salted_div("lato", "font-family:Lato"),
      std::string(kLato) + rules);
  const std::vector<int32_t> w = widths(p, {"#plain", "#provided", "#listed", "#salt", "#lato"}, &with_provider);
  ASSERT_NE(w[3], w[4]);
  EXPECT_EQ(w[1], w[0]) << "the provider's face takes none of the list's";
  EXPECT_EQ(w[2], w[3]);
}

// A quoted `"serif"` is the name of a family, "to prevent confusion with the keywords of the same names" (CSS Fonts 4), and is asked
// for apart from the generic family.
TEST(FontFamily, AQueryTellsAGenericFamilyFromAFamilyOfItsName) {
  static std::vector<std::string> asked;
  asked.clear();
  static GLAY_Fonts asking;
  asking = *named_fonts();
  asking.match = [](void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) -> GLAY_Result {
    std::string s;
    for (size_t i = 0; i < query->family_count; i++) {
      s += std::string(i ? ", " : "") + (query->family_named[i] ? "name " : "generic ") + query->families[i];
    }
    asked.push_back(s);
    return match_named(user, query, out, error);
  };
  Page p("<div style='font-family:serif, Ahem'>X</div><div style='font-family:\"serif\", Ahem'>X</div>"
         "<div style='font-family:Ahem'>X</div><div style='font-family:No Such, Ahem'>X</div>", "");
  TextContext cx(p, {}, false, &asking);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  for (const char * want : {"generic serif, name Ahem", "name serif, name Ahem", "name Ahem", "name No Such, name Ahem"}) {
    EXPECT_EQ(std::count(asked.begin(), asked.end(), want), 1) << want;
  }
}

// `font-synthesis-style: oblique-only` keeps an oblique from standing for an italic, in the choice of a face and so in the query,
// and is the first line's own where a ::first-line has it.
TEST(FontFamily, AQuerySaysThatNoObliqueStandsForAnItalic) {
  static std::vector<std::pair<GFNT_Slant, bool>> asked;
  static GLAY_Fonts asking;
  asking = *named_fonts();
  asking.match = [](void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) -> GLAY_Result {
    asked.emplace_back(query->slant, query->italic_not_oblique);
    return match_named(user, query, out, error);
  };
  const struct {
    const char * css;
    GFNT_Slant slant;
    bool only;
  } cases[] = {
      {"#a{font-style:italic}", GFNT_SLANT_ITALIC, false},
      {"#a{font-style:italic;font-synthesis-style:none}", GFNT_SLANT_ITALIC, false},
      {"#a{font-style:italic;font-synthesis-style:oblique-only}", GFNT_SLANT_ITALIC, true},
      {"#a{font-style:oblique;font-synthesis-style:oblique-only}", GFNT_SLANT_OBLIQUE, false},
      {"#a{font-style:italic}#a::first-line{font-synthesis-style:oblique-only}", GFNT_SLANT_ITALIC, true},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(k.css);
    asked.clear();
    Page p("<div id=a>X</div>", std::string("div{font-family:Ahem}") + k.css);
    TextContext cx(p, {}, false, &asking);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_NE(std::find(asked.begin(), asked.end(), std::make_pair(k.slant, k.only)), asked.end());
  }
}

// The features of the rule that describes a face come before the style's own ("Feature and variation precedence"), for that
// face alone.
TEST(FaceFeatures, TheRulesComeBeforeTheStyles) {
  static GLAY_Fonts described;
  described = *named_fonts();
  described.match = [](void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) -> GLAY_Result {
    static const GFNT_ShapeFeature salt[] = {{GFNT_TAG('s', 'a', 'l', 't'), 1, 7, 9}};   // its range is not read
    static const GFNT_ShapeFeature * lists[2];
    static size_t counts[2];
    const GLAY_Result r = match_named(user, query, out, error);
    for (size_t i = 0; r == GLAY_OK && i < out->count && i < 2; i++) {
      const bool lato = out->faces[i] == pinned("Lato-Medium.ttf");
      lists[i] = lato ? salt : nullptr;
      counts[i] = lato;
    }
    out->features = lists;
    out->feature_counts = counts;
    return r;
  };
  Page p(salted_div("rule", "") + salted_div("off", "font-feature-settings:'salt' 0") +
             salted_div("other", "font-feature-settings:'kern' 1") + salted_div("alternates", "font-variant-alternates:stylistic(none)"),
      std::string(kLato) + "@font-feature-values Lato { @stylistic { none: 0; } }");
  const std::vector<int32_t> w = widths(p, {"#rule", "#off", "#other", "#alternates"}, &described);
  Page q(salted_div("salt", "font-feature-settings:'salt' 1") + salted_div("plain", ""), kLato);
  const std::vector<int32_t> v = widths(q, {"#salt", "#plain"});
  ASSERT_NE(v[0], v[1]);
  EXPECT_EQ(w[0], v[0]);
  EXPECT_EQ(w[1], v[1]);
  EXPECT_EQ(w[2], v[0]);
  EXPECT_EQ(w[3], v[1]);
}

// Where a match sets a face on its axes. An `opsz` of the rule stands before automatic optical sizing, as both browsers have it, and
// under the style's own settings; the axes a style does not set are the match's, normalized with those it does.
TEST(FaceAxes, TheRulesOpticalSizeStandsBeforeAutomaticSizing) {
  static const GFNT_Face * const face = pinned("RobotoExtremo-VF.subset.ttf");
  static std::vector<GFNT_F16Dot16> place;
  static std::vector<GFNT_F2Dot14> norm;
  static GFNT_Variation at;
  static bool fixed;
  size_t axes = 0;
  ASSERT_EQ(gfnt_face_axis_count(face, &axes, nullptr), GFNT_OK);
  auto set = [&](std::vector<std::pair<GFNT_Tag, int>> values) {
    place.assign(axes, 0);
    norm.assign(axes, 0);
    fixed = false;
    for (size_t i = 0; i < axes; i++) {
      GFNT_Axis axis;
      ASSERT_EQ(gfnt_face_axis_at(face, i, &axis, nullptr), GFNT_OK);
      place[i] = axis.def;
      for (const auto & v : values) {
        if (axis.tag == v.first) {
          place[i] = v.second * 65536;
          fixed = fixed || v.first == GFNT_TAG('o', 'p', 's', 'z');
        }
      }
    }
    ASSERT_EQ(gfnt_face_normalize(face, place.data(), axes, norm.data(), axes, nullptr), GFNT_OK);
    at = GFNT_Variation{};
    at.coords = norm.data();
    at.count = axes;
  };
  static GLAY_Fonts described;
  described = *named_fonts();
  described.match = [](void *, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) -> GLAY_Result {
    static const GFNT_Variation * variations[1];
    static const GFNT_F16Dot16 * places[1];
    variations[0] = &at;
    places[0] = place.data();
    out->faces = &face;
    out->variations = variations;
    out->count = 1;
    out->axes = places;
    out->optical_size_set = &fixed;
    return GLAY_OK;
  };
  auto width = [&](const char * style) {
    Page p(std::string("<div class=m id=a style=\"") + style + "\">Reee</div>", ".m{width:max-content;font:20px X}");
    return widths(p, {"#a"}, &described)[0];
  };
  const GFNT_Tag opsz = GFNT_TAG('o', 'p', 's', 'z'), wght = GFNT_TAG('w', 'g', 'h', 't');
  ASSERT_NO_FATAL_FAILURE(set({}));
  const int32_t at20 = width(""), at144 = width("font-variation-settings:'opsz' 144"), at8 = width("font-variation-settings:'opsz' 8");
  const int32_t heavy = width("font-variation-settings:'wght' 900");
  ASSERT_NE(at20, at144);
  ASSERT_NE(at8, at144);
  ASSERT_NE(at20, heavy);
  ASSERT_NO_FATAL_FAILURE(set({{opsz, 144}}));
  EXPECT_EQ(width(""), at144);
  EXPECT_EQ(width("font-variation-settings:'opsz' 8"), at8);
  ASSERT_NO_FATAL_FAILURE(set({{wght, 900}}));
  EXPECT_EQ(width(""), heavy);
  norm.assign(axes, 0); // the place says where the other axes are, and the normalized form is not mixed with it
  EXPECT_EQ(width(""), heavy);
}

// A generic family takes no values ("These values never apply to generic font families"), even a rule written for a
// family of its name; the quoted family "cursive" is a family name, and takes the rule's.
TEST(Alternates, AGenericFamilyTakesNone) {
  Page p(salted_div("plain", "font-family:cursive") +
             salted_div("generic", "font-family:cursive; font-variant-alternates:stylistic(alt)") +
             salted_div("named", "font-family:'cursive'; font-variant-alternates:stylistic(alt)") +
             salted_div("salt", "font-family:cursive; font-feature-settings:'salt' 1"),
      std::string(kLato) + "@font-feature-values \"cursive\" { @stylistic { alt: 1; } }");
  const std::vector<int32_t> w = widths(p, {"#plain", "#generic", "#named", "#salt"});
  ASSERT_NE(w[3], w[0]);
  EXPECT_EQ(w[1], w[0]);
  EXPECT_EQ(w[2], w[3]);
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
  GLAY_TextAlternates al = {alternates, n, nullptr, nullptr};
  const GLAY_FontMatch match{};
  ASSERT_EQ(glay__text_span(&props, style, nullptr, &al, lang, &match, &ts, &store, &e),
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

// `text-box-trim` on an inline box (CSS Inline 3, 6.1) trims its content area to its `text-box-edge` on the sides it
// names: block-start is line-over but where the flow's lines face the other way (`vertical-lr`), and the line's height is
// not changed. Lato at 31.25px: its ascent of 30.84px and descent of 6.66px are 31px and 7px on whole
// pixels, and its cap height is 22.39px.
TEST(TextBoxTrim, AnInlineBoxTrimsItsContentArea) {
  const struct {
    const char * sheet;
    Rect box;
  } cases[] = {
      {"", {0, 64, 1308, 2432}},
      {"#s{text-box:trim-start cap alphabetic}", {0, 612, 1308, 1884}},
      {"#s{text-box:trim-end cap alphabetic}", {0, 64, 1308, 1984}},
      {"#s{text-box:trim-both ex alphabetic}", {0, 1032, 1308, 1016}},
      {"#s{text-box:trim-both cap alphabetic;padding:2px 0;border-top:solid 1px}", {0, 420, 1308, 1756}},
  };
  for (const auto & k : cases) {
    Page p("<div id=a><span id=s>X</span>X</div>", std::string(kLato) + k.sheet);
    TextContext cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.all();
    EXPECT_EQ(l.at(p.el("#s")), k.box) << k.sheet;
  }
}

// The first ::first-letter fragment below `f`, its border box's physical offset from `f` added to `at`.
const GLAY_Fragment * first_letter_below(const GLAY_Fragment * f, int32_t ox, int32_t oy, Rect * at) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  GLAY_LogicalSize own = glay_fragment_size(f);
  const bool row = glay_flow_inline_is_horizontal(flow);
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalRect lr{};
    lr.offset = glay_fragment_child_offset(f, i);
    lr.size = glay_fragment_size_in(k, flow);
    GLAY_PhysicalRect pr{};
    bool clamped = false;
    EXPECT_EQ(glay_logical_to_physical(flow, row ? own.inline_size : own.block_size, row ? own.block_size : own.inline_size, &lr, &pr,
                  &clamped),
        GLAY_OK);
    Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_pseudo(b) == GLAY_PSEUDO_FIRST_LETTER) {
      *at = r;
      return k;
    }
    if (const GLAY_Fragment * found = first_letter_below(k, r.x, r.y, at)) {
      return found;
    }
  }
  return nullptr;
}

// CSS Inline 3, Sizing the Initial Letter Box: an automatic content box is sized to fit "the glyph outlines of all the glyphs
// it contains", so it has no side bearings: its glyph's outline starts where it does, which is at the line's start, on the
// right in a right-to-left line, and inside its padding, and its pen that much before it. The bearings are read from the
// pinned face's own outlines.
TEST(InitialLetterKern, TheGlyphsOutlineStartsAtTheLinesStart) {
  struct Case {
    const char * sheet;
    bool rtl;
    double left, right; // its padding
  } cases[] = {
      {"", false, 0, 0},
      {"#a::first-letter{padding-left:3px}", false, 3, 0},
      {"#a{direction:rtl}", true, 0, 0},
      {"#a{direction:rtl} #a::first-letter{padding-right:3px;padding-left:1px}", true, 1, 3},
  };
  for (const char * letter : {"H", "O", "J", "A", "E"}) {
    for (const Case & k : cases) {
      Page p(std::string("<div id=a>") + letter + "ambur gefon stiv hamburg hamburg</div>",
          std::string("body{margin:0;font:20px/40px Lato} #a{width:300px} #a::first-letter{initial-letter:2} ") + k.sheet);
      TextContext cx(p);
      Laid laid;
      lay(cx, laid);
      Rect at{0, 0, 0, 0};
      const GLAY_Fragment * f = first_letter_below(glay_layout_result_fragment(laid.result), 0, 0, &at);
      ASSERT_NE(f, nullptr) << letter << k.sheet;
      const char * text = nullptr;
      size_t n = 0;
      const GLAYINLINE_Line * line = glay__inline_fragment_letter(f, &text, &n);
      ASSERT_NE(line, nullptr) << letter << k.sheet;
      ASSERT_EQ(line->run_count, 1u);
      ASSERT_EQ(line->runs[0].glyph_count, 1u);
      const GLAYINLINE_LineRun & run = line->runs[0];
      GFNT_Outline * outline = nullptr;
      ASSERT_EQ(gfnt_face_glyph_outline(run.face, run.glyphs[0].glyph, run.variation, nullptr, &outline, nullptr), GFNT_OK);
      GFNT_Box box;
      ASSERT_EQ(gfnt_outline_bounds(outline, &box), GFNT_OK);
      gfnt_outline_destroy(outline);
      int32_t advance = 0;
      ASSERT_EQ(gfnt_face_glyph_advance(run.face, run.glyphs[0].glyph, run.variation, &advance, nullptr), GFNT_OK);
      uint16_t units = 0;
      ASSERT_EQ(gfnt_face_units_per_em(run.face, &units, nullptr), GFNT_OK);
      // The side bearings, px: the outline's distances from the pen and from the end of the advance.
      const double left = box.x_min / 64.0 * run.size / units, right = (advance - box.x_max / 64.0) * run.size / units;
      EXPECT_NEAR((k.rtl ? px(300) - at.x - at.w : at.x) / 64.0, 0, 1.5 / 64) << letter << k.sheet;
      EXPECT_NEAR(at.w / 64.0, k.left + (box.x_max - box.x_min) / 64.0 * run.size / units + k.right, 2.0 / 64) << letter << k.sheet;
      double x = 0, y = 0;
      ASSERT_TRUE(glay_text_letter_origin(f, &x, &y));
      EXPECT_NEAR(x + run.pos, k.left - left, 1.5 / 64) << letter << k.sheet;
      if (std::string(letter) == "H" || std::string(letter) == "E") {
        EXPECT_GT(left, 0.5) << letter << ": a letter with no bearing could not show it";
        EXPECT_GT(right, 0.5) << letter;
      }
    }
  }
}

// The letter spacing after it is outside its box: before the text beside a raised letter, and suppressed after a sunken one
// (Inline Flow Layout), whose content between its own letters keeps it.
TEST(InitialLetterKern, TheSpacingAfterItIsNotInItsBox) {
  double at[2][2], wide[2][2];
  for (int raised = 0; raised < 2; raised++) {
    for (int spaced = 0; spaced < 2; spaced++) {
      Page p("<div id=a><span id=s>HH</span><span id=t>amb</span></div>",
          std::string("body{margin:0;font:20px/40px Lato} #a{width:500px} #s{initial-letter:2") + (raised ? " 1" : "") +
              (spaced ? ";letter-spacing:10px}" : "}"));
      TextContext cx(p);
      Laid laid;
      lay(cx, laid);
      wide[raised][spaced] = laid.at(p.el("#s")).w / 64.0;
      at[raised][spaced] = laid.at(p.el("#t")).x / 64.0;
    }
    EXPECT_NEAR(wide[raised][1] - wide[raised][0], 10, 0.05);
    EXPECT_NEAR(at[raised][0], wide[raised][0], 0.05);
  }
  EXPECT_NEAR(at[0][1] - at[0][0], 10, 0.05);
  EXPECT_NEAR(at[1][1] - at[1][0], 20, 0.05);
}

// Each line of a letter too long for one is a box of its own outlines, from the line's start; or from where the line's
// alignment puts it, without the bearings the line was broken with.
TEST(InitialLetterKern, EachLineOfALetterOfSeveralIsItsOutlines) {
  for (const char * sheet : {"", "#s{box-decoration-break:clone}", "#a{text-align:right}", "#a{text-align:center}"}) {
    Page p("<div id=a><span id=s>HH HH</span></div>",
        std::string("body{margin:0;font:20px/40px Lato} #a{width:150px} #s{initial-letter:2}") + sheet);
    TextContext cx(p);
    Laid laid;
    lay(cx, laid);
    const std::vector<Rect> & pieces = laid.rects[p.el("#s")];
    ASSERT_EQ(pieces.size(), 2u) << sheet;
    // (Two H's advances at the letter's 75.71px, less a bearing of 6.70px on each side.)
    const double wide = pieces[1].w / 64.0, free = 150 - wide, at = strstr(sheet, "right") ? free : strstr(sheet, "center") ? free / 2 : 0;
    EXPECT_GT(wide, 80) << sheet;
    EXPECT_NEAR(pieces[0].w / 64.0, wide, 0.05) << sheet;
    EXPECT_NEAR(pieces[0].x / 64.0, at, 0.05) << sheet;
    EXPECT_NEAR(pieces[1].x / 64.0, at, 0.05) << sheet;
  }
}
