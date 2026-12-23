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

// Layout is in device px (design.md §2, "Device pixels"): a page at a device pixel ratio is laid out as the page with that ratio
// for the zoom of its root is at a ratio of 1, in a viewport of as many device px.

#include "../cssom_doc.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

// Every fragment's size, overflow and place, and every item and node of the paint list, a line each.
std::vector<std::string> laid(const std::string & body, const std::string & sheet, double ratio, double zoom, const char ** failed) {
  const AtRatio at(ratio);
  std::vector<std::string> out;
  Page page(body, "body{font:10px/15px Ahem}" + sheet + (zoom != 1 ? "html{zoom:" + std::to_string(zoom) + "}" : ""), false, true);
  Context cx(page);
  // The same viewport and scrollbars, in device px: what the caller says of them is in CSS px.
  GLAY_Environment env = viewport(600 * zoom, 400 * zoom);
  env.scrollbar_thickness = U(16 * zoom);
  GLAY_Error e{};
  GLAY_LayoutResult * result = nullptr;
  GLAY_PaintList * list = nullptr;
  *failed = nullptr;
  if (glay_context_layout(cx.c, &env, &result, &e) != GLAY_OK || glay_context_paint_list(cx.c, result, &list, &e) != GLAY_OK) {
    *failed = e.message ? e.message : "?";
    glay_layout_result_unref(result);
    return out;
  }
  EXPECT_EQ(glay_layout_result_device_pixel_ratio(result), ratio);
  const auto raw = [](GLAY_Unit u) { return std::to_string(glay_unit_to_raw(u)); };
  struct At {
    const GLAY_Fragment * f;
    size_t depth;
    GLAY_LogicalOffset offset;
  };
  std::vector<At> todo{{glay_layout_result_fragment(result), 0, {}}};
  while (!todo.empty()) {
    const At a = todo.back();
    todo.pop_back();
    const GLAY_LogicalSize size = glay_fragment_size(a.f);
    const GLAY_LogicalRect over = glay_fragment_overflow(a.f);
    out.push_back(std::string(a.depth, ' ') + raw(a.offset.inline_offset) + "," + raw(a.offset.block_offset) + " " + raw(size.inline_size) + "x" +
        raw(size.block_size) + " over " + raw(over.offset.inline_offset) + "," + raw(over.offset.block_offset) + " " + raw(over.size.inline_size) +
        "x" + raw(over.size.block_size));
    for (size_t i = glay_fragment_child_count(a.f); i-- > 0;) {
      todo.push_back({glay_fragment_child(a.f, i), a.depth + 1, glay_fragment_child_offset(a.f, i)});
    }
  }
  const auto rect = [&](const GLAY_PhysicalRect & r) { return raw(r.x) + "," + raw(r.y) + " " + raw(r.width) + "x" + raw(r.height); };
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    out.push_back("item " + std::to_string(it->kind) + " in " + std::to_string(it->node) + " " + rect(it->rect));
  }
  for (size_t i = 0; i < glay_paint_list_node_count(list); i++) {
    const GLAY_PaintNode * n = glay_paint_list_node(list, i);
    std::string line = "node " + std::to_string(n->kind) + " " + rect(n->rect);
    if (n->kind == GLAY_PAINT_NODE_TRANSFORM) {
      for (double m : n->matrix.m) {
        char text[40];
        std::snprintf(text, sizeof text, " %.9g", m);
        line += text;
      }
    }
    out.push_back(line);
  }
  glay_paint_list_destroy(list);
  glay_layout_result_unref(result);
  return out;
}

struct Form {
  const char * name;
  const char * body;
  const char * sheet;
};

const Form kForms[] = {
    {"blocks", "<div id=a><p>XX</p><p>XXX XX</p></div>", "#a{margin:7.3px;padding:3.1px;border:1.4px solid;width:103.7px}p{margin:1em 5%;border-bottom:thin solid}"},
    {"percent", "<div id=a><div id=b></div></div>", "#a{width:33.3%;height:77.7px}#b{width:33.3%;height:33.3%;min-width:41.1px;border:medium double}"},
    {"auto scrollbar", "<div id=a><div id=b></div></div>", "#a{overflow:auto;width:90px;height:50px}#b{height:200px}"},
    {"viewport scrollbar", "<div id=a>X</div>", "#a{height:3000px}"},
    {"floats", "<i></i><i></i>XXXX XX XXXXXX XXX XX XXXX", "i{float:left;width:33.3px;height:21.7px;margin:1.3px}i+i{float:right}"},
    {"float shape", "<i></i>XXXX XX XXXXXX XXX XX XXXX XXXXXX XX XXX", "body{width:160px}i{float:left;width:80px;height:80px;shape-outside:circle(50%);shape-margin:3.3px}"},
    {"polygon shape", "<i></i>XXXX XX XXXXXX XXX XX XXXX", "body{width:160px}i{float:left;width:70px;height:60px;shape-outside:polygon(0 0,70px 10px,12.5px 60px)}"},
    {"inline boxes", "XX <b>XX</b> X<sub>X</sub> <u>XX</u>", "b{padding:1.7px;border:1.2px solid;font-size:13.3px}u{display:inline-block;width:21.9px;height:9.9px;vertical-align:middle}"},
    {"justified", "<p>XXX XX XXXX XX X XXX XXXXX</p>", "p{width:111.1px;text-align:justify;letter-spacing:.3px;word-spacing:1.1px;text-indent:7.7px}"},
    {"line height", "<p>XX<br>XX</p><p id=b>XX</p>", "p{line-height:1.37;font-size:13px}#b{line-height:normal}"},
    {"initial letter", "<p>XX XXX XX XXXX XX XXX XX XXXXX XXX XX</p>", "p{width:150px}p::first-letter{initial-letter:3}"},
    {"ruby", "<ruby>XXXX<rt>XX</rt></ruby> <ruby>X<rt>XXXXXX</rt></ruby>", "rt{font-size:5.5px}"},
    {"list", "<ul><li>XX<li>X</ul><ol><li>X</ol>", "ul{padding:0 20.3px}"},
    {"flex", "<div id=a><i></i><i>XX XX</i><i></i></div>", "#a{display:flex;gap:3.3px;width:211.1px;flex-wrap:wrap}i{flex:1 1 30.7px;border:1px solid;min-height:11.3px}"},
    {"grid", "<div id=a><i></i><i>XX XX</i><i></i><i></i></div>", "#a{display:grid;gap:2.7px 3.3px;width:211.1px;grid:auto 20.7px/1fr 2fr minmax(20px,30.3px)}i{border:1px solid}"},
    {"many tracks", "<div id=a><i></i></div>", "#a{display:grid;grid-template-columns:repeat(auto-fill,17.7px);width:200px;height:9px}i{grid-column:2/-2}"},
    {"table", "<table><tr><td>XX<td rowspan=2>XXX<tr><td>X<tr><td colspan=2>XXXXXXXX</table>", "td{border:1.3px solid;padding:2.2px}table{border-spacing:1.7px;width:140.3px}"},
    {"collapsed", "<table><tr><td>XX<td rowspan=2>XXX<tr><td>X</table>", "table{border-collapse:collapse;border:3px solid}td{border:1.3px solid;padding:2.2px}"},
    {"positioned", "<div id=a><i></i><b></b></div>", "#a{position:relative;width:99.9px;height:50.5px}i{position:absolute;inset:3.3px 10%;margin:auto;width:20px}b{position:absolute;right:-7.7px;bottom:1px;width:5px;height:5px}"},
    {"relative and sticky", "<div id=a><i></i><b></b><p></p></div>", "#a{overflow:hidden;height:40px}i{display:block;position:relative;left:3.7px;height:10px}b{display:block;position:sticky;top:5.3px;height:7px}p{height:100px}"},
    {"anchors", "<div id=a></div><div id=b></div>", "#a{anchor-name:--a;margin:20.3px;width:50.7px;height:10px}#b{position:absolute;position-anchor:--a;left:anchor(right);top:anchor(bottom);width:calc(anchor-size(width) + 3px);height:5px}"},
    {"transforms", "<div id=a></div><div id=b><i></i></div>", "#a{width:50px;height:20px;transform:translate(3.3px,50%) rotate(20deg)}#b{perspective:200px;width:60px;height:30px}i{display:block;height:20px;transform:translateZ(17px) rotateY(30deg)}"},
    {"motion", "<div id=a></div>", "#a{width:20px;height:10px;offset:path('M 10 10 L 90 40 Q 100 100 30 70') 40% / 3px 4px}"},
    {"zoom inside", "<div id=a><p>XX</p></div>", "#a{zoom:1.7;width:51.1px;border:1px solid;padding:1.1px}p{font-size:7.7px;zoom:.6}"},
    {"vertical", "<div id=a>XX XXX<b>X</b><i></i></div>", "#a{writing-mode:vertical-rl;height:50.5px;border:1.5px solid}b{padding:1.7px}i{float:left;width:9.3px;height:8px}"},
    {"right to left", "<div id=a>XX XXX<i></i></div>", "#a{direction:rtl;width:70.1px;padding:0 3.7px 0 1.1px}i{float:right;width:9.3px;height:8px}"},
    {"aspect ratio", "<div id=a></div>", "#a{aspect-ratio:7/3;width:55.5px;max-height:20.2px;box-sizing:border-box;padding:1.1px}"},
    {"clamped lines", "<div id=a>XXX XX XXXX XX X XXX XXXXX XXX XX XXXX</div>", "#a{width:80.7px;line-clamp:2}"},
    {"line grid", "<p>XX<br>XXX XX<br>X</p><i></i><p id=b>XX XXX XX</p><i></i><div id=c>XX<br>X</div><i></i><p id=d>XX XXX XX</p>",
        "html{font:10px/17.4px Ahem}i{display:block;height:3.7px}p{margin:1.3px;line-height:11.1px;line-snap:baseline}#b{line-snap:contain;width:51.1px}"
        "#c{box-snap:center;border:1.4px solid}#d{line-grid:create;font-size:13.3px;line-height:19.9px;width:77.7px}"},
    {"columns", "<div id=a><i></i>XXX XX XXXX XX X XXX XXXXX XXX XX XXXX</div>",
        "#a{columns:3;column-gap:7.3px;column-fill:auto;column-rule:1.3px solid;width:211.1px;height:47.7px;padding:1.1px}i{display:block;height:61.7px;border:1.4px solid}"},
    {"clip margin", "<div id=a><i></i></div>", "#a{overflow:clip;overflow-clip-margin:3.7px;width:30px;height:20px}i{display:block;width:90px;height:90px}"},
};

} // namespace

TEST(DevicePixels, APageAtARatioIsThePageZoomedByIt) {
  for (double ratio : {0.8, 1.25, 1.5, 2.25, 3.0}) {
    for (const Form & form : kForms) {
      SCOPED_TRACE(::testing::Message() << form.name << " at " << ratio);
      const char * no = nullptr, * not_zoomed = nullptr;
      const std::vector<std::string> at = laid(form.body, form.sheet, ratio, 1, &no), zoomed = laid(form.body, form.sheet, 1, ratio, &not_zoomed);
      EXPECT_EQ(no, nullptr) << no;
      EXPECT_EQ(not_zoomed, nullptr) << not_zoomed;
      ASSERT_EQ(at.size(), zoomed.size());
      size_t differ = 0;
      for (size_t i = 0; i < at.size(); i++) {
        if (at[i] != zoomed[i] && differ++ < 3) {
          ADD_FAILURE() << "line " << i << ": " << at[i] << "\n  zoomed: " << zoomed[i];
        }
      }
    }
  }
}

TEST(DevicePixels, LengthsAreMultipliedByTheRatio) {
  for (double ratio : {1.25, 1.5, 3.0}) {
    const AtRatio at(ratio);
    Doc d("<div id=a><div id=s><div id=c></div></div></div>",
        "#a{width:100px;height:50%;padding:4px;border:1px solid;margin-left:10px}#s{overflow:scroll;height:80px}#c{width:300px;height:200px}");
    d.env.scrollbar_thickness = U(16);
    d.lay();
    // The CSSOM's answers are in CSS px at any ratio, whole where the ratio is.
    EXPECT_EQ(d.read("#a", "width"), "100px") << ratio;
    EXPECT_EQ(d.read("#a", "margin-left"), "10px") << ratio;
    EXPECT_EQ(d.read("#c", "width"), "300px") << ratio;
    EXPECT_EQ(d.read("#s", "width"), "84px") << ratio;
    EXPECT_EQ(d.read("html", "width"), "1280px") << ratio;
    const GLAY_LogicalSize size = glay_fragment_size(glay_layout_result_fragment(d.result));
    EXPECT_EQ(glay_unit_to_raw(size.inline_size), px(1280 * ratio)) << "the initial containing block is in device px";
  }
}

// 15 and 10 CSS px, as Chromium 159 draws its scrollbars, and Firefox 162's 6: the nearest whole device px, the greater of two.
TEST(DevicePixels, AScrollbarIsWholeDevicePxThick) {
  struct Row {
    double ratio;
    int css, thin, device, thin_device;
  };
  for (const Row & row : {Row{1, 15, 10, 15, 10}, Row{1.1, 15, 10, 17, 11}, Row{1.25, 15, 10, 19, 13}, Row{1.5, 15, 10, 23, 15},
           Row{1.75, 15, 10, 26, 18}, Row{1.25, 12, 6, 15, 8}}) {
    const AtRatio at(row.ratio);
    Doc d("<div id=a><div id=b></div></div><div id=t><div id=u></div></div>",
        "div{height:100%}#a,#t{overflow:scroll;width:400px;height:80px}#t{scrollbar-width:thin}");
    d.env.scrollbar_thickness = U(row.css);
    d.env.scrollbar_thin_thickness = U(row.thin);
    d.lay();
    const auto width = [&](const char * id) { return std::stod(d.read(id, "width")) * row.ratio; };
    EXPECT_NEAR(width("#b"), 400 * row.ratio - row.device, 0.02) << row.ratio;
    EXPECT_NEAR(width("#u"), 400 * row.ratio - row.thin_device, 0.02) << row.ratio;
  }
}

// A computed border width is a whole number of device px at the ratio the style was computed at, so another is refused and not guessed.
TEST(DevicePixels, StylesOfAnotherRatioAreRefused) {
  Page page("<div>X</div>", "body{font:10px Ahem}");
  Context cx(page);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * result = nullptr;
  GLAY_Error e{};
  env.device_pixel_ratio = 2;
  EXPECT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "device_pixel_ratio");
  EXPECT_EQ(result, nullptr);
  env.device_pixel_ratio = 1;
  env.version++;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << "the context lays out again with the right one";
  glay_layout_result_unref(result);
}

// 2^25 device px is the most a length can be: 2^25 / ratio CSS px.
TEST(DevicePixels, TheRangeIsOfDevicePx) {
  for (double ratio : {1.0, 1.5, 3.0}) {
    const AtRatio at(ratio);
    for (const auto & [css, clamped] : {std::pair<double, bool>{33554431 / ratio, false}, {33554433 / ratio, true}}) {
      Page page("<div id=a></div>", "#a{height:" + std::to_string(css) + "px}");
      Context cx(page);
      GLAY_Environment env = viewport();
      GLAY_LayoutResult * result = nullptr;
      ASSERT_EQ(glay_context_layout(cx.c, &env, &result, nullptr), GLAY_OK);
      EXPECT_EQ(glay_layout_result_clamped(result), clamped) << css << " at " << ratio;
      glay_layout_result_unref(result);
    }
  }
}

// A box whose repeated edges are taller than its column goes on by a CSS px in each, as a column is at least one high, at any ratio.
TEST(DevicePixels, RepeatedEdgesWithoutRoomGoOnByACssPx) {
  for (const char * sheet : {"", "#p{display:flex}"}) {
    size_t at_one = 0;
    for (double ratio : {1.0, 1.5, 2.0, 3.0}) {
      const char * no = nullptr;
      const size_t lines = laid("<div id=c><div id=p><div id=i></div></div></div>",
          std::string("#c{columns:3;column-fill:auto;column-gap:0;width:300px;height:100px}#p{border:solid;border-width:60px 0;box-decoration-break:clone}#i{width:9px;height:6px}") + sheet,
          ratio, 1, &no).size();
      ASSERT_EQ(no, nullptr) << no;
      if (ratio == 1.0) {
        at_one = lines;
        EXPECT_GT(lines, 12u) << "six pieces, in a column each";
      }
      EXPECT_EQ(lines, at_one) << sheet << " at " << ratio;
    }
  }
}

// A context whose document changes its ratio, and nothing else, lays columns out as one made at that ratio.
TEST(DevicePixels, ColumnsFollowAChangedRatio) {
  const std::string body = "<div id=a><i></i><b></b></div>",
                    sheet = "body{margin:0}#a{columns:3;column-gap:10px;column-fill:auto;width:300px;height:50px}i,b{display:block;height:60px;border:1px solid}";
  const auto lines = [](const GLAY_LayoutResult * r) {
    struct At {
      const GLAY_Fragment * f;
      size_t depth;
      GLAY_LogicalOffset o;
    };
    std::string out;
    std::vector<At> todo{{glay_layout_result_fragment(r), 0, {}}};
    while (!todo.empty()) {
      const At a = todo.back();
      todo.pop_back();
      const GLAY_LogicalSize s = glay_fragment_size(a.f);
      for (const auto v : {a.o.inline_offset, a.o.block_offset, s.inline_size, s.block_size}) {
        out += std::to_string(glay_unit_to_raw(v)) + " ";
      }
      out += "at " + std::to_string(a.depth) + "\n";
      for (size_t i = glay_fragment_child_count(a.f); i-- > 0;) {
        todo.push_back({glay_fragment_child(a.f, i), a.depth + 1, glay_fragment_child_offset(a.f, i)});
      }
    }
    return out;
  };
  Page page(body, sheet, false, true);
  Context cx(page);
  GMARK_CSS_Compute_Context * computed = nullptr;
  GMARK_CSS_Compute_Options with = gmark_css_compute_options_default();
  with.elements = &page.elements;
  for (double ratio : {1.0, 1.5, 3.0, 1.0}) {
    const AtRatio at(ratio);
    GMARK_CSS_Environment css = gmark_css_environment_default();
    css.device_pixel_ratio = ratio;
    GMARK_CSS_Compute_Context * was = computed;
    ASSERT_EQ(gmark_css_compute_context_new(registry(), &css, &with, &computed, nullptr), GMARK_CSS_OK);
    ASSERT_EQ(gmark_cssom_document_set_compute_context(page.doc, computed), GMARK_CSS_OK);
    gmark_css_compute_context_free(was);
    Page fresh(body, sheet, false, true);
    Context other(fresh);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * now = nullptr, * anew = nullptr;
    GLAY_Error e{};
    ASSERT_EQ(glay_context_layout(cx.c, &env, &now, &e), GLAY_OK) << ratio << ": " << (e.message ? e.message : "");
    ASSERT_EQ(glay_context_layout(other.c, &env, &anew, &e), GLAY_OK) << ratio << ": " << (e.message ? e.message : "");
    EXPECT_EQ(lines(now), lines(anew)) << ratio;
    glay_layout_result_unref(now);
    glay_layout_result_unref(anew);
  }
  EXPECT_EQ(gmark_cssom_document_set_compute_context(page.doc, nullptr), GMARK_CSS_OK);
  gmark_css_compute_context_free(computed);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
