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
// lengths"), and the refusal of a style that holds a value markup marked as made from an assumed metric.
//
// Ahem's metrics are the web-platform-tests' own: every glyph (U+0030 and U+6C34 among them) is a 1em square, the
// ascent is 0.8em and the descent 0.2em with no line gap, and the OS/2 table (version 3) gives an x-height and a
// cap height of 0.8em. The two other faces are Ghoti.io Font's generated OS/2 fixtures (tests/data/fonts, its
// tools/fixtures/make_fixtures.py, LGPL-3.0-only): `os2-v1.ttf` is an OS/2 version 1 table, which has no sxHeight
// or sCapHeight field, and `os2-v2.ttf` a version 2 one with sxHeight 520 and sCapHeight 720 in a 1000-unit em; both
// have an hhea ascent of 800, a descent of 200 and no line gap, and map only space, A and B. `math.ttf`, the same
// project's MATH fixture, has a MATH table whose scriptPercentScaleDown is 70 and scriptScriptPercentScaleDown 50.

#include "test_helpers.h"

#include <ghoti.io/font/blob.h>
#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/shape.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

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

const GFNT_Face * math_face() {
  static Loaded f("tests/data/fonts/math.ttf");
  return f.face;
}

const GLAY_Fonts * math_fonts() {
  static GLAY_Fonts t = one_face(math_face());
  return &t;
}

const GLAY_Fonts * v1_fonts() {
  static GLAY_Fonts t = one_face(os2_v1());
  return &t;
}

// A table that matches no face.
const GLAY_Fonts * no_fonts() {
  static GLAY_Fonts t = one_face(nullptr);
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

// markup's marks of assumed metrics on the style of `sel` (or of its pseudo-element): bits of GMARK_CSS_Assumed_Metric.
uint32_t assumed(Page & p, const char * sel, const char * pseudo = nullptr) {
  GMARK_CSS_Computed_Style * s = nullptr;
  EXPECT_EQ(gmark_cssom_document_computed_style(p.doc, gmark_css_markup_handle(p.el(sel)), pseudo,
                pseudo ? std::strlen(pseudo) : 0, &s),
      GMARK_CSS_OK);
  EXPECT_NE(s, nullptr) << sel;
  uint32_t out = gmark_css_computed_assumed_any(s);
  gmark_css_computed_free(s);
  return out;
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

constexpr uint32_t EX = GMARK_CSS_ASSUMED_EX;
constexpr uint32_t CAP = GMARK_CSS_ASSUMED_CAP;
constexpr uint32_t LH = GMARK_CSS_ASSUMED_LH;
constexpr uint32_t REX = GMARK_CSS_ASSUMED_REX;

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
  }
  Context cx(p);
  auto boxes = lay(cx);
  EXPECT_EQ(boxes[p.el("#x")].w, px(160));
  EXPECT_EQ(boxes[p.el("#c")].w, px(160));
  EXPECT_EQ(boxes[p.el("#h")].w, px(200));
  EXPECT_EQ(boxes[p.el("#i")].w, px(200));
  EXPECT_EQ(boxes[p.el("#l")].w, px(60));
}

// CSS Fonts 5, `size-adjust`: "all metrics associated with this font" are scaled, `ex` and `ch` with them, and the line and the
// letters; the computed font size, and `em`, are not. Half of Ahem, at 20px.
TEST(FontMetrics, AFacesMultiplierIsInEveryMetricAndNotInTheSize) {
  static GFNT_Blob * blob = nullptr;
  static GFNT_Face * face = nullptr;
  GFNT_FaceDescriptors d{};
  d.has_size_adjust = true;
  d.size_adjust = 0x8000;
  ASSERT_EQ(gfnt_blob_create_file("third_party/fonts/Ahem.ttf", nullptr, nullptr, &blob, nullptr), GFNT_OK);
  ASSERT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &face, nullptr), GFNT_OK);
  static GLAY_Fonts half = one_face(face);
  {
    Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div><div id=l></div><div id=e></div>"
           "<div id=t>XXXX</div><div id=f>XXXX</div>",
        "div{font:20px Ahem} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic} #l{line-height:normal;width:3lh}"
        "#e{width:10em} #t,#f{width:max-content} #f{float:left;line-height:1}",
        false, false, &half);
    EXPECT_EQ(computed(p, "#x", "width"), 80.0);
    EXPECT_EQ(computed(p, "#c", "width"), 80.0);
    EXPECT_EQ(computed(p, "#h", "width"), 100.0);
    EXPECT_EQ(computed(p, "#i", "width"), 100.0);
    EXPECT_EQ(computed(p, "#l", "width"), 30.0);
    EXPECT_EQ(computed(p, "#e", "width"), 200.0);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &half);
    auto boxes = lay(cx);
    EXPECT_EQ(boxes[p.el("#t")].w, px(40));
    EXPECT_EQ(boxes[p.el("#t")].h, px(10));
    EXPECT_EQ(boxes[p.el("#f")].h, px(20)); // a number is of the font size
  }
  gfnt_face_free(face);
  gfnt_blob_destroy(blob);
}

// CSS Fonts 5, `font-size-adjust`: the property changes the used size of a font and not the computed one, so `em` stays and the
// units read from the font follow, whatever metric it is matched by; the line of `normal` and the letters too. Both browsers do
// (Chromium 159, Firefox 162). Ahem at 20px: ex and cap 0.8em, ch and ic 1em.
TEST(FontMetrics, TheSizeAdjustmentIsInEveryMetricAndNotInTheEm) {
  const struct {
    const char * value;
    double factor;
  } cases[] = {{"none", 1}, {"1.6", 2}, {"ex-height 0.4", 0.5}, {"cap-height 1.6", 2}, {"ch-width 0.5", 0.5}, {"ic-width 2", 2},
      {"ic-height 2", 2}, {"from-font", 1}, {"calc(0.8 + 0.8)", 2}, {"0", 0}};
  for (const auto & c : cases) {
    SCOPED_TRACE(c.value);
    Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div><div id=l></div><div id=e></div><div id=n></div>"
           "<div id=u></div><div id=t>XXXX</div><div id=r></div><div id=o>&nbsp;</div>",
        std::string("html{font:20px Ahem;line-height:normal;font-size-adjust:") + c.value + "}"
        "body{margin:0} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic} #l{width:3lh} #e{width:10em}"
        "#n{line-height:1;width:3lh} #u{writing-mode:vertical-rl;text-orientation:upright;height:10ch} #t{width:max-content}"
        "#r{font-size-adjust:none;width:10rex;height:10rcap;max-width:10rch;max-height:10ric;margin-top:3rlh}",
        false, false, glay_test_fonts(true));
    EXPECT_NEAR(computed(p, "#x", "width"), 160 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#c", "width"), 160 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#h", "width"), 200 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#i", "width"), 200 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#u", "height"), 200 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#l", "width"), 60 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#e", "width"), 200, 1e-9);
    EXPECT_NEAR(computed(p, "#n", "width"), 60, 1e-9); // a number is of the font size
    EXPECT_NEAR(computed(p, "#r", "width"), 160 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#r", "height"), 160 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#r", "max-width"), 200 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#r", "max-height"), 200 * c.factor, 1e-9);
    EXPECT_NEAR(computed(p, "#r", "margin-top"), 60 * c.factor, 1e-9);
    EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c") | assumed(p, "#h") | assumed(p, "#i") | assumed(p, "#l"), 0u);
    Context cx(p);
    auto boxes = lay(cx);
    EXPECT_EQ(boxes[p.el("#t")].w, px(80 * c.factor));
    EXPECT_EQ(boxes[p.el("#t")].h, px(20 * c.factor)); // 1lh
  }
}

// What stands in for a metric the face lacks: the ascent for `cap` and the 0.5em for `ex` follow the used size, as in both browsers;
// the 1em for `ic` does not, as in both; nor does the 0.5em for `ch`, where they differ and the specification has half an em.
TEST(FontMetrics, TheSizeAdjustmentIsInTheAssumedExAndInNoAssumedAdvance) {
  Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div>",
      "div{font:20px Ahem;font-size-adjust:1} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic}", false, false, v1_fonts());
  EXPECT_NEAR(computed(p, "#x", "width"), 200.0, 1e-9);
  EXPECT_NEAR(computed(p, "#c", "width"), 320.0, 1e-9);
  EXPECT_NEAR(computed(p, "#h", "width"), 100.0, 1e-9);
  EXPECT_NEAR(computed(p, "#i", "width"), 200.0, 1e-9);
}

// Each face has a size of its own: `ch` and `ic` are from the second face of the list, the first that maps them, so at that face's
// size. The first's x-height is 0.52em and the second's (Ahem's) 0.8em.
TEST(FontMetrics, AnAdvanceIsTakenAtTheSizeOfTheFaceThatHasIt) {
  static Loaded ahem("third_party/fonts/Ahem.ttf");
  static const GFNT_Face * faces[2] = {os2_v2(), ahem.face};
  GLAY_Fonts two{};
  two.size = sizeof two;
  two.user = faces;
  two.match = [](void * user, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) {
    out->faces = static_cast<const GFNT_Face **>(user);
    out->variations = nullptr;
    out->count = 2;
    return GLAY_OK;
  };
  const struct {
    const char * value;
    double ex, ch; // of 20px
  } cases[] = {{"1.04", 1.04, 1.04 / 0.8}, {"from-font", 0.52, 0.52 / 0.8}};
  for (const auto & c : cases) {
    Page p("<div id=x></div><div id=h></div><div id=i></div>",
        std::string("div{font:20px Ahem;font-size-adjust:") + c.value + "} #x{width:10ex} #h{width:10ch} #i{width:10ic}", false, false, &two);
    EXPECT_NEAR(computed(p, "#x", "width"), 200 * c.ex, 1e-9) << c.value;
    EXPECT_NEAR(computed(p, "#h", "width"), 200 * c.ch, 1e-9) << c.value;
    EXPECT_NEAR(computed(p, "#i", "width"), 200 * c.ch, 1e-9) << c.value;
  }
}

// CSS Fonts 5: under a number of `font-size-adjust` a rule's `size-adjust` has no effect; the metric that is matched has it in it.
// `from-font` is the scaled face's own metric, so the rule's multiple is all there is.
TEST(FontMetrics, AFacesMultiplierHasNoEffectUnderASizeAdjustment) {
  for (const uint32_t multiple : {0x8000u, 0x20000u}) {
    GFNT_Blob * blob = nullptr;
    GFNT_Face * face = nullptr;
    GFNT_FaceDescriptors d{};
    d.has_size_adjust = true;
    d.size_adjust = multiple;
    ASSERT_EQ(gfnt_blob_create_file("third_party/fonts/Ahem.ttf", nullptr, nullptr, &blob, nullptr), GFNT_OK);
    ASSERT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &face, nullptr), GFNT_OK);
    {
      const GLAY_Fonts fonts = one_face(face);
      Page p("<div id=x></div><div id=h></div><div id=l></div><div id=f></div>",
          "div{font:20px Ahem;line-height:normal;font-size-adjust:1.6} #x{width:10ex} #h{width:10ch} #l{width:3lh}"
          "#f{font-size-adjust:from-font;width:10ex}", false, false, &fonts);
      EXPECT_NEAR(computed(p, "#x", "width"), 320.0, 1e-9);
      EXPECT_NEAR(computed(p, "#h", "width"), 400.0, 1e-9);
      EXPECT_NEAR(computed(p, "#l", "width"), 120.0, 1e-9);
      EXPECT_NEAR(computed(p, "#f", "width"), 160.0 * multiple / 65536.0, 1e-9);
    }
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
}

// The values assumed for a face that lacks the metrics, under a `size-adjust` of 50%: `ex` is half of what it was, as both browsers
// have it, and `ch` and `ic` are not. The ascent, which is `cap` here, is the face's and is scaled.
TEST(FontMetrics, AFacesMultiplierIsInTheAssumedExAndInNoAssumedAdvance) {
  static GFNT_Blob * blob = nullptr;
  static GFNT_Face * face = nullptr;
  GFNT_FaceDescriptors d{};
  d.has_size_adjust = true;
  d.size_adjust = 0x8000;
  ASSERT_EQ(gfnt_blob_create_file("tests/data/fonts/os2-v1.ttf", nullptr, nullptr, &blob, nullptr), GFNT_OK);
  ASSERT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &face, nullptr), GFNT_OK);
  static GLAY_Fonts half = one_face(face);
  {
    Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div>",
        "div{font:20px Ahem} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic}", false, false, &half);
    EXPECT_EQ(computed(p, "#x", "width"), 50.0);
    EXPECT_EQ(computed(p, "#c", "width"), 80.0);
    EXPECT_EQ(computed(p, "#h", "width"), 100.0);
    EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  }
  gfnt_face_free(face);
  gfnt_blob_destroy(blob);
}

// CSS Fonts 4, the first available font: "the first font for which the character U+0020 (space) is not excluded by a
// 'unicode-range' descriptor". The first face is Ahem for the letters alone; the second, Ahem at half the size, has the space, so
// `ex`, a normal line and the strut are its own, and the letters are the first's.
TEST(FontMetrics, TheFirstAvailableFontHasTheSpaceInItsRange) {
  static GFNT_Blob * blob = nullptr;
  static GFNT_Face * faces[2] = {nullptr, nullptr};
  const GFNT_CodeRange letters[] = {{'A', 'Z'}};
  GFNT_FaceDescriptors d{};
  ASSERT_EQ(gfnt_blob_create_file("third_party/fonts/Ahem.ttf", nullptr, nullptr, &blob, nullptr), GFNT_OK);
  d.ranges = letters;
  d.range_count = 1;
  ASSERT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &faces[0], nullptr), GFNT_OK);
  d = GFNT_FaceDescriptors{};
  d.has_size_adjust = true;
  d.size_adjust = 0x8000;
  ASSERT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &faces[1], nullptr), GFNT_OK);
  static GLAY_Fonts two{};
  two.size = sizeof two;
  two.user = faces;
  two.match = [](void * user, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) {
    out->faces = static_cast<const GFNT_Face * const *>(user);
    out->count = 2;
    return GLAY_OK;
  };
  {
    Page p("<div id=x></div><div id=l></div><div id=t>XX</div>",
        "div{font:20px Ahem} #x{width:10ex} #l{line-height:normal;width:3lh} #t{width:max-content}", false, false, &two);
    EXPECT_EQ(computed(p, "#x", "width"), 80.0);
    EXPECT_EQ(computed(p, "#l", "width"), 30.0);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &two);
    auto boxes = lay(cx);
    EXPECT_EQ(boxes[p.el("#t")].w, px(40));
  }
  gfnt_face_free(faces[0]);
  gfnt_face_free(faces[1]);
  gfnt_blob_destroy(blob);
}

// The line height and the ascent are of metrics on whole device pixels at the environment's ratio, as text laid out in the
// face has them (design.md §12, "Font metrics on device pixels"): 9.84px and 2.46px at 12.3px.
TEST(FontMetrics, LineMetricsAreOnDevicePixels) {
  Page p("<div id=t></div>", "#t{font:12.3px Ahem}", false, false, glay_test_fonts(true));
  GMARK_CSS_Computed_Style * s = nullptr;
  ASSERT_EQ(gmark_cssom_document_computed_style(p.doc, gmark_css_markup_handle(p.el("#t")), nullptr, 0, &s), GMARK_CSS_OK);
  GMARK_CSS_Font_Query q{};
  q.family = gmark_css_computed_root(s, gmark_css_registry_find_property(registry(), "font-family", 11));
  q.size_px = 12.3;
  q.weight = 400;
  q.width_percent = 100;
  struct Row { double ratio, ascent, lh; };
  for (const Row & row : {Row{1, 10, 12}, Row{2, 10, 12.5}, Row{0, 10, 12}}) {
    GLAY_FontMetrics * m = nullptr;
    ASSERT_EQ(glay_font_metrics_create(glay_test_fonts(true), nullptr, &m, nullptr), GLAY_OK);
    GMARK_CSS_Environment env = gmark_css_environment_default();
    env.device_pixel_ratio = row.ratio;
    ASSERT_EQ(glay_font_metrics_environment(m, &env, nullptr), GLAY_OK);
    double got = 0;
    ASSERT_TRUE(env.normal_line_height(env.user, &q, &got));
    EXPECT_NEAR(got, row.lh, 1e-9) << row.ratio;
    ASSERT_TRUE(env.font_metric(env.user, &q, GMARK_CSS_METRIC_ASCENT, &got));
    EXPECT_NEAR(got, row.ascent, 1e-9) << row.ratio;
    glay_font_metrics_destroy(m);
  }
  gmark_css_computed_free(s);
}

// The root forms are the root's font's (CSS Values 4: "Equal to the value of the ex unit on the root element").
TEST(FontMetrics, AhemRootUnitsAreTheRootsFont) {
  Page p("<div id=t></div>", "html{font:10px Ahem} #t{font:20px Ahem;width:10rex;height:10rch}", false, false,
      glay_test_fonts(true));
  EXPECT_EQ(computed(p, "#t", "width"), 80.0);
  EXPECT_EQ(computed(p, "#t", "height"), 100.0);
  EXPECT_EQ(assumed(p, "#t"), 0u);
  Context cx(p);
  lay(cx);
}

// With no callbacks markup assumes CSS Values 4's values (0.5em for `ex`) and marks the value, which a context
// refuses without the object as with it.
TEST(FontMetrics, WithoutTheCallbacksMarkupAssumes) {
  Page p("<div id=t></div>", "#t{font:20px Ahem;width:10ex}");
  EXPECT_EQ(p.metrics, nullptr);
  EXPECT_EQ(computed(p, "#t", "width"), 100.0);
  EXPECT_EQ(assumed(p, "#t"), EX);
  Context cx(p);
  GLAY_Error e{};
  lay(cx, GLAY_ERR_UNSUPPORTED, &e);
  EXPECT_STREQ(e.field, "ex units without the font's metric");
}

// ---- a face without the metrics ----

// OS/2 version 1 has no sxHeight and no sCapHeight, and this face has no "x", "o" or "H" to measure, no "0" and no U+6C34. Each
// unit has the value CSS Values 4 (6.1.1) gives for that: `ex` 0.5em, `cap` the ascent, `ch` 0.5em, or 1em where "0" would be set
// upright, and `ic` 1em. They are answers of the face, so nothing is marked, and a strict layout takes them. The line metrics
// answer `lh`.
TEST(FontMetrics, AFaceWithoutSxHeight) {
  Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div><div id=l></div>"
         "<div id=u></div><div id=m></div><div id=s></div><div id=j></div>",
      "div{font:20px Ahem} #x{width:10ex} #c{width:10cap} #h{width:10ch} #i{width:10ic} #l{line-height:normal;width:3lh}"
      " #u,#m,#s,#j{writing-mode:vertical-rl;width:10ch} #u,#j{text-orientation:upright} #s{text-orientation:sideways} #j{width:10ic}",
      false, false, v1_fonts());
  ASSERT_NE(os2_v1(), nullptr);
  const GFNT_Os2 * os2 = nullptr;
  ASSERT_EQ(gfnt_face_os2(os2_v1(), &os2, nullptr), GFNT_OK);
  EXPECT_EQ(os2->version, 1);
  EXPECT_EQ(computed(p, "#x", "width"), 100.0);
  EXPECT_EQ(computed(p, "#c", "width"), 160.0);
  EXPECT_EQ(computed(p, "#h", "width"), 100.0);
  EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  EXPECT_EQ(computed(p, "#l", "width"), 60.0);
  EXPECT_EQ(computed(p, "#u", "width"), 200.0);
  EXPECT_EQ(computed(p, "#m", "width"), 100.0);
  EXPECT_EQ(computed(p, "#s", "width"), 100.0);
  EXPECT_EQ(computed(p, "#j", "width"), 200.0);
  for (const char * sel : {"#x", "#c", "#h", "#i", "#l", "#u", "#m", "#s", "#j"}) {
    EXPECT_EQ(assumed(p, sel), 0u) << sel;
  }
  Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, v1_fonts());
  auto boxes = lay(cx);
  EXPECT_EQ(boxes[p.el("#x")].w, px(100));
}

// The root's units are answered by the root's face in the same way.
TEST(FontMetrics, AFaceWithoutTheMetricsAnswersTheRootUnits) {
  Page p("<div id=x></div><div id=c></div><div id=h></div><div id=i></div>",
      "html{font:20px Ahem} div{font-size:10px} #x{width:10rex} #c{width:10rcap} #h{width:10rch} #i{width:10ric}", false, false,
      v1_fonts());
  EXPECT_EQ(computed(p, "#x", "width"), 100.0);
  EXPECT_EQ(computed(p, "#c", "width"), 160.0);
  EXPECT_EQ(computed(p, "#h", "width"), 100.0);
  EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c") | assumed(p, "#h") | assumed(p, "#i"), 0u);
}

// An OS/2 version 2 face with its own x-height (0.52em) and cap height (0.72em): each unit reads its own field.
TEST(FontMetrics, XHeightAndCapHeightAreEachTheirOwn) {
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, v2_fonts());
  EXPECT_EQ(computed(p, "#x", "width"), 52.0);
  EXPECT_EQ(computed(p, "#c", "width"), 72.0);
  EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c"), 0u);
}

// The face asked for is the one text is set in: `italic` asks for italic, and `oblique` for oblique, with its angle
// only where it has one (CSS Fonts 4: a bare `oblique` leaves the angle to the user agent). A table that answers each
// slant with a different face: roman os2-v1 (no x-height, so `ex` is 0.5em), italic os2-v2 (0.52em), oblique Ahem
// (0.8em).
std::vector<std::pair<bool, double>> g_obliques; // the oblique queries' angle, where one was given

GLAY_Result match_by_slant(void *, const GFNT_FontQuery * q, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * faces[1];
  faces[0] = q->slant == GFNT_SLANT_ITALIC ? os2_v2() : q->slant == GFNT_SLANT_OBLIQUE ? glay_test_ahem() : os2_v1();
  if (q->slant == GFNT_SLANT_OBLIQUE) {
    g_obliques.emplace_back(q->oblique_angle_set, q->oblique_angle / 65536.0);
  }
  out->faces = faces;
  out->variations = nullptr;
  out->count = 1;
  return GLAY_OK;
}

TEST(FontMetrics, TheSlantIsTheOneTextIsSetIn) {
  GLAY_Fonts fonts{};
  fonts.size = sizeof fonts;
  fonts.match = &match_by_slant;
  g_obliques.clear();
  Page p("<div id=n></div><div id=i></div><div id=o></div><div id=a></div>",
      "div{font:100px Ahem;width:1ex} #i{font-style:italic} #o{font-style:oblique} #a{font-style:oblique 20deg}", false,
      false, &fonts);
  EXPECT_EQ(computed(p, "#n", "width"), 50.0);
  EXPECT_EQ(assumed(p, "#n"), 0u);
  EXPECT_EQ(computed(p, "#i", "width"), 52.0);
  EXPECT_EQ(computed(p, "#o", "width"), 80.0);
  EXPECT_EQ(computed(p, "#a", "width"), 80.0);
  EXPECT_EQ(assumed(p, "#i") | assumed(p, "#o") | assumed(p, "#a"), 0u);
  std::set<std::pair<bool, double>> got(g_obliques.begin(), g_obliques.end());
  EXPECT_EQ(got, (std::set<std::pair<bool, double>>{{false, 0.0}, {true, 20.0}}));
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

// `d` with one more table, `body`, whose tag it has not got.
std::string with_table(const std::string & d, const std::string & tag, std::string body) {
  const size_t n = be16(d, 4), dir = 12 + 16 * n;
  size_t at = 12;
  while (at < dir && d.compare(at, 4, tag) < 0) {
    at += 16;
  }
  std::string out = d.substr(0, at) + tag + std::string(12, '\0') + d.substr(at);
  put16(out, 4, static_cast<uint16_t>(n + 1));
  for (size_t r = 12; r < dir + 16; r += 16) {
    if (r != at) {
      put32(out, r + 8, be32(out, r + 8) + 16);
    }
  }
  out.resize((out.size() + 3) / 4 * 4);
  put32(out, at + 8, static_cast<uint32_t>(out.size()));
  put32(out, at + 12, static_cast<uint32_t>(body.size()));
  body.resize((body.size() + 3) / 4 * 4);
  out += body;
  resum(out, tag.c_str());
  return out;
}

std::string words(const std::vector<int> & values) {
  std::string out(2 * values.size(), '\0');
  for (size_t i = 0; i < values.size(); i++) {
    put16(out, 2 * i, static_cast<uint16_t>(values[i]));
  }
  return out;
}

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

// Without sxHeight and sCapHeight, `ex` and `cap` are measured from the glyphs, as CSS Values 4 lets them be: the top of "x",
// and of "H" for `cap`, which are the glyphs both browsers measure. os2-v1 with "H" mapped to a glyph
// 720 units tall and "x" to one 560 tall: 0.56em and 0.72em, neither assumed nor fallen back on. The two codes are
// distinct glyphs so that reading one for the other is seen.
TEST(FontMetrics, WithoutTheFieldsTheHeightsAreTheGlyphs) {
  Edited f(v1_mapping('H', 'x'));
  uint32_t g = 0;
  ASSERT_EQ(gfnt_face_glyph_for_codepoint(f.face, 'H', &g, nullptr), GFNT_OK);
  EXPECT_EQ(g, 2u);
  ASSERT_EQ(gfnt_face_glyph_for_codepoint(f.face, 'x', &g, nullptr), GFNT_OK);
  EXPECT_EQ(g, 4u);
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, &f.fonts);
  EXPECT_DOUBLE_EQ(computed(p, "#x", "width"), 56.0);
  EXPECT_EQ(computed(p, "#c", "width"), 72.0);
  EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c"), 0u);
  Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &f.fonts);
  auto boxes = lay(cx);
  EXPECT_EQ(boxes[p.el("#x")].w, px(56));
  EXPECT_EQ(boxes[p.el("#c")].w, px(72));
}

// A face that maps "o" and no "x" measures `ex` from that, by the section's own heuristic. One that maps "O" and no "H" has the
// ascent for `cap` (0.8em), as in both browsers, and not the 0.72em of its "O".
TEST(FontMetrics, OnlyTheGlyphAFaceMapsIsMeasured) {
  Edited f(v1_mapping('O', 'o'));
  Page p("<div id=x></div><div id=c></div>", "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}", false, false, &f.fonts);
  EXPECT_DOUBLE_EQ(computed(p, "#x", "width"), 56.0);
  EXPECT_EQ(assumed(p, "#x"), 0u);
  EXPECT_EQ(computed(p, "#c", "width"), 80.0);
  EXPECT_EQ(assumed(p, "#c"), 0u);
}

// `vertical-align: middle` puts a box's middle half an x-height above the baseline: the x-height that `ex` is, whatever the face
// has it from (its table, a letter, or the value for a face that shows neither). So a box 1ex high stands on the baseline.
TEST(FontMetrics, TheMiddleOfALineIsHalfAnEx) {
  Edited letters(v1_mapping('H', 'x')), round(v1_mapping('O', 'o'));
  const struct {
    const char * name;
    const GLAY_Fonts * fonts;
    double ex;
  } cases[] = {{"the table's", v2_fonts(), 52}, {"the x", &letters.fonts, 56}, {"the o", &round.fonts, 56}, {"neither", v1_fonts(), 50}};
  for (const auto & c : cases) {
    Page p("<div><b id=a></b><b id=m></b></div>", "div{font:100px/300px Ahem} b{display:inline-block;width:10px} #m{height:1ex;vertical-align:middle}", false,
        false, c.fonts);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, c.fonts);
    auto boxes = lay(cx);
    const Rect a = boxes[p.el("#a")], m = boxes[p.el("#m")];
    EXPECT_EQ(m.h, px(c.ex)) << c.name;
    EXPECT_NEAR(m.y + m.h, a.y + a.h, 1) << c.name;
  }
}

// The overshoot is of the round "o" alone: Ahem with its sxHeight and sCapHeight set to zero ("not set"). Its glyphs are the 1em
// square, from 0.2em below the baseline to 0.8em above it. "x" and "H" are as high as their tops, 0.8em. With "o" the only
// letter mapped, the height is 0.8em - 0.2em = 0.6em.
TEST(FontMetrics, TheDepthOfARoundLetterIsSubtracted) {
  std::string d = slurp(ahem_path().c_str());
  ASSERT_EQ(d.size(), 21768u);
  size_t os2 = table(d, "OS/2");
  ASSERT_GE(be16(d, os2), 2);
  ASSERT_EQ(be16(d, os2 + 86), 800); // sxHeight
  ASSERT_EQ(be16(d, os2 + 88), 800); // sCapHeight
  put16(d, os2 + 86, 0);
  put16(d, os2 + 88, 0);
  resum(d, "OS/2");
  const char * const html = "<div id=x></div><div id=c></div>";
  const char * const css = "div{font:100px Ahem} #x{width:1ex} #c{width:1cap}";
  {
    Edited f(d);
    Page p(html, css, false, false, &f.fonts);
    EXPECT_EQ(computed(p, "#x", "width"), 80.0);
    EXPECT_EQ(computed(p, "#c", "width"), 80.0);
    EXPECT_EQ(assumed(p, "#x") | assumed(p, "#c"), 0u);
  }
  // The character map's second segment, U+0028 to U+007E, cut down to "o" (its delta stays, so the glyph does).
  size_t sub = table(d, "cmap");
  sub += be32(d, sub + 4 + 4);
  ASSERT_EQ(be16(d, sub), 4);
  const size_t ends = sub + 14, starts = ends + be16(d, sub + 6) + 2;
  ASSERT_EQ(be16(d, starts + 2), 0x28);
  ASSERT_EQ(be16(d, ends + 2), 0x7E);
  put16(d, starts + 2, 'o');
  put16(d, ends + 2, 'o');
  resum(d, "cmap");
  Edited f(std::move(d));
  Page p(html, css, false, false, &f.fonts);
  EXPECT_EQ(computed(p, "#x", "width"), 60.0);
  EXPECT_EQ(assumed(p, "#x"), 0u);
}

// The strict form refuses a style that holds an assumed value, by its unit, step `-`: no face was matched, so the caller's fonts
// decide it. (In these tests a table of no faces is asked, and the boxes have no text.)
TEST(FontMetrics, StrictRefusesAnAssumedValueByName) {
  Page p("<div id=t></div>", "#t{width:10ex}", false, false, no_fonts());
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

// The reporting form names each unit marked on a style once, the element's and each pseudo-element's on their own,
// and lays the style out with the assumed value.
TEST(FontMetrics, ReportingNamesEachUnitOncePerStyle) {
  Page p("<div id=t></div><div id=u></div>",
      "div{font:20px Ahem} #t{width:10ex;height:1ex;margin-top:1ch} #t::before{content:'';display:block;width:2ex}"
      " #u{width:10px}",
      false, false, no_fonts());
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, no_fonts());
  auto boxes = lay(cx);
  std::multiset<std::string> got(cx.refused.features.begin(), cx.refused.features.end());
  EXPECT_EQ(got, (std::multiset<std::string>{"ex units without the font's metric (-)", "ch units without the font's metric (-)",
                     "ex units without the font's metric (-)"}));
  for (const void * n : cx.refused.nodes) {
    EXPECT_EQ(n, p.el("#t"));
  }
  std::multiset<GLAY_Pseudo> pseudos(cx.refused.pseudos.begin(), cx.refused.pseudos.end());
  EXPECT_EQ(pseudos, (std::multiset<GLAY_Pseudo>{GLAY_PSEUDO_NONE, GLAY_PSEUDO_NONE, GLAY_PSEUDO_BEFORE}));
  EXPECT_EQ(boxes[p.el("#t")].w, px(100));
  // The next layout reports them again, and only them.
  cx.refused = Refused{};
  lay(cx);
  EXPECT_EQ(cx.refused.features.size(), 3u);
}

// A unit only a ::before uses is marked on the ::before's style, not the element's, and refused there.
TEST(FontMetrics, APseudoElementsUnitIsItsOwn) {
  Page p("<div id=t></div>", "#t{width:10px} #t::before{content:'';display:block;width:2ex}", false, false, no_fonts());
  EXPECT_EQ(assumed(p, "#t"), 0u);
  EXPECT_EQ(assumed(p, "#t", "::before"), EX);
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, no_fonts());
  lay(cx);
  EXPECT_EQ(cx.refused.features, (std::vector<std::string>{"ex units without the font's metric (-)"}));
  ASSERT_EQ(cx.refused.nodes.size(), 1u);
  EXPECT_EQ(cx.refused.nodes[0], p.el("#t"));
  EXPECT_EQ(cx.refused.pseudos[0], GLAY_PSEUDO_BEFORE);
}

// A root unit's metric is asked of the root's font; the value made from it is marked with the root form's bit on the
// style that uses it, and refused there: on each element that does, and not on the root, which does not.
TEST(FontMetrics, ARootUnitIsRefusedWhereItIsUsed) {
  Page p("<div id=t></div><div id=u></div><div id=v></div>", "#t,#u{width:10rex}", false, false, no_fonts());
  EXPECT_EQ(computed(p, "#t", "width"), 80.0); // 0.5 of the initial 16px
  EXPECT_EQ(assumed(p, "#t"), REX);
  EXPECT_EQ(assumed(p, "html"), 0u);
  EXPECT_EQ(assumed(p, "#v"), 0u);
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, no_fonts());
  lay(cx);
  EXPECT_EQ(cx.refused.features,
      (std::vector<std::string>{"rex units without the font's metric (-)", "rex units without the font's metric (-)"}));
  EXPECT_EQ(cx.refused.nodes, (std::vector<const void *>{p.el("#t"), p.el("#u")}));
}

// The mark follows the value: a font size made from an assumed `ex` is inherited, and so is the assumption, which the
// heir is refused for as well (a record by element saw only the element that wrote the unit).
TEST(FontMetrics, AnInheritedAssumptionIsRefusedOnTheHeir) {
  Page p("<div id=t><div id=c></div></div><div id=d></div>", "#t{font-size:4ex}", false, false, no_fonts());
  EXPECT_EQ(computed(p, "#c", "font-size"), 32.0); // 4 times 0.5 of 16px
  EXPECT_EQ(assumed(p, "#t"), EX);
  EXPECT_EQ(assumed(p, "#c"), EX);
  EXPECT_EQ(assumed(p, "#d"), 0u);
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, no_fonts());
  lay(cx);
  EXPECT_EQ(cx.refused.nodes, (std::vector<const void *>{p.el("#t"), p.el("#c")}));
}

// A style that comes to use an assumed value through a restyle is refused at the next layout.
TEST(FontMetrics, ARestyleIntoAnAssumedValueIsRefused) {
  Page p("<div id=t></div>", "#t{width:10px} #t.u{width:10ex}", false, false, no_fonts());
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, no_fonts());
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

// A glyph set upright advances down the line, and that advance is the unit's (CSS Values 4: "the used advance
// measure"): "0" under `text-orientation: upright` and U+6C34 under `mixed` and `upright` in `vertical-rl` and
// `vertical-lr`; `sideways`, and the sideways writing modes, rotate both, so that their advance is the horizontal one.
// os2-v1 edited to map "0" to glyph 2 (640 units across) and U+6C34 to glyph 4 (700): it has no `vmtx`, so a glyph's
// vertical advance is the height of its line, ascent 800 and descent 200, one em, as inline layout sets it.
TEST(FontMetrics, AnUprightGlyphsAdvanceIsTheVerticalOne) {
  Edited f(v1_mapping('0', 0x6C34));
  Page p("<div id=h0></div><div id=h1></div><div id=h2></div><div id=h3></div>"
         "<div id=i0></div><div id=i1></div><div id=i2></div><div id=i3></div><div id=i4></div><div id=i5></div>",
      "div{font:100px Ahem} #h0,#i0{width:1ch} #h0{writing-mode:horizontal-tb}"
      " #h1,#h2,#h3,#i1,#i2,#i3{writing-mode:vertical-rl} #i4{writing-mode:vertical-lr} #i5{writing-mode:sideways-rl}"
      " #h1,#i1{text-orientation:mixed} #h2,#i2,#i4,#i5{text-orientation:upright} #h3,#i3{text-orientation:sideways}"
      " #h1,#h2,#h3{height:1ch} #i0{width:1ic} #i1,#i2,#i3,#i4,#i5{height:1ic}",
      false, false, &f.fonts);
  EXPECT_EQ(computed(p, "#h0", "width"), 64.0);
  EXPECT_EQ(computed(p, "#h1", "height"), 64.0);  // mixed: "0" is set sideways
  EXPECT_EQ(computed(p, "#h2", "height"), 100.0); // upright
  EXPECT_EQ(computed(p, "#h3", "height"), 64.0);
  EXPECT_EQ(computed(p, "#i0", "width"), 70.0);
  EXPECT_EQ(computed(p, "#i1", "height"), 100.0); // mixed: U+6C34 is set upright
  EXPECT_EQ(computed(p, "#i2", "height"), 100.0);
  EXPECT_EQ(computed(p, "#i3", "height"), 70.0);
  EXPECT_EQ(computed(p, "#i4", "height"), 100.0);
  EXPECT_EQ(computed(p, "#i5", "height"), 70.0);  // sideways-rl rotates every glyph, whatever text-orientation says
  for (const char * sel : {"#h0", "#h1", "#h2", "#h3", "#i0", "#i1", "#i2", "#i3", "#i4", "#i5"}) {
    EXPECT_EQ(assumed(p, sel), 0u) << sel;
  }
}

// A face whose `vmtx` gives the glyph its own vertical advance is read for it, as inline layout's shaping reads it. Ahem
// has no `vmtx` and is a 1em square, so the upright and the horizontal advance agree there.
TEST(FontMetrics, AhemsUprightAdvanceIsOneEm) {
  Page p("<div id=h></div><div id=i></div>",
      "div{font:20px Ahem;writing-mode:vertical-rl} #h{text-orientation:upright;width:10ch} #i{width:10ic}", false, false,
      glay_test_fonts(true));
  EXPECT_EQ(computed(p, "#h", "width"), 200.0);
  EXPECT_EQ(computed(p, "#i", "width"), 200.0);
  EXPECT_EQ(assumed(p, "#h") | assumed(p, "#i"), 0u);
  Context cx(p);
  lay(cx);
}

// ---- what a face's tables say to inline layout ----

// CSS Inline 3 assigns the alphabetic baseline to `romn` of the BASE table, and a box is aligned by it whatever its root inline
// box's own dominant baseline is. Ahem's with it 200 above the origin (4px at 20px and 8px at 40px): 12px and 24px under the
// two lines' tops.
TEST(BaseTable, ABoxIsAlignedByTheAlphabeticBaselineOfTheTable) {
  // One axis, the row's; one tag and one script, whose values have the one coordinate.
  const std::string base = words({1, 0, 8, 0, /* the axis */ 4, 10}) + words({1}) + "romn" + words({1}) + "DFLT" + words({8}) +
      words({6, 0, 0}) + words({0, 1, 6}) + words({1, 200});
  Edited f(with_table(slurp(ahem_path().c_str()), "BASE", base));
  ASSERT_TRUE(f.face);
  int32_t romn = 0;
  ASSERT_TRUE(gfnt_face_baseline(f.face, GFNT_TAG('r', 'o', 'm', 'n'), 0, GFNT_TAG('l', 'a', 't', 'n'), nullptr, 0, &romn));
  ASSERT_EQ(romn, 200);
  for (const char * dominant : {"auto", "hanging", "central", "text-bottom"}) {
    SCOPED_TRACE(dominant);
    Page p("<div id=f><div id=a>X</div><div id=b>X</div></div>",
        std::string("#f{display:flex;align-items:baseline} div{font:20px Ahem} #b{font-size:40px} #a{dominant-baseline:") + dominant + "}",
        false, false, &f.fonts);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &f.fonts);
    auto boxes = lay(cx);
    EXPECT_EQ(boxes[p.el("#a")].y, px(12));
    EXPECT_EQ(boxes[p.el("#b")].y, px(0));
  }
}

// `font-kerning: normal` asks for the kerning of the run's direction: `kern` in a row and in sideways text, `vkrn` in upright
// text (CSS Fonts 4). Ahem with both, each on every glyph: 100 along a row, and 200 along a column.
TEST(FontKerning, IsTheFeatureOfTheDirection) {
  const std::string script = words({1}) + "DFLT" + words({8, 4, 0, 0, 0xFFFF, 2, 0, 1});
  const std::string features = words({2}) + "kern" + words({14}) + "vkrn" + words({20, 0, 1, 0, 0, 1, 1});
  auto lookup = [](int format, int value) { return words({1, 0, 1, 8, /* SinglePos */ 1, 8, format, value, /* coverage */ 2, 1, 1, 200, 0}); };
  const std::string lookups = words({2, 6, 6 + 26}) + lookup(4, 100) + lookup(8, 200);
  const std::string gpos = words({1, 0, 10, static_cast<int>(10 + script.size()), static_cast<int>(10 + script.size() + features.size())}) +
      script + features + lookups;
  static const GFNT_ShapeFeature kern[] = {{GFNT_TAG('k', 'e', 'r', 'n'), 1, 0, GFNT_SHAPE_END}};
  static const GFNT_ShapeFeature * lists[] = {kern};
  static size_t counts[] = {1};
  static GLAY_Fonts plain;
  Edited f(with_table(slurp(ahem_path().c_str()), "GPOS", gpos));
  ASSERT_TRUE(f.face);
  plain = f.fonts;
  GLAY_Fonts ruled = plain; // whose rule sets `kern`
  ruled.match = [](void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) -> GLAY_Result {
    const GLAY_Result r = plain.match(user, query, out, error);
    out->features = lists;
    out->feature_counts = counts;
    return r;
  };
  const char * column = "writing-mode:vertical-rl;text-orientation:upright;", * side = "writing-mode:vertical-rl;text-orientation:sideways;";
  const struct {
    const char * mode, * style;
    int length;
  } cases[] = {
      {"", "", 220}, {"", "font-kerning:normal", 220}, {"", "font-kerning:none", 200},
      {column, "", 200}, {column, "font-kerning:normal", 240}, {column, "font-kerning:none", 200},
      {column, "font-kerning:normal;font-feature-settings:'vkrn' 0", 200}, {column, "font-feature-settings:'vkrn'", 240},
      {side, "font-kerning:normal", 220},
      {"", "font-kerning:normal;font-feature-settings:'kern' 0", 200}, {"", "font-kerning:none;font-feature-settings:'kern'", 220},
  };
  for (const GLAY_Fonts * fonts : {static_cast<const GLAY_Fonts *>(&plain), static_cast<const GLAY_Fonts *>(&ruled)}) {
    for (const auto & k : cases) {
      SCOPED_TRACE(std::string(fonts == &ruled ? "ruled: " : "") + k.mode + k.style);
      Page p("<div id=a>XX</div>", std::string("div{font:100px Ahem;inline-size:max-content;") + k.mode + k.style + "}", false, false, fonts);
      Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, fonts);
      auto boxes = lay(cx);
      EXPECT_EQ(boxes[p.el("#a")].w, px(k.length)); // its inline size, in a column too
    }
  }
}

// `normal` kerns fixed-width characters by the proportional widths the face has for them (`palt`), and `auto` leaves them alone.
// Ahem with `kern`, 100 on every glyph, and `palt`, -300 on every glyph.
TEST(FontKerning, OfFixedWidthCharactersTakesTheirProportionalWidths) {
  const std::string script = words({1}) + "DFLT" + words({8, 4, 0, 0, 0xFFFF, 2, 0, 1});
  const std::string features = words({2}) + "kern" + words({14}) + "palt" + words({20, 0, 1, 0, 0, 1, 1});
  auto lookup = [](int value) { return words({1, 0, 1, 8, /* SinglePos */ 1, 8, 4, value & 0xFFFF, /* coverage */ 2, 1, 1, 277, 0}); };
  const std::string lookups = words({2, 6, 6 + 26}) + lookup(100) + lookup(-300);
  const std::string gpos = words({1, 0, 10, static_cast<int>(10 + script.size()), static_cast<int>(10 + script.size() + features.size())}) +
      script + features + lookups;
  Edited f(with_table(slurp(ahem_path().c_str()), "GPOS", gpos));
  ASSERT_TRUE(f.face);
  const struct {
    const char * text, * style;
    int length;
  } cases[] = {
      {"\u6C34\u6C34", "", 200}, {"\u6C34\u6C34", "font-kerning:normal", 160}, {"\u6C34\u6C34", "font-kerning:none", 200},
      {"\u6C34\u6C34", "font-kerning:normal;font-feature-settings:'palt' 0", 220}, {"\u6C34\u6C34", "font-feature-settings:'kern'", 220},
      {"\u6C34\u6C34", "writing-mode:vertical-rl;text-orientation:sideways;font-kerning:normal", 160}, {"XX", "", 220},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(std::string(k.text) + k.style);
    Page p((std::string("<div id=a>") + k.text + "</div>").c_str(), std::string("div{font:100px Ahem;inline-size:max-content;") + k.style + "}",
        false, false, &f.fonts);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &f.fonts);
    auto boxes = lay(cx);
    EXPECT_EQ(boxes[p.el("#a")].w, px(k.length));
  }
}

// A unit is read from the face text is set in: under `font-synthesis-style: oblique-only` no oblique stands for its italic.
TEST(FontMetrics, AUnitSaysThatNoObliqueStandsForAnItalic) {
  static std::vector<std::pair<GFNT_Slant, bool>> asked;
  static GLAY_Fonts asking;
  asking = *glay_test_fonts(false);
  asking.match = [](void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error) -> GLAY_Result {
    asked.emplace_back(query->slant, query->italic_not_oblique);
    return glay_test_fonts(false)->match(user, query, out, error);
  };
  for (const char * unit : {"ex", "cap", "ch", "ic"}) {
    for (const bool only : {false, true}) {
      SCOPED_TRACE(std::string(unit) + (only ? " oblique-only" : ""));
      asked.clear();
      Page p("<div id=t></div>", std::string("#t{font:italic 20px serif;font-synthesis-style:") + (only ? "oblique-only" : "auto") + ";width:10" + unit + "}",
          false, false, &asking);
      computed(p, "#t", "width");
      ASSERT_FALSE(asked.empty());
      for (const auto & q : asked) {
        EXPECT_EQ(q, std::make_pair(GFNT_SLANT_ITALIC, only));
      }
    }
  }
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
  glay_font_metrics_clear(nullptr);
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
  EXPECT_NE(env.math_constants, nullptr);
  {
    // An environment whose size ends before `math_constants` keeps the two callbacks it has room for.
    GMARK_CSS_Environment shorter = gmark_css_environment_default();
    shorter.size = offsetof(GMARK_CSS_Environment, math_constants);
    ASSERT_EQ(glay_font_metrics_environment(m, &shorter, nullptr), GLAY_OK);
    EXPECT_NE(shorter.font_metric, nullptr);
    EXPECT_EQ(shorter.math_constants, nullptr);
  }
  EXPECT_EQ(glay_font_metrics_environment(m, &env, nullptr), GLAY_OK); // its own user again
  EXPECT_EQ(glay_font_metrics_status(nullptr, nullptr), GLAY_ERR_INVALID);
  glay_font_metrics_destroy(m);
  glay_font_metrics_destroy(nullptr);
}

// ---- font-size: math ----

// `font-size: math` scales by the inherited font's MATH constants (MathML Core, "The math-depth property"): one level
// by scriptPercentScaleDown (70%), and from depth 0 to 2 by scriptScriptPercentScaleDown (50%). Read from the table,
// it is not marked.
TEST(FontMetrics, MathSizesAreTheFontsMathConstants) {
  Page p("<div id=a><div id=b></div><div id=c></div></div>",
      "#a{font-size:20px} #b{font-size:math;math-depth:1} #c{font-size:math;math-depth:2}", false, false, math_fonts());
  EXPECT_DOUBLE_EQ(computed(p, "#b", "font-size"), 14.0);
  EXPECT_DOUBLE_EQ(computed(p, "#c", "font-size"), 10.0);
  EXPECT_EQ(assumed(p, "#b"), 0u);
  EXPECT_EQ(assumed(p, "#c"), 0u);
  Context cx(p);
  lay(cx);
}

// A face without a MATH table is answered as one: each level scales by 0.71, which MathML Core gives for that case, so
// nothing is assumed.
TEST(FontMetrics, AFaceWithoutAMathTableIsAnAnswer) {
  Page p("<div id=a><div id=b></div></div>", "#a{font-size:20px} #b{font-size:math;math-depth:1}", false, false, v2_fonts());
  EXPECT_NEAR(computed(p, "#b", "font-size"), 14.2, 1e-9);
  EXPECT_EQ(assumed(p, "#b"), 0u);
  Context cx(p);
  lay(cx);
}

// Without the callback markup scales as for no table and marks the size, which is refused by name: strict fails, and
// the reporting form names it on the element.
TEST(FontMetrics, WithoutTheMathConstantsTheSizeIsRefused) {
  Page p("<div id=a><div id=b></div></div>", "#a{font-size:20px} #b{font-size:math;math-depth:1}");
  EXPECT_NEAR(computed(p, "#b", "font-size"), 14.2, 1e-9);
  EXPECT_EQ(assumed(p, "#b"), (uint32_t)GMARK_CSS_ASSUMED_MATH);
  {
    Context cx(p);
    GLAY_Error e{};
    lay(cx, GLAY_ERR_UNSUPPORTED, &e);
    EXPECT_STREQ(e.field, "font-size: math without the font's MATH constants");
  }
  Context cx(p, false);
  lay(cx);
  bool named = false;
  for (size_t i = 0; i < cx.refused.features.size(); i++) {
    named = named || (cx.refused.features[i] == "font-size: math without the font's MATH constants (-)" &&
                         cx.refused.nodes[i] == p.el("#b"));
  }
  EXPECT_TRUE(named);
}

// What the table was asked and answers with: two faces, the first of which has no U+0042, and a provider with a third.
struct Asked {
  std::vector<std::string> families;
  std::vector<bool> named;
  int32_t weight = 0;
  int calls = 0;
  uint32_t provided = 0;
};

GLAY_Result match_two(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static GFNT_Face * no_b = nullptr;
  static GFNT_Blob * blob = nullptr;
  static const GFNT_Face * faces[2];
  static const GFNT_ShapeFeature feature = {GFNT_TAG('s', 's', '0', '1'), 1, 0, GFNT_SHAPE_END};
  static const GFNT_ShapeFeature * const features[2] = {nullptr, &feature};
  static const size_t counts[2] = {0, 1};
  static const GFNT_F16Dot16 place[1] = {7};
  static const GFNT_F16Dot16 * const axes[2] = {nullptr, place};
  static const bool optical[2] = {false, true};
  Asked * a = static_cast<Asked *>(user);
  a->calls++;
  a->families.assign(query->families, query->families + query->family_count);
  a->named.assign(query->family_named, query->family_named + query->family_count);
  a->weight = query->weight;
  if (!no_b) {
    GFNT_FaceDescriptors d;
    memset(&d, 0, sizeof d);
    static const GFNT_CodeRange only_a[1] = {{0x20, 0x41}};
    d.ranges = only_a;
    d.range_count = 1;
    EXPECT_EQ(gfnt_blob_create_file("tests/data/fonts/os2-v1.ttf", nullptr, nullptr, &blob, nullptr), GFNT_OK);
    EXPECT_EQ(gfnt_face_load_described(blob, 0, &d, nullptr, nullptr, &no_b, nullptr), GFNT_OK);
  }
  faces[0] = no_b;
  faces[1] = os2_v2();
  out->faces = faces;
  out->count = 2;
  out->features = features;
  out->feature_counts = counts;
  out->axes = axes;
  out->optical_size_set = optical;
  return GLAY_OK;
}

TEST(FontMetrics, TheFaceOfACharacterIsTheFirstOfTheTablesThatHasItElseTheProviders) {
  Asked asked;
  GLAY_Fonts t{};
  t.size = sizeof t;
  t.match = &match_two;
  t.user = &asked;
  t.provider.ctx = &asked;
  t.provider.font_for = [](void * ctx, uint32_t codepoint, GFNT_Tag, GFNT_Tag, const GFNT_Face *) -> const GFNT_Face * {
    static_cast<Asked *>(ctx)->provided = codepoint;
    return codepoint == 0x2030 ? math_face() : nullptr;
  };
  Page p("<p>x</p>", "");
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, &t);
  const char * families[2] = {"Report", "serif"};
  const bool named[2] = {true, false};
  GFNT_FontQuery q;
  gfnt_fontquery_init(&q);
  q.families = families;
  q.family_named = named;
  q.family_count = 2;
  q.weight = 700 * 65536;
  GLAY_FontFor f;
  ASSERT_EQ(glay_context_font_for(cx.c, &q, 'A', 0, &f, nullptr), GLAY_OK);
  EXPECT_EQ(asked.families, (std::vector<std::string>{"Report", "serif"}));
  EXPECT_EQ(asked.named, (std::vector<bool>{true, false}));
  EXPECT_EQ(asked.weight, 700 * 65536);
  EXPECT_EQ(f.order, 0u);
  EXPECT_NE(f.face, nullptr);
  EXPECT_EQ(f.features, nullptr);
  ASSERT_EQ(glay_context_font_for(cx.c, &q, 'B', 0, &f, nullptr), GLAY_OK);
  EXPECT_EQ(f.face, os2_v2()) << "the first has no B";
  EXPECT_EQ(f.order, 1u);
  EXPECT_EQ(f.feature_count, 1u);
  ASSERT_NE(f.axes, nullptr);
  EXPECT_EQ(f.axes[0], 7);
  EXPECT_TRUE(f.optical_size_set);
  EXPECT_EQ(asked.calls, 1) << "the answer is kept";
  ASSERT_EQ(glay_context_font_for(cx.c, &q, 0x2030, 0, &f, nullptr), GLAY_OK);
  EXPECT_EQ(f.face, math_face());
  EXPECT_EQ(f.order, 2u);
  EXPECT_TRUE(f.provided);
  ASSERT_EQ(glay_context_font_for(cx.c, &q, 0x2031, 0, &f, nullptr), GLAY_OK);
  EXPECT_EQ(f.face, nullptr);
  EXPECT_EQ(asked.provided, 0x2031u);
  EXPECT_EQ(glay_context_font_for(cx.c, nullptr, 'A', 0, &f, nullptr), GLAY_ERR_INVALID);
  t.match = &match_fails;
  Context bad(p, false, GLAY_DOCUMENT_NO_QUIRKS, &t);
  EXPECT_EQ(glay_context_font_for(bad.c, &q, 'A', 0, &f, nullptr), GLAY_ERR_LIMIT);
  Context none(p, false, GLAY_DOCUMENT_NO_QUIRKS, nullptr);
  ASSERT_EQ(glay_context_font_for(none.c, &q, 'A', 0, &f, nullptr), GLAY_OK);
  EXPECT_EQ(f.face, nullptr) << "a context without fonts";
}

// One feature per bit of markup's marks, named by the unit markup names for the bit.
TEST(FontMetrics, FeatureNames) {
  EXPECT_STREQ(glay_font_metric_feature(GMARK_CSS_ASSUMED_EX), "ex units without the font's metric");
  EXPECT_STREQ(glay_font_metric_feature(GMARK_CSS_ASSUMED_RLH), "rlh units without the font's metric");
  int named = 0;
  for (uint32_t bit = 1; bit; bit <<= 1) {
    const char * unit = gmark_css_assumed_metric_name(bit);
    const char * feature = glay_font_metric_feature(bit);
    if (!unit) {
      EXPECT_EQ(feature, nullptr) << bit;
      continue;
    }
    named++;
    ASSERT_NE(feature, nullptr) << unit;
    if (bit == GMARK_CSS_ASSUMED_MATH) {
      EXPECT_STREQ(feature, "font-size: math without the font's MATH constants");
      continue;
    }
    EXPECT_EQ(std::string(feature), std::string(unit) + " units without the font's metric");
  }
  EXPECT_EQ(named, 11);
  EXPECT_EQ(glay_font_metric_feature(0), nullptr);
  EXPECT_EQ(glay_font_metric_feature(GMARK_CSS_ASSUMED_EX | GMARK_CSS_ASSUMED_CH), nullptr);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
