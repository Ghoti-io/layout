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

// `menclose` (MathML 4, "Enclose Expression Inside Notation"): the names of its notations, where their strokes are, and the
// box it makes where the caller asks for one. Every expected value is worked by hand from design.md, section 20.

#include "../test_helpers.h"

#include <ghoti.io/layout/math.h>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/math/enclosure_internal.h"
}

#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../math_fonts.h"

namespace {

using Numbers = std::vector<double>;

double Px(GLAY_Unit u) {
  return static_cast<double>(glay_unit_to_raw(u)) / 64;
}

// ---- the names

GLAY_MathNotations named(const std::string & value) {
  return glay__math_notations(value.data(), value.size());
}

// ---- the strokes, about contents 100px wide, 30px over and 10px under their baseline

struct Strokes {
  GLAY_MathStroke all[GLAY_MATH_MAX_STROKES];
  GLAY_MathRoom room{};
  size_t count = 0;
  bool clamped = false;
  explicit Strokes(GLAY_MathNotations n, bool rtl = false, double width = 100, double ascent = 30, double descent = 10, double thickness = 2) {
    GLAY_MathEnclosing e{};
    e.inline_size = U(width);
    e.ascent = U(ascent);
    e.descent = U(descent);
    e.pad_inline = U(8);
    e.pad_block = U(5);
    e.thickness = U(thickness);
    e.rtl = rtl;
    count = glay__math_enclosure(&e, n, all, &room, &clamped);
  }
  Numbers rooms() const {
    return {Px(room.left), Px(room.right), Px(room.over), Px(room.under)};
  }
  Numbers rect(size_t i) const {
    return {Px(all[i].x), Px(all[i].rise), Px(all[i].inline_size), Px(all[i].block_size)};
  }
  Numbers line(size_t i) const {
    return {Px(all[i].x), Px(all[i].rise), Px(all[i].x1), Px(all[i].rise1)};
  }
};

// ---- pages

GLAY_Result match(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static std::map<std::string, const GFNT_Face *> kept;
  const std::string family = query->family_count ? query->families[0] : "";
  const GFNT_Face *& face = kept[family.find('.') == std::string::npos ? "" : family];
  if (!face) {
    face = family.find('.') == std::string::npos ? glay_test_ahem() : math_fonts::pinned("../" + family);
  }
  out->faces = &face;
  out->variations = nullptr;
  out->count = face ? 1 : 0;
  return GLAY_OK;
}

const GLAY_Fonts * fonts() {
  static GLAY_Fonts t{};
  t.size = sizeof t;
  t.match = &match;
  return &t;
}

struct MathPage : Page {
  MathPage(const std::string & body, const std::string & sheet) : Page(body, sheet, false, true, fonts(), nullptr, nullptr, nullptr, nullptr, true) {
    EXPECT_EQ(gmark_cssom_document_register_mathml_presentational_hints(doc, nullptr), GMARK_CSS_OK);
    sync();
  }
};

struct Fragments {
  MathPage page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  explicit Fragments(const std::string & body, const std::string & sheet, uint32_t extensions = GLAY_MATH_EXTENSION_MENCLOSE)
      : page(body, sheet), context(page, false, GLAY_DOCUMENT_NO_QUIRKS, fonts(), nullptr, false, extensions) {
    const GLAY_Environment env = viewport(4000, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  }
  ~Fragments() {
    glay_layout_result_unref(result);
  }
  // The fragment of an element, and where its first child stands in it.
  const GLAY_Fragment * at(const char * selector) const {
    const GMARK_Tree_Node * node = page.el(selector);
    std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(result));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      const GLAY_Box * b = glay_fragment_box(f);
      if (b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        return f;
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    ADD_FAILURE() << selector;
    return nullptr;
  }
  Numbers size(const char * selector) const {
    const GLAY_Fragment * f = at(selector);
    return {Px(glay_fragment_size(f).inline_size), Px(glay_fragment_size(f).block_size)};
  }
  Numbers child(const char * selector) const {
    const GLAY_LogicalOffset o = glay_fragment_child_offset(at(selector), 0);
    return {Px(o.inline_offset), Px(o.block_offset)};
  }
  std::vector<GLAY_MathItem> items(const char * selector) const {
    const GLAY_FragmentMath * m = glay_fragment_math(at(selector));
    return m ? std::vector<GLAY_MathItem>(m->items, m->items + m->count) : std::vector<GLAY_MathItem>();
  }
};

Numbers rect(const GLAY_MathItem & i) {
  return {Px(i.rect.offset.inline_offset), Px(i.rect.offset.block_offset), Px(i.rect.size.inline_size), Px(i.rect.size.block_size)};
}

// The contents: 30px over the baseline and 10px under it.
std::string enclosed(const std::string & id, const std::string & attributes, const std::string & width = "100px") {
  return "<math><menclose id=" + id + " " + attributes + "><mspace width=" + width + " height=30px depth=10px></mspace></menclose></math>";
}

// A formula at 20px in a font whose `ex` is 0.8em (Ahem) has paddings of 8px each way.
const char * const kAhem = "body{font:20px/1 Ahem}math{font:20px Ahem}";
const char * const kBoxes = "body{font:20px/1 Ahem}math{font:10px 'radical-boxes.otf'}";

} // namespace

TEST(MathEnclose, TheNamesOfNotations) {
  const GLAY_MathNotations box = GLAY_MATH_NOTATION_LEFT | GLAY_MATH_NOTATION_RIGHT | GLAY_MATH_NOTATION_TOP | GLAY_MATH_NOTATION_BOTTOM;
  EXPECT_EQ(named(""), 0u);
  EXPECT_EQ(named(" \t\r\n"), 0u);
  EXPECT_EQ(named("box"), box);
  EXPECT_EQ(named("left right top bottom"), box);
  EXPECT_EQ(named("actuarial"), named("top right"));
  EXPECT_EQ(named("madruwb"), named("bottom right"));
  EXPECT_EQ(named("\n CIRCLE\tcircle  RoundedBox "), GLAY_MATH_NOTATION_CIRCLE | GLAY_MATH_NOTATION_ROUNDEDBOX);
  EXPECT_EQ(named("longdiv radical"), GLAY_MATH_NOTATION_LONGDIV | GLAY_MATH_NOTATION_RADICAL);
  EXPECT_EQ(named("text boxes bo box, none"), 0u) << "names that are not known, and a comma is part of one";
  EXPECT_EQ(named(std::string("box\0", 4)), 0u);
  // Each of the others is one notation of its own.
  GLAY_MathNotations seen = 0;
  for (const char * name : {"phasorangle", "updiagonalstrike", "downdiagonalstrike", "verticalstrike", "horizontalstrike", "uparrow", "rightarrow", "downarrow",
           "leftarrow", "northwestarrow", "southwestarrow", "southeastarrow", "northeastarrow", "updownarrow", "leftrightarrow", "northwestsoutheastarrow",
           "northeastsouthwestarrow", "longdiv", "radical", "circle", "roundedbox", "left", "right", "top", "bottom"}) {
    const GLAY_MathNotations n = named(name);
    EXPECT_TRUE(n && !(n & (n - 1)) && !(n & seen)) << name;
    seen |= n;
  }
}

TEST(MathEnclose, TheSidesAreThoseOfOneBox) {
  const Strokes box(named("box")), top(named("top")), left(named("left")), corner(named("left bottom")), three(named("left top right"));
  ASSERT_EQ(box.count, 1u);
  EXPECT_EQ(box.all[0].kind, GLAY_MATH_STROKE_ROUND);
  EXPECT_EQ(box.rect(0), (Numbers{-10, 37, 120, 54}));
  EXPECT_EQ(Px(box.all[0].radius_inline), 0);
  EXPECT_EQ(box.rooms(), (Numbers{10, 10, 7, 7}));
  ASSERT_EQ(top.count, 1u);
  EXPECT_EQ(top.all[0].kind, GLAY_MATH_STROKE_BAR);
  EXPECT_EQ(top.rect(0), (Numbers{-10, 37, 120, 2}));
  EXPECT_EQ(top.rooms(), (Numbers{10, 10, 7, 0}));
  ASSERT_EQ(left.count, 1u);
  EXPECT_EQ(left.rect(0), (Numbers{-10, 37, 2, 54}));
  EXPECT_EQ(left.rooms(), (Numbers{10, 0, 7, 7}));
  // The corner is painted once.
  ASSERT_EQ(corner.count, 2u);
  EXPECT_EQ(corner.rect(0), (Numbers{-10, -15, 120, 2}));
  EXPECT_EQ(corner.rect(1), (Numbers{-10, 37, 2, 52}));
  EXPECT_EQ(three.count, 3u);
  EXPECT_EQ(three.rect(2), (Numbers{108, 35, 2, 52}));
  // Which way a bar runs, which its size alone need not say.
  EXPECT_FALSE(top.all[0].upright);
  EXPECT_TRUE(left.all[0].upright);
  EXPECT_FALSE(three.all[0].upright);
  EXPECT_TRUE(three.all[1].upright);
  EXPECT_TRUE(three.all[2].upright);
  EXPECT_TRUE(Strokes(named("verticalstrike")).all[0].upright);
  EXPECT_FALSE(Strokes(named("horizontalstrike")).all[0].upright);
}

TEST(MathEnclose, TheRoundOnesHoldTheContents) {
  const Strokes round(named("roundedbox")), circle(named("circle")), small(GLAY_MATH_NOTATION_CIRCLE, false, 10, 4, 2);
  ASSERT_EQ(round.count, 1u);
  EXPECT_EQ(round.rect(0), (Numbers{-10, 37, 120, 54}));
  EXPECT_EQ(Px(round.all[0].radius_inline), 10);
  EXPECT_EQ(Px(round.all[0].radius_block), 7);
  // The inside is an ellipse through the corners: the contents times the root of 2, up to 1/64 px.
  ASSERT_EQ(circle.count, 1u);
  EXPECT_EQ(circle.rect(0)[2], 9051.0 / 64 + 4);
  EXPECT_EQ(circle.rect(0)[3], 3621.0 / 64 + 4);
  EXPECT_NEAR(circle.rect(0)[0] + circle.rect(0)[2] / 2, 50, 1.0 / 64);
  EXPECT_NEAR(circle.rect(0)[1] - circle.rect(0)[3] / 2, 10, 1.0 / 64);
  EXPECT_NEAR(Px(circle.all[0].radius_inline), circle.rect(0)[2] / 2, 1.0 / 64);
  for (const double x : {0.0, 100.0}) {
    for (const double y : {30.0, -10.0}) {
      const Numbers r = circle.rect(0);
      const double hx = r[2] / 2 - 2, hy = r[3] / 2 - 2, dx = (x - r[0] - r[2] / 2) / hx, dy = (y - r[1] + r[3] / 2) / hy;
      EXPECT_LE(dx * dx + dy * dy, 1.001) << x << " " << y;
    }
  }
  // About little, the paddings are more.
  EXPECT_EQ(small.rect(0), (Numbers{-10, 11, 30, 20}));
  EXPECT_EQ(small.rooms(), (Numbers{10, 10, 7, 7}));
}

TEST(MathEnclose, AnAngleFollowsTheDirection) {
  const Strokes ltr(named("phasorangle")), rtl(named("phasorangle"), true);
  ASSERT_EQ(ltr.count, 2u);
  EXPECT_EQ(ltr.rect(0), (Numbers{-10, -15, 110, 2}));
  EXPECT_EQ(ltr.line(1), (Numbers{-9, -16, -1, 29}));
  EXPECT_EQ(ltr.rooms(), (Numbers{10, 0, 0, 7}));
  ASSERT_EQ(rtl.count, 2u);
  EXPECT_EQ(rtl.rect(0), (Numbers{0, -15, 110, 2}));
  EXPECT_EQ(rtl.line(1), (Numbers{109, -16, 101, 29}));
  EXPECT_EQ(rtl.rooms(), (Numbers{0, 10, 0, 7}));
  // Nothing else does.
  const GLAY_MathNotations rest = (((GLAY_MathNotations)1 << 23) - 1) & ~GLAY_MATH_NOTATION_PHASORANGLE;
  const Strokes a(rest), b(rest, true);
  ASSERT_EQ(a.count, b.count);
  EXPECT_EQ(std::memcmp(a.all, b.all, a.count * sizeof a.all[0]), 0);
}

TEST(MathEnclose, StrikesAndArrowsTakeNoRoom) {
  const Strokes up(named("updiagonalstrike")), down(named("downdiagonalstrike")), vertical(named("verticalstrike")), across(named("horizontalstrike"));
  EXPECT_EQ(up.line(0), (Numbers{0, -10, 100, 30}));
  EXPECT_EQ(down.line(0), (Numbers{0, 30, 100, -10}));
  EXPECT_EQ(vertical.rect(0), (Numbers{49, 30, 2, 40}));
  EXPECT_EQ(across.rect(0), (Numbers{0, 11, 100, 2}));
  const struct {
    const char * name;
    Numbers line;
    size_t count;
  } arrows[] = {
      {"uparrow", {50, -10, 50, 30}, 3},
      {"downarrow", {50, 30, 50, -10}, 3},
      {"rightarrow", {0, 10, 100, 10}, 3},
      {"leftarrow", {100, 10, 0, 10}, 3},
      {"northeastarrow", {0, -10, 100, 30}, 3},
      {"northwestarrow", {100, -10, 0, 30}, 3},
      {"southeastarrow", {0, 30, 100, -10}, 3},
      {"southwestarrow", {100, 30, 0, -10}, 3},
      {"updownarrow", {50, -10, 50, 30}, 5},
      {"leftrightarrow", {0, 10, 100, 10}, 5},
      {"northwestsoutheastarrow", {0, 30, 100, -10}, 5},
      {"northeastsouthwestarrow", {0, -10, 100, 30}, 5},
  };
  for (const auto & c : arrows) {
    const Strokes s(named(c.name));
    ASSERT_EQ(s.count, c.count) << c.name;
    EXPECT_EQ(s.line(0), c.line) << c.name;
    EXPECT_EQ(s.rooms(), (Numbers{0, 0, 0, 0})) << c.name;
    // Each stroke of a head starts at an end of the arrow and is 8px long, back along it and to either side.
    double turn = 0;
    for (size_t i = 1; i < s.count; i++) {
      const Numbers h = s.line(i);
      const size_t tip = i <= 2 ? 2 : 0, tail = 2 - tip;
      EXPECT_EQ((Numbers{h[0], h[1]}), (Numbers{c.line[tip], c.line[tip + 1]})) << c.name << i;
      const double dx = h[2] - h[0], dy = h[3] - h[1], ax = c.line[tail] - c.line[tip], ay = c.line[tail + 1] - c.line[tip + 1];
      EXPECT_NEAR(dx * dx + dy * dy, 64, 0.5) << c.name << i;
      EXPECT_NEAR((dx * ax + dy * ay) / std::sqrt((dx * dx + dy * dy) * (ax * ax + ay * ay)), 0.866, 0.005) << c.name << i;
      turn += dx * ay - dy * ax > 0 ? 1 : -1;
    }
    EXPECT_EQ(turn, 0) << c.name << ": one to each side";
  }
  // In a short one they are half as long as it is.
  const Strokes little(named("rightarrow"), false, 8);
  const Numbers h = little.line(1);
  EXPECT_NEAR((h[2] - h[0]) * (h[2] - h[0]) + (h[3] - h[1]) * (h[3] - h[1]), 16, 0.5);
}

TEST(MathEnclose, AllAtOnceAndAtTheEndsOfTheRange) {
  const GLAY_MathNotations all = ((GLAY_MathNotations)1 << 23) - 1;
  const GLAY_MathNotations three = all & ~GLAY_MATH_NOTATION_LEFT;
  const Strokes one(all), most(three);
  EXPECT_EQ(most.count, static_cast<size_t>(GLAY_MATH_MAX_STROKES));
  EXPECT_EQ(one.count, static_cast<size_t>(GLAY_MATH_MAX_STROKES) - 2) << "a box is one stroke";
  EXPECT_FALSE(most.clamped);
  // The room is the greatest that one of them takes.
  EXPECT_EQ(one.rooms(), Strokes(named("circle")).rooms());
  // No thickness is no stroke and no room, and nothing to strike is no strike.
  EXPECT_EQ(Strokes(all, false, 100, 30, 10, 0).count, 0u);
  EXPECT_EQ(Strokes(all, false, 100, 30, 10, -2).rooms(), (Numbers{0, 0, 0, 0}));
  EXPECT_EQ(Strokes(all & ~(((GLAY_MathNotations)1 << 7) - 1), false, 0, 0, 0).count, 0u);
  EXPECT_EQ(Strokes(all, false, 100, 5, -9).rooms(), Strokes(all, false, 100, 5, -5).rooms()) << "contents of less than no height";
  const double far = 33554431;
  for (const double w : {0.0, far}) {
    for (const double a : {-far, 0.0, far}) {
      for (const double d : {-far, 0.0, far}) {
        for (const double t : {0.015625, far}) {
          const Strokes s(three, false, w, a, d, t);
          EXPECT_LE(s.count, static_cast<size_t>(GLAY_MATH_MAX_STROKES));
          for (const double r : s.rooms()) {
            EXPECT_GE(r, 0);
          }
        }
      }
    }
  }
}

// MathML Core has no such element, and an unknown one is a row.
TEST(MathEnclose, ItIsARowUnlessItIsAskedFor) {
  const std::string body = enclosed("a", "notation='box longdiv'") + "<math><mrow id=b><mspace width=100px height=30px depth=10px></mspace></mrow></math>";
  const Fragments core(body, kAhem, 0), more(body, kAhem);
  EXPECT_EQ(core.size("#a"), core.size("#b"));
  EXPECT_EQ(core.size("#a"), (Numbers{100, 40}));
  EXPECT_TRUE(core.items("#a").empty());
  EXPECT_EQ(more.size("#b"), (Numbers{100, 40}));
  EXPECT_FALSE(more.items("#a").empty());
  EXPECT_TRUE(core.context.refused.features.empty());
  EXPECT_TRUE(more.context.refused.features.empty());
  // Without a notation it draws nothing and has no room for it.
  for (const char * attributes : {"", "notation=''", "notation='nothing known'"}) {
    const Fragments l(enclosed("a", attributes), kAhem);
    EXPECT_EQ(l.size("#a"), (Numbers{100, 40})) << attributes;
    EXPECT_TRUE(l.items("#a").empty()) << attributes;
  }
  // An option that is not known is refused, not ignored.
  MathPage p(body, kAhem);
  GLAY_ContextOptions o = glay_context_options_default();
  GLAY_Context * c = nullptr;
  GLAY_Error e{};
  o.tree = p.t();
  o.registry = registry();
  o.math_extensions = 1u << 31;
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "math_extensions");
}

TEST(MathEnclose, ABoxAboutItsContents) {
  const Fragments l(enclosed("a", "notation=box") + enclosed("b", "notation='box updiagonalstrike'") + enclosed("c", "notation='LEFT' dir=rtl") +
          enclosed("d", "notation=phasorangle dir=rtl") + enclosed("e", "notation=box style='padding:3px 0 0 5px;width:400px'"),
      kAhem);
  const std::vector<GLAY_MathItem> a = l.items("#a"), b = l.items("#b"), c = l.items("#c"), d = l.items("#d"), e = l.items("#e");
  ASSERT_EQ(a.size(), 1u);
  const double t = Px(a[0].thickness);
  EXPECT_GT(t, 0);
  EXPECT_EQ(l.size("#a"), (Numbers{116 + 2 * t, 56 + 2 * t}));
  EXPECT_EQ(rect(a[0]), (Numbers{0, 0, 116 + 2 * t, 56 + 2 * t}));
  EXPECT_EQ(l.child("#a"), (Numbers{8 + t, 8 + t}));
  // The strike is over the contents, as if the box were not there.
  ASSERT_EQ(b.size(), 2u);
  EXPECT_EQ(b[1].kind, GLAY_MATH_ITEM_LINE);
  EXPECT_EQ((Numbers{Px(b[1].from.inline_offset), Px(b[1].from.block_offset)}), (Numbers{8 + t, 48 + t}));
  EXPECT_EQ((Numbers{Px(b[1].to.inline_offset), Px(b[1].to.block_offset)}), (Numbers{108 + t, 8 + t}));
  // Left is left; offsets are from the right edge here.
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(l.size("#c")[0], 108 + t);
  EXPECT_EQ(rect(c[0]), (Numbers{108, 0, t, 56 + 2 * t}));
  EXPECT_EQ(l.child("#c")[0], 0);
  // The angle is at the start of the line.
  ASSERT_EQ(d.size(), 2u);
  EXPECT_EQ(rect(d[0]), (Numbers{0, 48, 108 + t, t}));
  EXPECT_LT(Px(d[1].from.inline_offset), 1 + t);
  EXPECT_EQ(l.child("#d")[0], 8 + t);
  // The box model is around it, and a width that is given does not stretch it.
  ASSERT_EQ(e.size(), 1u);
  EXPECT_EQ(rect(e[0]), (Numbers{5, 3, 116 + 2 * t, 56 + 2 * t}));
  EXPECT_EQ(l.size("#e")[0], 405);
}

// The signs are glyphs: `radical` is laid out as `msqrt`, "those elements should be used instead".
TEST(MathEnclose, ARadicalIsARoot) {
  const std::string space = "<mspace width=30px height=5px depth=2px></mspace>";
  const Fragments l("<math><menclose id=a notation=radical>" + space + "</menclose></math><math><msqrt id=b>" + space + "</msqrt></math>" +
          "<math dir=rtl><menclose id=c notation=radical>" + space + "</menclose></math><math dir=rtl><msqrt id=d>" + space + "</msqrt></math>" +
          "<math><menclose id=e notation='radical circle'>" + space + "</menclose></math>",
      kBoxes);
  for (const auto & [one, other] : {std::pair<const char *, const char *>("#a", "#b"), {"#c", "#d"}}) {
    const std::vector<GLAY_MathItem> a = l.items(one), b = l.items(other);
    EXPECT_EQ(l.size(one), l.size(other)) << one;
    EXPECT_EQ(l.child(one), l.child(other)) << one;
    ASSERT_EQ(a.size(), 2u) << one;
    ASSERT_EQ(b.size(), 2u) << one;
    for (size_t i = 0; i < 2; i++) {
      EXPECT_EQ(a[i].kind, b[i].kind) << one << i;
      EXPECT_EQ(rect(a[i]), rect(b[i])) << one << i;
    }
  }
  // Each as if the other were not there: the sign meets the contents still.
  const std::vector<GLAY_MathItem> e = l.items("#e");
  ASSERT_EQ(e.size(), 3u);
  EXPECT_EQ(rect(e[1])[0] + rect(e[1])[2], l.child("#e")[0]);
  EXPECT_EQ(rect(e[2])[0], l.child("#e")[0]);
}

TEST(MathEnclose, ALongDivision) {
  const Fragments l("<math><menclose id=a notation=longdiv><mspace width=2000px height=900px depth=300px></mspace></menclose></math>"
                    "<math dir=rtl><menclose id=b notation=longdiv><mspace width=2000px height=900px depth=300px></mspace></menclose></math>"
                    "<math><menclose id=c notation=longdiv><mspace width=2000px height=500px></mspace></menclose></math>",
      "body{font:20px/1 Ahem}math{font:1000px 'STIXTwoMath-Regular.otf'}");
  const std::vector<GLAY_MathItem> a = l.items("#a"), b = l.items("#b"), c = l.items("#c");
  ASSERT_EQ(a.size(), 2u);
  EXPECT_EQ(a[0].kind, GLAY_MATH_ITEM_GLYPHS);
  EXPECT_EQ(a[1].kind, GLAY_MATH_ITEM_BAR);
  EXPECT_FALSE(a[1].upright);
  // The sign is before the contents and the bar over them, both from the top.
  EXPECT_EQ(rect(a[0])[0], 0);
  EXPECT_EQ(rect(a[0])[1], 0);
  EXPECT_EQ(rect(a[1])[1], 0);
  EXPECT_EQ(rect(a[0])[2], rect(a[1])[0]);
  EXPECT_EQ(rect(a[1])[2], 2000);
  EXPECT_EQ(rect(a[1])[3], 68);
  EXPECT_EQ(l.child("#a")[0], rect(a[1])[0]);
  EXPECT_GE(rect(a[0])[3], 1200 + l.child("#a")[1]) << "as high as the contents and the bar";
  EXPECT_GT(l.child("#a")[1], 68);
  EXPECT_EQ(l.size("#a"), (Numbers{rect(a[0])[2] + 2000, rect(a[0])[3]}));
  // The font's division sign has no form as tall as that, so it was a parenthesis; where it reaches it is taken.
  ASSERT_EQ(c.size(), 2u);
  EXPECT_EQ(rect(c[0])[3], 1043);
  EXPECT_NE(rect(c[0])[2], rect(a[0])[2]);
  // It is at the left in either direction.
  ASSERT_EQ(b.size(), 2u);
  EXPECT_EQ(rect(b[0])[0], 2000);
  EXPECT_EQ(l.child("#b")[0], 0);
}

// The formula around it is told its size, which is measured as it is laid out.
TEST(MathEnclose, ItIsAsWideAsItWasMeasured) {
  for (const char * notation : {"box", "circle", "roundedbox", "phasorangle", "left", "top", "uparrow", "box circle radical longdiv"}) {
    for (const char * dir : {"ltr", "rtl"}) {
      const Fragments l("<div style='width:min-content' id=w><math dir=" + std::string(dir) + ">" + "<menclose id=a notation='" + notation +
              "'><mspace width=100px height=30px depth=10px></mspace></menclose></math></div>",
          kBoxes);
      EXPECT_GE(l.size("#w")[0], l.size("#a")[0]) << notation;
      EXPECT_GE(l.size("#a")[0], 100) << notation;
      if (!std::strstr(notation, "radical")) {
        EXPECT_EQ(l.size("#w")[0], l.size("#a")[0]) << notation;
      }
    }
  }
}

TEST(MathEnclose, AnEditIsLaidOutAsFromScratch) {
  const std::string body = "<math><mrow><menclose id=e0 notation=box><mi id=e1>X</mi><menclose id=e2><mo id=e3>(</mo><mspace id=e4 width=9px height=50px></mspace>"
                           "</menclose></menclose><mo id=e5>)</mo></mrow></math>";
  const char * const values[] = {"", "box", "circle phasorangle", "radical", "longdiv left", "northeastarrow", "junk", "updownarrow bottom"};
  std::mt19937 rng(20261222);
  MathPage live(body, kBoxes), shadow(body, kBoxes);
  Context cx(live, false, GLAY_DOCUMENT_NO_QUIRKS, fonts(), nullptr, false, GLAY_MATH_EXTENSION_MENCLOSE);
  const auto flat = [](GLAY_Context * c) {
    std::vector<int64_t> out;
    const GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
    std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
    while (!todo.empty()) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      out.push_back(glay_unit_to_raw(glay_fragment_size(f).inline_size));
      out.push_back(glay_unit_to_raw(glay_fragment_size(f).block_size));
      const GLAY_FragmentMath * m = glay_fragment_math(f);
      for (size_t i = 0; m && i < m->count; i++) {
        out.push_back(m->items[i].kind);
        for (const double v : rect(m->items[i])) {
          out.push_back(static_cast<int64_t>(v * 64));
        }
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        out.push_back(glay_unit_to_raw(glay_fragment_child_offset(f, i).inline_offset));
        out.push_back(glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset));
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    glay_layout_result_unref(res);
    return out;
  };
  std::vector<int64_t> last = flat(cx.c);
  size_t moved = 0;
  for (int step = 0; step < 80; step++) {
    const char * const sel = rng() % 2 ? "#e0" : "#e2";
    const char * const value = values[rng() % (sizeof values / sizeof values[0])];
    for (Page * p : {static_cast<Page *>(&live), static_cast<Page *>(&shadow)}) {
      ASSERT_EQ(gmark_tree_element_set_attribute(p->el(sel), nullptr, nullptr, "notation", value, std::strlen(value)), GMARK_TREE_OK);
      p->sync();
    }
    const GLAY_Change change{live.el(sel), GLAY_CHANGE_CHILDREN};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    const std::vector<int64_t> got = flat(cx.c);
    Context fresh(shadow, false, GLAY_DOCUMENT_NO_QUIRKS, fonts(), nullptr, false, GLAY_MATH_EXTENSION_MENCLOSE);
    ASSERT_EQ(got, flat(fresh.c)) << step << sel << value;
    moved += got != last;
    last = got;
  }
  EXPECT_GT(moved, 40u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
