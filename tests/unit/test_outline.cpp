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

// The outline of a basic shape (outline.c) read from values made by hand, which no parser stands before: a value that is no
// shape is reported as one and is not an error, whatever its tree.

#include "test_helpers.h"

#include "../../src/flow/outline.h"

#include <deque>
#include <random>
#include <string>
#include <vector>

namespace {

// A value and what it points into.
struct Values {
  std::deque<std::string> texts;
  std::deque<std::vector<GMARK_CSS_Value>> lists;
  GMARK_CSS_Value text(GMARK_CSS_Val_Kind kind, const std::string & s) {
    GMARK_CSS_Value v{};
    texts.push_back(s);
    v.kind = kind;
    v.text.data = texts.back().c_str();
    v.text.length = s.size();
    return v;
  }
  GMARK_CSS_Value word(const std::string & s) {
    return text(GMARK_CSS_VAL_KEYWORD, s);
  }
  static GMARK_CSS_Value px(double n) {
    GMARK_CSS_Value v{};
    v.kind = GMARK_CSS_VAL_DIMENSION;
    v.unit = GMARK_CSS_UNIT_PX;
    v.number = n;
    return v;
  }
  static GMARK_CSS_Value percent(double n) {
    GMARK_CSS_Value v{};
    v.kind = GMARK_CSS_VAL_PERCENTAGE;
    v.number = n;
    return v;
  }
  GMARK_CSS_Value of(GMARK_CSS_Value v, std::vector<GMARK_CSS_Value> items) {
    lists.push_back(std::move(items));
    v.children = lists.back().data();
    v.child_count = lists.back().size();
    return v;
  }
  GMARK_CSS_Value list(std::vector<GMARK_CSS_Value> items) {
    GMARK_CSS_Value v{};
    v.kind = GMARK_CSS_VAL_LIST;
    return of(v, std::move(items));
  }
  GMARK_CSS_Value function(const std::string & name, std::vector<GMARK_CSS_Value> items) {
    return of(text(GMARK_CSS_VAL_FUNCTION, name), std::move(items));
  }
};

struct Read {
  GLAY_Result result;
  bool unreadable;
  size_t segments;
  bool error;
};

// The outline of `v` in a box of 200 by 100 px.
Read read(const GMARK_CSS_Value & v) {
  bool clamped = false;
  GLAY_Error e{};
  GLAY_Outline p;
  GLAY_OutlineFrame at{};
  at.rb = {0, 0, 200, 100};
  at.zoom = 1;
  at.clamped = &clamped;
  at.field = "offset-path";
  glay__outline_init(&p, glay_allocator_default(), &clamped, "offset-path");
  Read out{};
  out.result = glay__outline_basic_shape(&p, &at, &v, &e);
  out.unreadable = p.unreadable;
  out.segments = p.n;
  out.error = e.message != nullptr;
  glay__outline_free(&p);
  return out;
}

} // namespace

TEST(Outline, AShapeIsRead) {
  Values t;
  for (const GMARK_CSS_Value & v : {t.function("ellipse", {t.px(40), t.percent(10)}), t.function("ellipse", {}),
           t.function("ellipse", {t.list({t.word("closest-side"), t.px(4)})}), t.function("circle", {t.px(4)}),
           t.function("inset", {t.px(4)}), t.function("polygon", {t.px(0), t.px(0), t.px(9), t.px(9)})}) {
    Read r = read(v);
    EXPECT_EQ(r.result, GLAY_OK);
    EXPECT_FALSE(r.unreadable);
    EXPECT_GT(r.segments, 0u);
  }
}

// Each value here was an error that ended the layout of the whole document.
TEST(Outline, AValueThatIsNoShapeIsNotAnError) {
  Values t;
  const std::vector<std::pair<const char *, GMARK_CSS_Value>> cases = {
      {"one radius", t.function("ellipse", {t.px(40)})},
      {"one radius and a position", t.function("ellipse", {t.px(40), t.word("at"), t.px(1), t.px(2)})},
      {"three radii", t.function("ellipse", {t.px(1), t.px(2), t.px(3)})},
      {"two radii of a circle", t.function("circle", {t.px(1), t.px(2)})},
      {"a radius that is a word", t.function("circle", {t.word("wide")})},
      {"half a position", t.function("circle", {t.px(1), t.word("at"), t.px(2)})},
      {"no insets", t.function("inset", {})},
      {"five insets", t.function("inset", {t.px(1), t.px(1), t.px(1), t.px(1), t.px(1)})},
      {"no vertex", t.function("polygon", {})},
      {"half a vertex", t.function("polygon", {t.px(1), t.px(2), t.px(3)})},
      {"rounding by nothing", t.function("polygon", {t.word("round")})},
      {"no path data", t.function("path", {})},
      {"no commands", t.function("shape", {})},
      {"a command that is none", t.function("shape", {t.word("from"), t.px(1), t.px(2), t.word("leap"), t.px(1)})},
      {"another function", t.function("blob", {t.px(1)})},
      {"no function", t.px(1)},
  };
  for (const auto & [name, v] : cases) {
    Read r = read(v);
    EXPECT_EQ(r.result, GLAY_OK) << name;
    EXPECT_TRUE(r.unreadable) << name;
    EXPECT_EQ(r.segments, 0u) << name;
    EXPECT_FALSE(r.error) << name;
  }
}

// Any tree of values, nested past what is walked, is a shape or none.
TEST(Outline, AnyTreeOfValuesIsReadOrNot) {
  static const char * const names[] = {"ellipse", "circle", "inset", "polygon", "path", "shape"};
  static const char * const words[] = {"at", "round", "from", "to", "by", "line", "hline", "vline", "curve", "smooth", "arc",
      "close", "move", "with", "of", "cw", "ccw", "large", "small", "rotate", "closest-side", "farthest-corner", "nonzero", "center"};
  std::mt19937 rng(176);
  auto pick = [&rng](size_t n) { return static_cast<size_t>(rng() % n); };
  size_t good = 0, none = 0;
  for (int i = 0; i < 20000; i++) {
    Values t;
    std::vector<GMARK_CSS_Value> items;
    for (size_t n = pick(9); n > 0; n--) {
      GMARK_CSS_Value v{};
      switch (pick(6)) {
        case 0: v = t.word(words[pick(sizeof words / sizeof words[0])]); break;
        case 1: v = Values::percent(static_cast<double>(pick(300)) - 100); break;
        case 2: v = t.text(GMARK_CSS_VAL_STRING, "M 0 0 L 9 9"); break;
        case 3: v = t.text(GMARK_CSS_VAL_TOKEN, pick(2) ? "/" : ","); break;
        default: v = Values::px(static_cast<double>(pick(300)) - 100); break;
      }
      for (size_t depth = pick(4) ? 0 : pick(40); depth > 0; depth--) {
        v = t.list({v});
      }
      items.push_back(v);
    }
    Read r = read(t.function(names[pick(6)], items));
    ASSERT_EQ(r.result, GLAY_OK) << i;
    ASSERT_TRUE(!r.unreadable || r.segments == 0) << i;
    good += !r.unreadable;
    none += r.unreadable;
  }
  EXPECT_GT(good, 500u);
  EXPECT_GT(none, 5000u);
}

namespace {

// The page's tree, but the `ellipse()` in the value of one property loses its second radius before layout reads it.
struct Cut {
  GLAY_StyledTree tree{};
  const GLAY_StyledTree * of = nullptr;
  GMARK_CSS_Property_Id property = 0;
  size_t cut = 0;
  static inline Cut * current = nullptr; // the callbacks' user stays the page's
  static void shorten(const GMARK_CSS_Value * v, size_t * cut) {
    size_t lengths = 0;
    for (size_t i = 0; i < v->child_count; i++) {
      lengths += v->children[i].kind == GMARK_CSS_VAL_DIMENSION;
    }
    if (lengths == 2 && v->child_count == 2) {
      const_cast<GMARK_CSS_Value *>(v)->child_count = 1;
      ++*cut;
      return;
    }
    for (size_t i = 0; i < v->child_count; i++) {
      shorten(&v->children[i], cut);
    }
  }
  static GLAY_Result style(void * user, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version,
      GLAY_Error * error) {
    Cut * c = current;
    GLAY_Result r = c->of->style(user, n, pseudo, out, version, error);
    if (r == GLAY_OK && *out) {
      const GMARK_CSS_Value * v = gmark_css_computed_root(*out, c->property);
      if (v) {
        shorten(v, &c->cut);
      }
    }
    return r;
  }
};

// Where the text of #t, 10px on, starts beside a float of 40 by 40 px, and the translation of the float.
struct Placed {
  double text = -1, x = 0;
};

void walk(const GLAY_Fragment * f, double x, const void * mark, const void * box, Placed * out) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    double at = x + glay_unit_to_px(glay_fragment_child_offset(f, i).inline_offset);
    if (b && glay_box_node(b) == mark) {
      out->text = at;
    }
    if (b && glay_box_node(b) == box && glay_fragment_transform(k)) {
      out->x = glay_fragment_transform(k)->m[12];
    }
    walk(k, at, mark, box, out);
  }
}

// The page with `property: value` on the float, whose anchor is its middle, so that a path of nothing at 0, 0 would move it; `cut` takes the ellipse's second radius away.
Placed place(const char * property, const std::string & value, bool cut) {
  Page p("<div id=f></div><span id=t></span>X", std::string("body{font:20px/1 Ahem}#t{display:inline-block;width:5px;height:5px}"
      "#f{float:left;width:40px;height:40px;offset-rotate:0deg;") + property + ":" + value + "}");
  Cut c;
  c.of = p.t();
  if (cut) {
    c.property = gmark_css_registry_find_property(registry(), property, std::strlen(property));
    c.tree = *c.of;
    c.tree.style = Cut::style;
    Cut::current = &c;
    p.tree = &c.tree;
  }
  Placed out;
  Context cx(p);
  GLAY_Environment e = viewport();
  GLAY_LayoutResult * result = nullptr;
  GLAY_Error error{};
  EXPECT_EQ(glay_context_layout(cx.c, &e, &result, &error), GLAY_OK) << property << ": " << (error.message ? error.message : "");
  if (result) {
    walk(glay_layout_result_fragment(result), 0, p.el("#t"), p.el("#f"), &out);
  }
  EXPECT_EQ(c.cut > 0, cut) << property;
  glay_layout_result_unref(result);
  return out;
}

} // namespace

// The two properties whose shape layout reads do as `none` does when it is no shape.
TEST(Outline, APropertyWhoseShapeIsNoneDoesNothing) {
  EXPECT_LT(place("shape-outside", "ellipse(10px 20px)", false).text, 40);
  EXPECT_EQ(place("shape-outside", "ellipse(10px 20px)", true).text, 40);
  EXPECT_EQ(place("shape-outside", "none", false).text, 40);
  EXPECT_NE(place("offset-path", "ellipse(10px 20px)", false).x, 0);
  EXPECT_EQ(place("offset-path", "ellipse(10px 20px)", true).x, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
