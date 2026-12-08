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

// markup's font-metric callbacks answered from the caller's fonts (font_metrics.h, design.md §12, "Font-relative
// lengths"), and the refusal of a style that holds an assumed value.
//
// Ahem's metrics are the web-platform-tests' own: every glyph (U+0030 and U+6C34 among them) is a 1em square, the
// ascent is 0.8em and the descent 0.2em with no line gap, and the OS/2 table (version 3) gives an x-height and a
// cap height of 0.8em. The two other faces are Ghoti.io Font's generated OS/2 fixtures (tests/data/fonts, its
// tools/fixtures/make_fixtures.py, LGPL-3.0-only): `os2-v1.ttf` is an OS/2 version 1 table, which has no sxHeight
// or sCapHeight field, and `os2-v2.ttf` a version 2 one with sxHeight 520 and sCapHeight 720 in a 1000-unit em; both
// have an hhea ascent of 800, a descent of 200 and no line gap, and map only space, A and B.

#include "test_helpers.h"

#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/font/metrics.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>

namespace {

// ---- the faces ----

struct Loaded {
  GFNT_Blob * blob = nullptr;
  GFNT_Face * face = nullptr;
  explicit Loaded(const char * path) {
    if (gfnt_blob_create_file(path, nullptr, nullptr, &blob, nullptr) != GFNT_OK ||
        gfnt_face_load(blob, 0, nullptr, nullptr, &face, nullptr) != GFNT_OK) {
      ADD_FAILURE() << "The test font " << path << " cannot be loaded";
      face = nullptr;
    }
  }
  ~Loaded() {
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
  Loaded(const Loaded &) = delete;
  Loaded & operator=(const Loaded &) = delete;
};

const GFNT_Face * os2_v1() {
  static Loaded f("tests/data/fonts/os2-v1.ttf");
  return f.face;
}

const GFNT_Face * os2_v2() {
  static Loaded f("tests/data/fonts/os2-v2.ttf");
  return f.face;
}

// A table that matches every query with one face (`user`).
GLAY_Result match_one(void * user, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * faces[1];
  faces[0] = static_cast<const GFNT_Face *>(user);
  out->faces = faces;
  out->variations = nullptr;
  out->count = faces[0] ? 1 : 0;
  return GLAY_OK;
}

GLAY_Fonts one_face(const GFNT_Face * face) {
  GLAY_Fonts t{};
  t.size = sizeof t;
  t.match = &match_one;
  t.user = const_cast<GFNT_Face *>(face);
  return t;
}

const GLAY_Fonts * v1_fonts() {
  static GLAY_Fonts t = one_face(os2_v1());
  return &t;
}

const GLAY_Fonts * v2_fonts() {
  static GLAY_Fonts t = one_face(os2_v2());
  return &t;
}

// A table whose match fails.
GLAY_Result match_fails(void *, const GFNT_FontQuery *, GLAY_FontMatch *, GLAY_Error * error) {
  if (error) {
    error->result = GLAY_ERR_LIMIT;
    error->message = "the table's own limit";
    error->field = "fonts";
  }
  return GLAY_ERR_LIMIT;
}

// ---- reading ----

// A computed length of `sel`'s style, in px; NaN if it is not one.
double computed(Page & p, const char * sel, const char * property) {
  GMARK_CSS_Computed_Style * s = nullptr;
  EXPECT_EQ(gmark_cssom_document_computed_style(p.doc, gmark_css_markup_handle(p.el(sel)), nullptr, 0, &s), GMARK_CSS_OK);
  if (!s) {
    return NAN;
  }
  const GMARK_CSS_Value * v =
      gmark_css_computed_root(s, gmark_css_registry_find_property(registry(), property, std::strlen(property)));
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  double out = v && v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_PX ? v->number : NAN;
  gmark_css_computed_free(s);
  return out;
}

unsigned assumed(const Page & p, const char * sel) {
  return glay_font_metrics_assumed(p.metrics, sel ? static_cast<const void *>(p.el(sel)) : nullptr);
}

unsigned fell_back(const Page & p, const char * sel) {
  return glay_font_metrics_fell_back(p.metrics, sel ? static_cast<const void *>(p.el(sel)) : nullptr);
}

// The block boxes' physical border boxes, by node (horizontal-tb pages only: a child's logical offset is physical).
void walk(const GLAY_Fragment * f, int32_t ox, int32_t oy, std::map<const void *, Rect> & out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
    GLAY_LogicalSize z = glay_fragment_size(k);
    Rect r{ox + glay_unit_to_raw(o.inline_offset), oy + glay_unit_to_raw(o.block_offset), glay_unit_to_raw(z.inline_size),
        glay_unit_to_raw(z.block_size)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out[glay_box_node(b)] = r;
    }
    walk(k, r.x, r.y, out);
  }
}

std::map<const void *, Rect> lay(Context & cx, GLAY_Result want = GLAY_OK, GLAY_Error * err = nullptr) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  std::map<const void *, Rect> out;
  GLAY_Environment env = viewport();
  GLAY_Result r = glay_context_layout(cx.c, &env, &res, &e);
  EXPECT_EQ(r, want) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (err) {
    *err = e;
  }
  if (r == GLAY_OK) {
    walk(glay_layout_result_fragment(res), 0, 0, out);
    glay_layout_result_unref(res);
  }
  return out;
}

constexpr unsigned EX = GLAY_FONT_METRIC_BIT(GLAY_FONT_METRIC_EX);
constexpr unsigned CH = GLAY_FONT_METRIC_BIT(GLAY_FONT_METRIC_CH);
constexpr unsigned CAP = GLAY_FONT_METRIC_BIT(GLAY_FONT_METRIC_CAP);
constexpr unsigned IC = GLAY_FONT_METRIC_BIT(GLAY_FONT_METRIC_IC);
constexpr unsigned LH = GLAY_FONT_METRIC_BIT(GLAY_FONT_METRIC_LH);

} // namespace

// ---- Ahem: every unit answered, as the pinned specifications define it ----

// CSS Values 4 §6.1.1: `ex` is the x-height and `cap` the cap height of the first available font (Ahem's OS/2
// sxHeight and sCapHeight, 0.8em), `ch` the advance of "0" and `ic` of U+6C34 (1em each), and `lh` the line height
// with `normal` from the first available font's metrics (ascent 0.8em + descent 0.2em + no gap). Nothing is assumed,
// so the strict form lays the page out.
TEST(FontMetrics, AhemAnswersEveryUnit) {
  Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div><div id=l></div>",
      "div{font:20px Ahem} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic} #l{line-height:normal;width:3lh}",
      false, false, glay_test_fonts(true));
  EXPECT_EQ(computed(p, "#x", "width"), 160.0);
  EXPECT_EQ(computed(p, "#c", "width"), 160.0);
  EXPECT_EQ(computed(p, "#h", "width"), 200.0);
  EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  EXPECT_EQ(computed(p, "#l", "width"), 60.0);
  for (const char * sel : {"#x", "#c", "#h", "#i", "#l"}) {
    EXPECT_EQ(assumed(p, sel), 0u) << sel;
    EXPECT_EQ(fell_back(p, sel), 0u) << sel;
  }
  Context cx(p);
  auto boxes = lay(cx);
  EXPECT_EQ(boxes[p.el("#x")].w, px(160));
  EXPECT_EQ(boxes[p.el("#c")].w, px(160));
  EXPECT_EQ(boxes[p.el("#h")].w, px(200));
  EXPECT_EQ(boxes[p.el("#i")].w, px(200));
  EXPECT_EQ(boxes[p.el("#l")].w, px(60));
}

// The root forms are the root's font's (CSS Values 4: "Equal to the value of the ex unit on the root element").
TEST(FontMetrics, AhemRootUnitsAreTheRootsFont) {
  Page p("<div id=t></div>", "html{font:10px Ahem} #t{font:20px Ahem;width:10rex;height:10rch}", false, false,
      glay_test_fonts(true));
  EXPECT_EQ(computed(p, "#t", "width"), 80.0);
  EXPECT_EQ(computed(p, "#t", "height"), 100.0);
  EXPECT_EQ(assumed(p, nullptr), 0u);
  Context cx(p);
  lay(cx);
}

// With no callbacks markup assumes CSS Values 4's values (0.5em for `ex`), and a context has no record to refuse by.
TEST(FontMetrics, WithoutTheCallbacksMarkupAssumes) {
  Page p("<div id=t></div>", "#t{font:20px Ahem;width:10ex}");
  EXPECT_EQ(p.metrics, nullptr);
  EXPECT_EQ(computed(p, "#t", "width"), 100.0);
  Context cx(p);
  lay(cx);
}

// ---- a face without the metrics ----

// OS/2 version 1 has no sxHeight: `ex` is declined, markup assumes 0.5em, and the decline is recorded. It has no
// sCapHeight either: `cap` is the ascent ("the font's ascent must be used"), the specification's value, recorded as a
// fallback and not as an assumption. It maps no "0" and no U+6C34: `ch` (0.5em) and `ic` (1em) are assumed. Its line
// metrics answer `lh`.
TEST(FontMetrics, AFaceWithoutSxHeight) {
  Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div><div id=l></div>",
      "div{font:20px Ahem} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic} #l{line-height:normal;width:3lh}",
      false, false, v1_fonts());
  ASSERT_NE(os2_v1(), nullptr);
  const GFNT_Os2 * os2 = nullptr;
  ASSERT_EQ(gfnt_face_os2(os2_v1(), &os2, nullptr), GFNT_OK);
  EXPECT_EQ(os2->version, 1);
  EXPECT_EQ(computed(p, "#x", "width"), 100.0);
  EXPECT_EQ(assumed(p, "#x"), EX);
  EXPECT_EQ(computed(p, "#c", "width"), 160.0);
  EXPECT_EQ(assumed(p, "#c"), 0u);
  EXPECT_EQ(fell_back(p, "#c"), CAP);
  EXPECT_EQ(computed(p, "#h", "width"), 100.0);
  EXPECT_EQ(assumed(p, "#h"), CH);
  EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  EXPECT_EQ(assumed(p, "#i"), IC);
  EXPECT_EQ(computed(p, "#l", "width"), 60.0);
  EXPECT_EQ(assumed(p, "#l"), 0u);
}

// An OS/2 version 2 face with its own x-height (0.52em) and cap height (0.72em): each unit reads its own field.
TEST(FontMetrics, XHeightAndCapHeightAreEachTheirOwn) {
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, v2_fonts());
  EXPECT_EQ(computed(p, "#x", "width"), 52.0);
  EXPECT_EQ(computed(p, "#c", "width"), 72.0);
  EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c") | fell_back(p, "#c"), 0u);
}

// ---- the heights measured from the glyphs ----

namespace {

uint16_t be16(const std::string & d, size_t at) {
  return static_cast<uint16_t>((static_cast<uint8_t>(d[at]) << 8) | static_cast<uint8_t>(d[at + 1]));
}

uint32_t be32(const std::string & d, size_t at) {
  return (static_cast<uint32_t>(be16(d, at)) << 16) | be16(d, at + 2);
}

void put16(std::string & d, size_t at, uint16_t v) {
  d[at] = static_cast<char>(v >> 8);
  d[at + 1] = static_cast<char>(v & 0xFF);
}

void put32(std::string & d, size_t at, uint32_t v) {
  put16(d, at, static_cast<uint16_t>(v >> 16));
  put16(d, at + 2, static_cast<uint16_t>(v & 0xFFFF));
}

// A font file's bytes, and the offset of a table in it (its directory record's offset in `record`).
std::string slurp(const char * path) {
  std::string out;
  if (FILE * f = std::fopen(path, "rb")) {
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
      out.append(buf, n);
    }
    std::fclose(f);
  }
  return out;
}

size_t table(const std::string & d, const char * tag, size_t * record = nullptr) {
  for (size_t i = 0, n = be16(d, 4); i < n; i++) {
    size_t r = 12 + 16 * i;
    if (d.compare(r, 4, tag) == 0) {
      if (record) {
        *record = r;
      }
      return be32(d, r + 8);
    }
  }
  ADD_FAILURE() << "no " << tag << " table";
  return 0;
}

// Recompute a table's checksum after an edit (OpenType's sum of big-endian 32-bit words, zero-padded).
void resum(std::string & d, const char * tag) {
  size_t r = 0;
  size_t off = table(d, tag, &r);
  size_t len = be32(d, r + 12);
  uint32_t sum = 0;
  for (size_t i = 0; i < len; i += 4) {
    uint32_t w = 0;
    for (size_t k = 0; k < 4; k++) {
      w = (w << 8) | (i + k < len ? static_cast<uint8_t>(d[off + i + k]) : 0u);
    }
    sum += w;
  }
  put32(d, r + 4, sum);
}

// A face loaded from bytes this test edited.
struct Edited {
  std::string bytes;
  GFNT_Blob * blob = nullptr;
  GFNT_Face * face = nullptr;
  GLAY_Fonts fonts{};
  explicit Edited(std::string b) : bytes(std::move(b)) {
    if (gfnt_blob_create_memory(bytes.data(), bytes.size(), GFNT_BLOB_BORROWED, nullptr, nullptr, &blob, nullptr) != GFNT_OK ||
        gfnt_face_load(blob, 0, nullptr, nullptr, &face, nullptr) != GFNT_OK) {
      ADD_FAILURE() << "the edited font does not load";
      face = nullptr;
    }
    fonts = one_face(face);
  }
  ~Edited() {
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
  Edited(const Edited &) = delete;
  Edited & operator=(const Edited &) = delete;
};

// os2-v1.ttf's cmap (format 4, both subtables share it) has three segments: U+0020 (glyph 1), U+0041-U+0042 (glyphs 2,
// 3) and the 0xFFFF terminator. Its glyphs, in a 1000-unit em: 2 and 3 run from 0 to 720, the unmapped 4 from 0 to 560,
// none below the baseline. `upper` and `lower` are given glyphs 2 and 4: one code each in the first two segments.
std::string v1_mapping(uint16_t upper, uint16_t lower) {
  std::string d = slurp("tests/data/fonts/os2-v1.ttf");
  size_t cmap = table(d, "cmap");
  size_t sub = cmap + be32(d, cmap + 4 + 4); // the first encoding record's subtable
  EXPECT_EQ(be16(d, sub), 4);
  EXPECT_EQ(be16(d, sub + 6), 6); // three segments
  size_t ends = sub + 14, starts = ends + 6 + 2, deltas = starts + 6;
  EXPECT_EQ(be16(d, ends + 2), 0x42);
  const uint16_t code[2] = {upper < lower ? upper : lower, upper < lower ? lower : upper};
  for (size_t i = 0; i < 2; i++) {
    uint16_t glyph = code[i] == upper ? 2 : 4;
    put16(d, ends + 2 * i, code[i]);
    put16(d, starts + 2 * i, code[i]);
    put16(d, deltas + 2 * i, static_cast<uint16_t>(glyph - code[i]));
  }
  resum(d, "cmap");
  return d;
}

std::string ahem_path() {
  const char * p = std::getenv("GLAY_AHEM");
  return p && *p ? p : "third_party/fonts/Ahem.ttf";
}

} // namespace

// Without sxHeight and sCapHeight, `ex` and `cap` are measured from the glyphs, by CSS Values 4's heuristic: the top of
// "o"'s bounding box (of "O"'s for `cap`) less how far it extends below the baseline. os2-v1 with "O" mapped to a glyph
// 720 units tall and "o" to one 560 tall: 0.56em and 0.72em, neither assumed nor fallen back on. The two codes are
// distinct glyphs so that reading one for the other is seen.
TEST(FontMetrics, WithoutTheFieldsTheHeightsAreTheGlyphs) {
  Edited f(v1_mapping('O', 'o'));
  uint32_t g = 0;
  ASSERT_EQ(gfnt_face_glyph_for_codepoint(f.face, 'O', &g, nullptr), GFNT_OK);
  EXPECT_EQ(g, 2u);
  ASSERT_EQ(gfnt_face_glyph_for_codepoint(f.face, 'o', &g, nullptr), GFNT_OK);
  EXPECT_EQ(g, 4u);
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, &f.fonts);
  EXPECT_DOUBLE_EQ(computed(p, "#x", "width"), 56.0);
  EXPECT_EQ(computed(p, "#c", "width"), 72.0);
  EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c") | fell_back(p, "#c"), 0u);
  Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &f.fonts);
  auto boxes = lay(cx);
  EXPECT_EQ(boxes[p.el("#x")].w, px(56));
  EXPECT_EQ(boxes[p.el("#c")].w, px(72));
}

// A face that maps "o" and no "O" measures `ex` and falls back to the ascent for `cap` (0.8em), as one with neither
// field nor glyph does (AFaceWithoutSxHeight): "o" alone maps here to glyph 4, and "O" not at all.
TEST(FontMetrics, OnlyTheGlyphAFaceMapsIsMeasured) {
  Edited f(v1_mapping('P', 'o'));
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, &f.fonts);
  EXPECT_DOUBLE_EQ(computed(p, "#x", "width"), 56.0);
  EXPECT_EQ(assumed(p, "#x"), 0u);
  EXPECT_EQ(computed(p, "#c", "width"), 80.0);
  EXPECT_EQ(fell_back(p, "#c"), CAP);
}

// The overshoot: Ahem with its sxHeight and sCapHeight set to zero ("not set"). Its "o" and "O" are the 1em square,
// from 0.2em below the baseline to 0.8em above it, so each height is 0.8em - 0.2em = 0.6em, not the top's 0.8em.
TEST(FontMetrics, TheDepthBelowTheBaselineIsSubtracted) {
  std::string d = slurp(ahem_path().c_str());
  ASSERT_EQ(d.size(), 21768u);
  size_t os2 = table(d, "OS/2");
  ASSERT_GE(be16(d, os2), 2);
  ASSERT_EQ(be16(d, os2 + 86), 800); // sxHeight
  ASSERT_EQ(be16(d, os2 + 88), 800); // sCapHeight
  put16(d, os2 + 86, 0);
  put16(d, os2 + 88, 0);
  resum(d, "OS/2");
  Edited f(std::move(d));
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, &f.fonts);
  EXPECT_EQ(computed(p, "#x", "width"), 60.0);
  EXPECT_EQ(computed(p, "#c", "width"), 60.0);
  EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c") | fell_back(p, "#c"), 0u);
}

// The strict form refuses a style that holds an assumed value, by its unit, step `-`: the caller's fonts decide it.
TEST(FontMetrics, StrictRefusesAnAssumedValueByName) {
  Page p("<div id=t></div>", "#t{width:10ex}", false, false, v1_fonts());
  Context cx(p);
  GLAY_Error e{};
  lay(cx, GLAY_ERR_UNSUPPORTED, &e);
  EXPECT_STREQ(e.field, "ex units without the font's metric");
}

// The fallback of `cap` to the ascent is the specification's value, so it is not refused.
TEST(FontMetrics, TheAscentForCapIsNotRefused) {
  Page p("<div id=t></div>", "#t{width:10cap}", false, false, v1_fonts());
  Context cx(p);
  lay(cx);
}

// The reporting form names each unit once for its element, its pseudo-elements' styles included (markup asks those
// of the element), and lays the style out with the assumed value.
TEST(FontMetrics, ReportingNamesEachUnitOncePerElement) {
  Page p("<div id=t></div><div id=u></div>",
      "div{font:20px Ahem} #t{width:10ex;height:1ex;margin-top:1ch} #t::before{content:'';display:block;width:2ex}"
      " #u{width:10cap}",
      false, false, v1_fonts());
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, v1_fonts());
  auto boxes = lay(cx);
  std::multiset<std::string> got(cx.refused.features.begin(), cx.refused.features.end());
  EXPECT_EQ(got, (std::multiset<std::string>{"ex units without the font's metric (-)", "ch units without the font's metric (-)"}));
  for (const void * n : cx.refused.nodes) {
    EXPECT_EQ(n, p.el("#t"));
  }
  EXPECT_EQ(boxes[p.el("#t")].w, px(100));
  // The next layout reports them again, and only them.
  cx.refused = Refused{};
  lay(cx);
  EXPECT_EQ(cx.refused.features.size(), 2u);
}

// markup asks a pseudo-element's metrics of its originating element, so a unit only a ::before uses is refused on the
// element, with the pseudo-element named where it was found.
TEST(FontMetrics, APseudoElementsUnitIsTheElements) {
  Page p("<div id=t></div>", "#t{width:10px} #t::before{content:'';display:block;width:2ex}", false, false, v1_fonts());
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, v1_fonts());
  lay(cx);
  EXPECT_EQ(cx.refused.features, (std::vector<std::string>{"ex units without the font's metric (-)"}));
  ASSERT_EQ(cx.refused.nodes.size(), 1u);
  EXPECT_EQ(cx.refused.nodes[0], p.el("#t"));
  EXPECT_EQ(assumed(p, "#t"), EX);
}

// A root unit's metric is asked of the root's font with no element: recorded as the root's, refused once.
TEST(FontMetrics, ARootUnitIsRefusedOnce) {
  Page p("<div id=t></div><div id=u></div>", "#t,#u{width:10rex}", false, false, v1_fonts());
  EXPECT_EQ(computed(p, "#t", "width"), 80.0); // 0.5 of the initial 16px
  EXPECT_EQ(assumed(p, nullptr), EX);
  EXPECT_EQ(assumed(p, "#t"), 0u);
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, v1_fonts());
  lay(cx);
  EXPECT_EQ(cx.refused.features, (std::vector<std::string>{"rex units without the font's metric (-)"}));
}

// A style that comes to use an assumed value through a restyle is refused at the next layout.
TEST(FontMetrics, ARestyleIntoAnAssumedValueIsRefused) {
  Page p("<div id=t></div>", "#t{width:10px} #t.u{width:10ex}", false, false, v1_fonts());
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, v1_fonts());
  lay(cx);
  EXPECT_TRUE(cx.refused.features.empty());
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#t"), nullptr, nullptr, "class", "u", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{p.el("#t"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  auto boxes = lay(cx);
  EXPECT_EQ(cx.refused.features, (std::vector<std::string>{"ex units without the font's metric (-)"}));
  EXPECT_EQ(boxes[p.el("#t")].w, px(80));
}

// ---- what the callbacks decline ----

// `ch` set upright advances in the block axis, and `ic` in any vertical writing mode: font has no vmtx reader, so
// they are declined, and markup assumes 1em ("0.5em wide by 1em tall").
TEST(FontMetrics, AVerticalAdvanceIsDeclined) {
  Page p("<div id=h></div><div id=i></div><div id=s></div>",
      "div{font:20px Ahem;writing-mode:vertical-rl} #h{text-orientation:upright;width:10ch} #i{width:10ic}"
      " #s{width:10ch}",
      false, false, glay_test_fonts(true));
  EXPECT_EQ(computed(p, "#h", "width"), 200.0);
  EXPECT_EQ(assumed(p, "#h"), CH);
  EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  EXPECT_EQ(assumed(p, "#i"), IC);
  // "0" in a vertical writing mode that is not upright is set sideways: its horizontal advance.
  EXPECT_EQ(computed(p, "#s", "width"), 200.0);
  EXPECT_EQ(assumed(p, "#s"), 0u);
}

// A font that matches no face declines every metric.
TEST(FontMetrics, NoFaceDeclinesEveryMetric) {
  Page p("<div id=t></div>", "#t{font:20px serif;width:10ex;height:10cap;line-height:normal;min-width:1lh}", false, false,
      glay_test_fonts(false));
  EXPECT_EQ(computed(p, "#t", "width"), 100.0);
  EXPECT_EQ(computed(p, "#t", "height"), 160.0); // the cap height, then the ascent, assumed: 0.8em
  EXPECT_EQ(computed(p, "#t", "min-width"), 24.0); // markup's 1.2
  EXPECT_EQ(assumed(p, "#t"), EX | CAP | LH);
}

// A failure of the table's match declines the metric and is kept, and a context fails its layout with it.
TEST(FontMetrics, AFailureOfTheTableIsKept) {
  GLAY_Fonts failing{};
  failing.size = sizeof failing;
  failing.match = &match_fails;
  Page p("<div id=t></div>", "#t{width:10ex}", false, false, &failing);
  EXPECT_EQ(computed(p, "#t", "width"), 80.0); // 0.5 of the initial 16px
  GLAY_Error e{};
  EXPECT_EQ(glay_font_metrics_status(p.metrics, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.message, "the table's own limit");
  Context cx(p);
  lay(cx, GLAY_ERR_LIMIT);
  glay_font_metrics_clear(p.metrics);
  EXPECT_EQ(glay_font_metrics_status(p.metrics, nullptr), GLAY_OK);
  EXPECT_EQ(assumed(p, "#t"), 0u);
}

// ---- the object ----

TEST(FontMetrics, TheEnvironmentIsFilledOnlyWhenItsUserIsFree) {
  GLAY_FontMetrics * m = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_font_metrics_create(nullptr, nullptr, &m, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "fonts");
  GLAY_Fonts bad{};
  EXPECT_EQ(glay_font_metrics_create(&bad, nullptr, &m, &e), GLAY_ERR_INVALID);
  ASSERT_EQ(glay_font_metrics_create(glay_test_fonts(true), nullptr, &m, nullptr), GLAY_OK);
  GMARK_CSS_Environment env = gmark_css_environment_default();
  int other = 0;
  env.user = &other;
  EXPECT_EQ(glay_font_metrics_environment(m, &env, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "user");
  EXPECT_EQ(env.font_metric, nullptr);
  env.user = nullptr;
  env.size = offsetof(GMARK_CSS_Environment, font_metric);
  EXPECT_EQ(glay_font_metrics_environment(m, &env, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "size");
  env = gmark_css_environment_default();
  ASSERT_EQ(glay_font_metrics_environment(m, &env, nullptr), GLAY_OK);
  EXPECT_EQ(env.user, m);
  EXPECT_NE(env.font_metric, nullptr);
  EXPECT_NE(env.normal_line_height, nullptr);
  EXPECT_EQ(glay_font_metrics_environment(m, &env, nullptr), GLAY_OK); // its own user again
  EXPECT_EQ(glay_font_metrics_assumed(nullptr, nullptr), 0u);
  EXPECT_EQ(glay_font_metrics_status(nullptr, nullptr), GLAY_ERR_INVALID);
  glay_font_metrics_destroy(m);
  glay_font_metrics_destroy(nullptr);
}

TEST(FontMetrics, FeatureNames) {
  EXPECT_STREQ(glay_font_metric_feature(GLAY_FONT_METRIC_EX, false), "ex units without the font's metric");
  EXPECT_STREQ(glay_font_metric_feature(GLAY_FONT_METRIC_CH, false), "ch units without the font's metric");
  EXPECT_STREQ(glay_font_metric_feature(GLAY_FONT_METRIC_CAP, false), "cap units without the font's metric");
  EXPECT_STREQ(glay_font_metric_feature(GLAY_FONT_METRIC_IC, false), "ic units without the font's metric");
  EXPECT_STREQ(glay_font_metric_feature(GLAY_FONT_METRIC_LH, false), "lh units without the font's metric");
  EXPECT_STREQ(glay_font_metric_feature(GLAY_FONT_METRIC_IC, true), "ric units without the font's metric");
  EXPECT_EQ(glay_font_metric_feature(GLAY_FONT_METRIC_COUNT, false), nullptr);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
