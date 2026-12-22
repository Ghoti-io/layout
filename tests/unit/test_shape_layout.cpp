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

// CSS Shapes 1 in a page: lines beside the float areas of floats and of initial letters, the images a caller draws, the limits, and
// the layout again of what a shape or an image changed. The areas themselves are test_shape_outside.cpp's.

#include "../test_helpers.h"

extern "C" {
#include "../../src/core/fragment_internal.h"
}

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

// What the caller's image_alpha gives.
struct Alpha {
  enum Fault { NONE, INVALID, NO_ALPHA, SHORT_ROWS, FAILS };
  Fault fault = NONE;
  double part = 0.5; // the share of each row that is opaque, from the left
  uint64_t most = 0; // the most pixels asked for in one call
  int calls = 0;
  std::vector<uint8_t> bytes;

  static GLAY_Result draw(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, uint32_t width, uint32_t height, const uint8_t ** alpha,
      size_t * stride, bool * valid, GLAY_Error * error);
};

Alpha g_alpha;

GLAY_Result Alpha::draw(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, uint32_t width, uint32_t height, const uint8_t ** alpha,
    size_t * stride, bool * valid, GLAY_Error * error) {
  g_alpha.calls++;
  g_alpha.most = std::max(g_alpha.most, (uint64_t)width * height);
  switch (g_alpha.fault) {
    case INVALID: *valid = false; return GLAY_OK;
    case NO_ALPHA: return GLAY_OK;
    case FAILS: error->message = "no memory for the image"; return GLAY_ERR_OOM;
    default: break;
  }
  g_alpha.bytes.assign((size_t)width * height, 0);
  for (uint32_t y = 0; y < height; y++) {
    std::fill_n(g_alpha.bytes.begin() + (size_t)y * width, (size_t)(g_alpha.part * width), (uint8_t)255);
  }
  *alpha = g_alpha.bytes.data();
  *stride = g_alpha.fault == SHORT_ROWS ? width - 1 : width;
  return GLAY_OK;
}

// A page whose table draws images, and a context over it.
struct Drawn {
  Page page;
  GLAY_StyledTree table;
  GLAY_Limits limits{};
  Refused refused;
  GLAY_Context * c = nullptr;
  Drawn(const std::string & body, const std::string & sheet, bool draws = true, uint64_t steps = 0, uint64_t pixels = 0) : page(body, sheet) {
    table = *page.t();
    table.image_alpha = draws ? &Alpha::draw : nullptr;
    limits.max_shape_steps = steps;
    limits.max_shape_pixels = pixels;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = &table;
    o.registry = registry();
    o.limits = &limits;
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &refused;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  }
  Drawn(const Drawn &) = delete;
  Drawn & operator=(const Drawn &) = delete;
  ~Drawn() {
    glay_context_destroy(c);
  }
  GLAY_Result result() {
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport(300, 600);
    GLAY_Result r = glay_context_layout(c, &env, &res, nullptr);
    glay_layout_result_unref(res);
    return r;
  }
  // Every fragment's place and size, in preorder.
  std::vector<int32_t> flat() {
    std::vector<int32_t> out;
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    GLAY_Environment env = viewport(300, 600);
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
    std::function<void(const GLAY_Fragment *)> walk = [&](const GLAY_Fragment * f) {
      GLAY_LogicalSize s = glay_fragment_size(f);
      out.insert(out.end(), {glay_unit_to_raw(s.inline_size), glay_unit_to_raw(s.block_size)});
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
        out.insert(out.end(), {glay_unit_to_raw(at.inline_offset), glay_unit_to_raw(at.block_offset)});
        walk(glay_fragment_child(f, i));
      }
    };
    if (res) {
      walk(glay_layout_result_fragment(res));
    }
    glay_layout_result_unref(res);
    return out;
  }
  // Where an element's fragment is, in px from the page's corner: every box here is in a horizontal, left-to-right flow but where a test says.
  std::vector<double> at(const char * selector) {
    std::vector<double> out;
    const void * node = page.el(selector);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport(300, 600);
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
    std::function<void(const GLAY_Fragment *, double, double)> walk = [&](const GLAY_Fragment * f, double x, double y) {
      const GLAY_Box * b = glay_fragment_box(f);
      if (b && glay_box_node(b) == node) {
        out = {x, y};
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
        walk(glay_fragment_child(f, i), x + glay_unit_to_px(o.inline_offset), y + glay_unit_to_px(o.block_offset));
      }
    };
    if (res) {
      walk(glay_layout_result_fragment(res), 0, 0);
    }
    glay_layout_result_unref(res);
    return out;
  }
};

const char * const kSheet =
    "body{width:300px;font:10px/10px Ahem} .f{float:left;width:100px;height:100px} i{display:inline-block;width:20px;height:20px;vertical-align:top}"
    ".l{initial-letter:3;initial-letter-wrap:all;display:inline-block;width:60px;height:30px;vertical-align:top}";

const char * const kImage = "shape-outside:url(a.png)";

std::string Float(const std::string & style, const std::string & after = "<i id=t></i>") {
  return "<div class=f style='" + style + "'></div>" + after;
}

std::vector<double> Where(const std::string & body, const char * selector = "#t") {
  Drawn d(body, kSheet);
  return d.at(selector);
}

using P = std::vector<double>;

} // namespace

TEST(ShapeLayout, ALineIsBesideTheAreaAndNotTheBox) {
  EXPECT_EQ(Where(Float("")), (P{100, 0}));
  EXPECT_EQ(Where(Float("shape-outside:inset(0 60px 0 0)")), (P{40, 0}));
  // The furthest of a slope is at the line's far edge, of a circle inside the line.
  EXPECT_EQ(Where(Float("shape-outside:polygon(0 0,100px 100px,0 100px)")), (P{20, 0}));
  EXPECT_EQ(Where(Float("shape-outside:circle(10px at 50px 10px)")), (P{60, 0}));
  // `ellipse()` of one radius means nothing: the margin box.
  EXPECT_EQ(Where(Float("shape-outside:ellipse(10px at 0 0)")), (P{100, 0}));
  EXPECT_EQ(Where(Float("shape-outside:ellipse(closest-side closest-side at 20px 20px)")), (P{40, 0}));
  EXPECT_EQ(Where(Float("float:right;shape-outside:inset(0 0 0 60px)", "<div style='direction:rtl'><i id=t></i></div>")), (P{40, 0})); // (from the line's start, the right)
}

TEST(ShapeLayout, ALineGoesDownToWhereItFits) {
  const char * wide = "<i id=t style='width:250px'></i>";
  EXPECT_EQ(Where(Float("", wide)), (P{0, 100}));
  EXPECT_EQ(Where(Float("shape-outside:polygon(0 0,100px 0,0 100px)", wide)), (P{50, 50}));
  // An empty area is beside nothing.
  EXPECT_EQ(Where(Float("shape-outside:polygon(0 0,0 0,0 0)", wide)), (P{0, 0}));
}

// A piece that makes its line taller than the room beside a shape has for it goes on; what stays has the room of its own height.
TEST(ShapeLayout, ATallPieceLeavesTheLine) {
  const char * three = "<i id=a style='width:60px;height:12px'></i><i id=b style='width:60px;height:12px'></i><i id=t style='width:60px;height:36px'></i>";
  const std::string f = "<div style='width:200px;line-height:0;font-size:0'>" +
      Float("width:120px;height:120px;shape-outside:circle()", three) + "</div>";
  EXPECT_EQ(Where(f, "#a"), (P{96, 0}));
  EXPECT_EQ(Where(f, "#b"), (P{108, 12}));
  EXPECT_EQ(Where(f), (P{120, 24}));
}

TEST(ShapeLayout, AnImageIsDrawnByTheCaller) {
  g_alpha = Alpha{};
  EXPECT_EQ(Where(Float(kImage)), (P{50, 0}));
  EXPECT_EQ(g_alpha.most, 10000u);
  EXPECT_EQ(Where(Float(std::string(kImage) + ";shape-margin:7px;margin-right:9px")), (P{57, 0}));
  g_alpha.part = 0;
  EXPECT_EQ(Where(Float(kImage)), (P{0, 0}));
  g_alpha.fault = Alpha::INVALID;
  EXPECT_EQ(Where(Float(kImage)), (P{100, 0}));
  for (auto [fault, says] : {std::pair{Alpha::NO_ALPHA, GLAY_ERR_INVALID}, {Alpha::SHORT_ROWS, GLAY_ERR_INVALID}, {Alpha::FAILS, GLAY_ERR_OOM}}) {
    g_alpha.fault = fault;
    Drawn d(Float(kImage), kSheet);
    EXPECT_EQ(d.result(), says) << fault;
  }
  g_alpha = Alpha{};
}

TEST(ShapeLayout, AnImageNothingDrawsIsRefused) {
  const std::string said = "shape-outside: an image, with no image_alpha callback in the styled tree (-)";
  for (const std::string & body : {Float(kImage), Float(std::string("float:none;") + kImage),
           std::string("<div><span class=l style='") + kImage + "'></span>X</div>", std::string("<div><span class=l style='initial-letter-wrap:none;") + kImage + "'></span>X</div>"}) {
    Drawn d(body, kSheet, false);
    ASSERT_EQ(d.result(), GLAY_OK);
    const bool reads = body.find(":none;") == std::string::npos;
    EXPECT_EQ(std::count(d.refused.features.begin(), d.refused.features.end(), said) > 0, reads) << body;
  }
}

TEST(ShapeLayout, TheLimitsHold) {
  g_alpha = Alpha{};
  {
    Drawn d(Float(std::string(kImage) + ";width:100000px;height:100000px"), kSheet, true, 0, 5000);
    EXPECT_EQ(d.result(), GLAY_OK);
    EXPECT_GT(g_alpha.most, 1000u);
    EXPECT_LE(g_alpha.most, 5000u);
  }
  const std::string slope = Float("height:100000px;shape-outside:polygon(0 0,100px 0,0 100%)", "<i style='width:250px'></i>");
  Drawn few(slope, kSheet, true, 10), all(slope, kSheet);
  EXPECT_EQ(few.result(), GLAY_ERR_LIMIT);
  EXPECT_EQ(all.result(), GLAY_OK);
}

// Lines beside as many contours: the steps, all of them counted, grow as the lines do.
TEST(ShapeLayout, LinesBesideShapesAreLinear) {
  auto steps = [](int n) {
    std::string body;
    for (int i = 0; i < n; i++) {
      body += Float("clear:left;height:20px;shape-outside:ellipse(50% 50%)", "") + "<i></i> <i style='width:230px;height:9px'></i> ";
    }
    Drawn d(body, kSheet);
    EXPECT_EQ(d.result(), GLAY_OK);
    return (double)glay_context_stats(d.c).float_steps;
  };
  const double small = steps(100), large = steps(400);
  EXPECT_GT(small, 1000);
  EXPECT_LT(large, 6 * small) << small << " and " << large;
}

// What an initial letter takes of the lines of the blocks after its own is what it takes of its own lines there (CSS Inline 3, 7.9.2).
TEST(ShapeLayout, ALettersOutlineGoesOnBesideTheNextBlocks) {
  const auto letter = [](const char * shape) { return std::string("<div><span class=l style='shape-outside:") + shape + "'></span>X</div>"; };
  const char * next = "<div><i id=t style='height:10px'></i></div>";
  EXPECT_EQ(Where(letter("polygon(0 0,60px 0,0 30px)") + next), (P{36, 12})); // (30px high on lines whose cap height is 28px, it moves them down 2px)
  EXPECT_EQ(Where(letter("polygon(0 0,60px 0,0 30px)") + "<div>X</div>" + next), (P{16, 22}));
  EXPECT_EQ(Where("<div style='direction:rtl'>" + letter("polygon(0 0,60px 0,60px 30px)") + next + "</div>"), (P{36, 12})); // (from the right)
  // Glyphs: at 35px Ahem's X is 28px above the baseline and 7px below it, and its E acute stops at the baseline, 28px down.
  const std::string glyphs = "<div><span style='initial-letter:3;initial-letter-wrap:all'>X\u00c9</span>X</div><div>X</div>";
  EXPECT_EQ(Where(glyphs + next), (P{70, 20}));
  EXPECT_EQ(Where(glyphs + "<div>X</div>" + next), (P{35, 30}));
  EXPECT_EQ(Where(glyphs + "<div>X</div><div>X</div>" + next), (P{0, 40}));
}

// CSS Inline 3, 7.7: under `all`, and on the first line under `first`, the shape of an initial letter in place of its outline.
TEST(ShapeLayout, AnInitialLettersShape) {
  auto letter = [](const std::string & style, const std::string & block = "") {
    return "<div style='" + block + "'><span class=l id=l style='shape-outside:polygon(0 0,60px 30px,0 30px);" + style +
        "'></span><i id=a style='height:10px'></i><br><i id=t style='height:10px'></i></div>";
  };
  // (The letter reaches 2 px above the first line, 28 px from the body's cap height to its third baseline: the slope is 2 px further.)
  EXPECT_EQ(Where(letter(""), "#a"), (P{24, 2}));
  EXPECT_EQ(Where(letter("")), (P{44, 12}));
  EXPECT_EQ(Where(letter("initial-letter-wrap:first"), "#a"), (P{24, 2}));
  EXPECT_EQ(Where(letter("initial-letter-wrap:first")), (P{60, 12}));
  EXPECT_EQ(Where(letter("initial-letter-wrap:none"), "#a"), (P{60, 2}));
  // Grown by `shape-margin`, and clipped to the margin box.
  EXPECT_EQ(Where(letter("shape-outside:inset(0 30px 0 0);shape-margin:5px")), (P{35, 12}));
  EXPECT_EQ(Where(letter("shape-outside:inset(0);shape-margin:5px;margin-right:3px")), (P{63, 12}));
  // Its glyphs' outline grows by it too.
  auto text = [](const char * margin) {
    return Where(std::string("<div><span id=l style='initial-letter:3;initial-letter-wrap:all;margin-right:20px;shape-margin:") + margin +
        "'>X</span><i id=a></i><br><i id=t></i></div>");
  };
  EXPECT_EQ(text("0"), (P{35, 20}));
  EXPECT_EQ(text("4px"), (P{39, 20}));
  // A line that has no room goes down along the shape.
  EXPECT_EQ(Where("<div><span class=l style='width:200px;shape-outside:polygon(0 0,200px 0,0 200px)'></span><i id=a style='height:1px'></i>"
                  "<br><i id=t style='width:110px;height:1px'></i></div>"),
      (P{188, 12}));
  EXPECT_EQ(Where("<div><span class=l style='width:200px;shape-outside:polygon(0 0,200px 0,0 200px)'></span><i id=a style='height:1px'></i>"
                  "<br><i id=t style='width:120px;height:1px'></i></div>"),
      (P{180, 20}));
}

// An initial letter is at its line's start also where that is on the right and the line comes nearer than its box.
TEST(ShapeLayout, AnInitialLetterStaysAtTheStart) {
  const char * tail = "'></span><i style='height:10px'></i></div>";
  for (const char * wrap : {"none", "all", "first", "-10px"}) {
    EXPECT_EQ(Where(std::string("<div style='direction:rtl'><span class=l id=t style='shape-outside:polygon(60px 0,60px 30px,0 30px);initial-letter-wrap:") +
                  wrap + tail),
        (P{0, 0}))
        << wrap; // (an offset is from the start in a right-to-left line)
  }
}

// What a shape or an image changes is laid out again, and as in a new context (seen by the boxes in the text: text is no fragment).
TEST(ShapeLayout, AChangedImageIsLaidOutAgain) {
  g_alpha = Alpha{};
  for (const std::string & body : {"<div id=f class=f style='" + std::string(kImage) + "'></div><p>X<i></i> X<i></i></p><div style='display:flow-root'><i></i></div>X<i></i> <i></i>",
           "X<i></i> <span id=f class=f style='" + std::string(kImage) + "'></span> X<i></i> <i></i> X<i></i>",
           "<div><span id=f class=l style='" + std::string(kImage) + "'></span>X<i></i> X<i></i> <i></i> <i></i> X<i></i> X<i></i> <i></i> X<i></i> X<i></i> X<i></i> X<i></i></div>"}) {
    g_alpha.part = 0.5;
    Drawn live(body, kSheet);
    const std::vector<int32_t> before = live.flat();
    g_alpha.part = 0.2;
    GLAY_Change change{live.page.el("#f"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(live.c, &change, 1, nullptr), GLAY_OK);
    const std::vector<int32_t> after = live.flat();
    Drawn fresh(body, kSheet);
    EXPECT_NE(before, after) << body;
    EXPECT_EQ(after, fresh.flat()) << body;
  }
  g_alpha = Alpha{};
}

TEST(ShapeLayout, IncrementalEqualsScratch) {
  const char * body =
      "<div id=e0 class=f></div><p id=e1>X<i></i> <i></i> X<i></i> <span id=e2 class=f></span>X<i></i> X<i></i> X<i></i> X<i></i></p><div id=e3><div id=e4 class=f></div>X<i></i> X<i></i></div>"
      "<div id=e5>X<i></i> <i></i> <i></i> <i></i> X<i></i></div><div id=e6><span id=e7 class=l></span>X<i></i> <i></i> X<i></i> X<i></i> <i></i> <i></i> X<i></i> X<i></i></div>";
  const std::string sheet = std::string(kSheet) +
      ".s1{shape-outside:circle(30%)} .s2{shape-outside:polygon(0 0,100% 100%,0 100%)} .s3{shape-outside:url(a.png)} .s4{shape-outside:inset(10px 40px 0 0 round 20px)}"
      ".s5{shape-outside:border-box;border-radius:50%} .m{shape-margin:8px;margin-right:12px} .t{shape-image-threshold:.5} .r{float:right} .n{float:none}"
      ".w{width:150px} .h{height:37px} .c{clear:both} .fr{display:flow-root}";
  const char * const classes[] = {"f s1", "f s2", "f s3", "f s4", "f s5", "f r s2", "f r s3", "m", "t", "n", "w", "h", "c", "fr", "l s2", "l s3", ""};
  std::mt19937 rng(20261222);
  size_t compared = 0, hits = 0;
  g_alpha = Alpha{};
  for (int seq = 0; seq < 8; seq++) {
    Drawn live(body, sheet);
    std::vector<std::string> have(8);
    std::string said;
    (void)live.flat();
    for (int step = 0; step < 16; step++) {
      const size_t at = rng() % 8;
      const std::string sel = "#e" + std::to_string(at);
      if (rng() % 5 == 0) {
        g_alpha.part = (double)(rng() % 5) / 4; // the image changed: every element that may show it is told of
        said += "image; ";
        std::vector<GLAY_Change> all;
        for (int i = 0; i < 8; i++) {
          all.push_back({live.page.el(("#e" + std::to_string(i)).c_str()), GLAY_CHANGE_STYLE});
        }
        ASSERT_EQ(glay_context_changed(live.c, all.data(), all.size(), nullptr), GLAY_OK);
      }
      std::string cls = classes[rng() % (sizeof classes / sizeof classes[0])];
      cls += std::string(" ") + classes[rng() % (sizeof classes / sizeof classes[0])];
      have[at] = cls;
      said += sel + "=" + cls + "; ";
      ASSERT_EQ(gmark_tree_element_set_attribute(live.page.el(sel.c_str()), nullptr, nullptr, "class", cls.data(), cls.size()), GMARK_TREE_OK);
      live.page.sync();
      GLAY_Change change{live.page.el(sel.c_str()), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(live.c, &change, 1, nullptr), GLAY_OK);
      const uint64_t was = glay_context_stats(live.c).cache_hits;
      const std::vector<int32_t> got = live.flat();
      hits += glay_context_stats(live.c).cache_hits > was;
      Drawn fresh(body, sheet);
      for (size_t i = 0; i < 8; i++) {
        if (!have[i].empty()) {
          ASSERT_EQ(gmark_tree_element_set_attribute(fresh.page.el(("#e" + std::to_string(i)).c_str()), nullptr, nullptr, "class", have[i].data(), have[i].size()), GMARK_TREE_OK);
        }
      }
      fresh.page.sync();
      ASSERT_EQ(got, fresh.flat()) << "sequence " << seq << " step " << step << ": " << said;
      compared++;
    }
  }
  EXPECT_EQ(compared, 128u);
  EXPECT_GT(hits, 20u) << "the cache answered too rarely for the comparison to measure it";
  g_alpha = Alpha{};
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
