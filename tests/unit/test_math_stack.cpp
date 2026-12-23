// The elementary math of MathML 4: the columns, rows and carries of a stack, and the boxes and fragments it makes where the caller
// asks for them. Every expected value is worked by hand from design.md, section 20, and the text's own examples.

#include "../test_helpers.h"

#include <ghoti.io/layout/math.h>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/math/longdiv_internal.h"
}

#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

using Numbers = std::vector<double>;

double Px(GLAY_Unit u) {
  return static_cast<double>(glay_unit_to_raw(u)) / 64;
}

// ---- pages

struct MathPage : Page {
  explicit MathPage(const std::string & body, const std::string & sheet = "")
      : Page(body, "body, math { font: 20px/1 Ahem }" + sheet, false, true, glay_test_fonts(true), nullptr, nullptr, nullptr, nullptr, true) {
    EXPECT_EQ(gmark_cssom_document_register_mathml_presentational_hints(doc, nullptr), GMARK_CSS_OK);
    sync();
  }
};

std::string text_of(const GLAY_Box * b) {
  const GLAY_Box * k = glay_box_first_child(b);
  size_t n = 0;
  const char * s = k && !glay_box_next_sibling(k) ? glay_box_text(k, &n) : nullptr;
  return s ? std::string(s, n) : "";
}

std::string number(double v) {
  char text[32];
  std::snprintf(text, sizeof text, "%g", v);
  return text;
}

struct Laid {
  MathPage page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  explicit Laid(const std::string & body, const std::string & sheet = "", uint32_t extensions = GLAY_MATH_EXTENSION_ELEMENTARY)
      : page(body, sheet), context(page, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, extensions) {
    const GLAY_Environment env = viewport(4000, 600);
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  struct Found {
    const GLAY_Fragment * f;
    double x, y;
  };
  // Every fragment under the one of `selector`, in the order of the tree, by where its line-left and top edges are in that.
  std::vector<Found> under(const char * selector) const {
    const GMARK_Tree_Node * node = page.el(selector);
    std::vector<Found> todo(1, Found{glay_layout_result_fragment(result), 0, 0}), out;
    bool in = false;
    while (!todo.empty()) {
      const Found at = todo.back();
      const GLAY_Box * b = glay_fragment_box(at.f);
      todo.pop_back();
      if (!in && b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        in = true;
        todo.assign(1, Found{at.f, 0, 0});
        out.clear();
        while (!todo.empty()) {
          const Found k = todo.back();
          todo.pop_back();
          out.push_back(k);
          push(todo, k);
        }
        return out;
      }
      push(todo, at);
    }
    ADD_FAILURE() << selector;
    return out;
  }
  static void push(std::vector<Found> & todo, const Found & at) {
    const bool rtl = glay_fragment_flow(at.f)->direction == GMARK_CSS_DIRECTION_RTL;
    for (size_t i = glay_fragment_child_count(at.f); i--;) {
      const GLAY_Fragment * c = glay_fragment_child(at.f, i);
      const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, i);
      const double x = Px(o.inline_offset);
      todo.push_back({c, at.x + (rtl ? Px(glay_fragment_size(at.f).inline_size) - x - Px(glay_fragment_size(c).inline_size) : x), at.y + Px(o.block_offset)});
    }
  }
  Numbers size(const char * selector) const {
    const GLAY_Fragment * f = under(selector)[0].f;
    return {Px(glay_fragment_size(f).inline_size), Px(glay_fragment_size(f).block_size)};
  }
  // The characters of the stack `selector` and where each is, and its lines and strikes: a "|" before each lower row.
  std::string shown(const char * selector = "#s") const {
    std::string out;
    double y = -1;
    for (const Found & k : under(selector)) {
      const GLAY_FragmentMath * m = glay_fragment_math(k.f);
      for (size_t i = 0; m && i < m->count; i++) {
        const GLAY_MathItem & it = m->items[i];
        out += out.empty() ? "" : " ";
        // What an item has is from the inline-start edge.
        const auto left = [&](GLAY_Unit at, double width) {
          const bool rtl = glay_fragment_flow(k.f)->direction == GMARK_CSS_DIRECTION_RTL;
          return number(k.x + (rtl ? Px(glay_fragment_size(k.f).inline_size) - Px(at) - width : Px(at)));
        };
        const double width = Px(it.rect.size.inline_size);
        out += it.kind == GLAY_MATH_ITEM_LINE ? "/" + left(it.from.inline_offset, 0) + ">" + left(it.to.inline_offset, 0)
                                              : "_" + left(it.rect.offset.inline_offset, width) + "+" + number(width);
      }
      const std::string t = glay_fragment_box(k.f) ? text_of(glay_fragment_box(k.f)) : "";
      if (!t.empty()) {
        out += out.empty() ? "" : k.y > y && y >= 0 ? " | " : " ";
        out += t + "@" + number(k.x);
        y = k.y;
      }
    }
    return out;
  }
  // Where the element's fragment is in that of `in`, and its size.
  Numbers rect(const char * selector, const char * in = "#s") const {
    const GMARK_Tree_Node * node = page.el(selector);
    for (const Found & k : under(in)) {
      const GLAY_Box * b = glay_fragment_box(k.f);
      if (b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        return {k.x, k.y, Px(glay_fragment_size(k.f).inline_size), Px(glay_fragment_size(k.f).block_size)};
      }
    }
    ADD_FAILURE() << selector;
    return {};
  }
};

std::string stack(const std::string & rows, const std::string & attributes = "") {
  return "<math><mstack id=s charspacing=0 " + attributes + ">" + rows + "</mstack></math>";
}

std::string shown(const std::string & rows, const std::string & attributes = "") {
  return Laid(stack(rows, attributes)).shown();
}

// ---- numbers

GLAY_MathStackRow row_of(size_t count, int32_t position = 0, size_t point = SIZE_MAX, GLAY_MathStackRowKind kind = GLAY_MATH_STACK_ROW) {
  GLAY_MathStackRow r{};
  r.kind = kind;
  r.count = count;
  r.position = position;
  r.point = point == SIZE_MAX ? count : point;
  return r;
}

std::string columns(GLAY_MathStackAlign align, size_t count, int32_t position, size_t point = SIZE_MAX) {
  GLAY_MathStackRow r = row_of(count, position, point);
  int64_t from, to;
  glay__math_stack_columns(align, &r, 1, &from, &to);
  return std::to_string(from) + ".." + std::to_string(to) + " " + std::to_string(r.column);
}

GLAY_MathStackCell cell(double width, double over, double under, GLAY_MathCarryPlace at = GLAY_MATH_CARRY_N, bool empty = false) {
  GLAY_MathStackCell c{};
  c.width = U(width);
  c.over = U(over);
  c.under = U(under);
  c.at = at;
  c.empty = empty;
  return c;
}

struct Placed {
  std::vector<GLAY_MathStackRow> rows;
  std::vector<GLAY_MathStackCell> cells;
  std::vector<GLAY_Unit> widths, x;
  double width, height;
  bool clamped = false;
  Placed(std::vector<GLAY_MathStackRow> r, std::vector<GLAY_MathStackCell> c, GLAY_MathStackSide side = GLAY_MATH_STACK_SIDE_RIGHT, double column = 0,
      bool fixed = false)
      : rows(r), cells(c) {
    GLAY_MathStackSpaces s{};
    int64_t from, to;
    GLAY_Unit w, h;
    size_t first = 0;
    s.side = side;
    s.column = U(column);
    s.fixed = fixed;
    s.zero = U(10);
    s.row = U(3);
    s.line_over = U(4);
    s.line_under = U(5);
    s.carry_over = U(1);
    s.carry_under = U(2);
    s.raise = U(6);
    s.lower = U(7);
    for (GLAY_MathStackRow & k : rows) {
      k.first = first;
      first += k.kind == GLAY_MATH_STACK_LINE ? 0 : k.count;
    }
    glay__math_stack_columns(GLAY_MATH_STACK_ALIGN_RIGHT, rows.data(), rows.size(), &from, &to);
    widths.resize(static_cast<size_t>(to - from) + 1);
    x.resize(widths.size());
    glay__math_stack_place(&s, rows.data(), rows.size(), cells.data(), from, to, widths.data(), x.data(), &w, &h, &clamped);
    width = Px(w);
    height = Px(h);
  }
  Numbers xs() const {
    Numbers out;
    for (const GLAY_MathStackCell & c : cells) {
      out.push_back(Px(c.x));
    }
    return out;
  }
  Numbers ys() const {
    Numbers out;
    for (const GLAY_MathStackCell & c : cells) {
      out.push_back(Px(c.y));
    }
    return out;
  }
};

int32_t integer(const std::string & s) {
  return glay__math_stack_integer(s.data(), s.size());
}

// A stack 100 wide and 60 high, whose dividend has its top at 10, its baseline at 26 and its bottom at 30 and a rule at 5, where one is; a
// divisor 20 wide and a result 30, each 12 over its baseline and 4 under; rules 2 thick, 3 beside an upright one, 4 over one and 5 under.
struct Division {
  GLAY_MathDivision d{};
  bool clamped = false;
  explicit Division(const std::string & style) {
    d.style = glay__math_division_style(style.data(), style.size());
    d.width = U(100);
    d.height = U(60);
    d.rule = U(5);
    d.top = U(10);
    d.baseline = U(26);
    d.bottom = U(30);
    d.thickness = U(2);
    d.pad = U(3);
    d.gap_over = U(4);
    d.gap_under = U(5);
    d.divisor.width = U(20);
    d.result.width = U(30);
    d.divisor.over = d.result.over = U(12);
    d.divisor.under = d.result.under = U(4);
    d.signs[0].width = d.signs[1].width = U(8);
    d.signs[0].over = d.signs[1].over = U(20);
    d.signs[0].before = d.signs[1].before = U(1);
    d.signs[0].after = d.signs[1].after = U(2);
    glay__math_division_place(&d, &clamped);
  }
  Numbers around() const {
    return {Px(d.x), Px(d.whole), Px(d.from), Px(d.to)};
  }
  static Numbers at(const GLAY_MathDivisionPiece & p) {
    return {Px(p.x), Px(p.y)};
  }
  std::string bars() const {
    std::string out;
    for (size_t i = 0; i < d.bar_count; i++) {
      const GLAY_MathDivisionBar & b = d.bars[i];
      out += (out.empty() ? "" : " ") + number(Px(b.x)) + "," + number(Px(b.y)) + "," + number(Px(b.width)) + "," + number(Px(b.height));
    }
    return out;
  }
};

} // namespace

TEST(MathStack, ReadsItsAttributes) {
  EXPECT_EQ(integer("3"), 3);
  EXPECT_EQ(integer(" -12\n"), -12);
  EXPECT_EQ(integer("+4"), 4);
  EXPECT_EQ(integer("99999999999999999999"), 1000);
  EXPECT_EQ(integer("-1001"), -1000);
  for (const char * bad : {"", "-", "1.5", "1 2", "x", "1x", "--1"}) {
    EXPECT_EQ(integer(bad), 0) << bad;
  }
  EXPECT_EQ(glay__math_stack_position(3, 2, 4, -1), 10);
  EXPECT_EQ(glay__math_stack_position(1000, 1000, SIZE_MAX, 0), 1000);
  EXPECT_EQ(glay__math_stack_position(-1000, -1000, SIZE_MAX, -1000), -1000);
  EXPECT_EQ(glay__math_crossout("updiagonalstrike  verticalstrike box radical", 44), GLAY_MATH_NOTATION_UPDIAGONALSTRIKE | GLAY_MATH_NOTATION_VERTICALSTRIKE);
  EXPECT_EQ(glay__math_crossout("none", 4), 0u);
  EXPECT_EQ(glay__math_stack_spacing("tight", 5), 0);
  EXPECT_EQ(glay__math_stack_spacing("Medium", 6), 2);
  EXPECT_EQ(glay__math_stack_spacing("loose", 5), 4);
  EXPECT_EQ(glay__math_stack_spacing("1px", 3), -1);
  EXPECT_LT(glay__math_line_weight("thin", 4), 0);
  EXPECT_GT(glay__math_line_weight("thick", 5), 0);
  EXPECT_EQ(glay__math_line_weight("medium", 6), 0);
  GLAY_MathCarryPlace at = GLAY_MATH_CARRY_N;
  EXPECT_TRUE(glay__math_carry_place("SW", 2, &at));
  EXPECT_EQ(at, GLAY_MATH_CARRY_SW);
  EXPECT_FALSE(glay__math_carry_place("nn", 2, &at));
  EXPECT_EQ(at, GLAY_MATH_CARRY_SW);
}

TEST(MathLongDivision, TheStyles) {
  const auto style = [](const std::string & v) { return glay__math_division_style(v.data(), v.size()); };
  EXPECT_EQ(style("left/\\right"), GLAY_MATH_DIVISION_LEFT_SLASH_RIGHT);
  EXPECT_EQ(style("LEFT)(Right"), GLAY_MATH_DIVISION_LEFT_PARENTHESIS_RIGHT);
  EXPECT_EQ(style("stackedleftlinetop"), GLAY_MATH_DIVISION_STACKED_LEFT_LINE_TOP);
  EXPECT_EQ(style("mirrored"), GLAY_MATH_DIVISION_LEFT_TOP);
  EXPECT_EQ(style(""), GLAY_MATH_DIVISION_LEFT_TOP);
}

TEST(MathLongDivision, WhatIsAroundTheStack) {
  // The sign's top is the rule's, 5; the space beside it is 1 and 2.
  const Division us("lefttop");
  EXPECT_EQ(us.around(), (Numbers{31, 131, 0, 60}));
  EXPECT_EQ(us.at(us.d.divisor), (Numbers{0, 26}));
  EXPECT_EQ(us.at(us.d.signs[0]), (Numbers{21, 25}));
  EXPECT_EQ(us.bars(), "31,5,100,2");
  // The upright rule at 103, the divisor at 108; under it at 26 + 4 + 4 a rule, and the result's baseline at 36 + 5 + 12.
  const Division french("stackedrightright"), russian("mediumstackedrightright"), brazilian("shortstackedrightright");
  EXPECT_EQ(french.around(), (Numbers{0, 138, 0, 60}));
  EXPECT_EQ(french.at(french.d.divisor), (Numbers{108, 26}));
  EXPECT_EQ(french.at(french.d.result), (Numbers{108, 53}));
  EXPECT_EQ(french.bars(), "103,0,2,60 105,34,33,2");
  EXPECT_EQ(russian.bars(), "103,10,2,47 105,34,33,2");
  EXPECT_EQ(brazilian.bars(), "103,10,2,26 105,34,33,2");
  const Division mirrored("stackedleftleft");
  EXPECT_EQ(mirrored.around(), (Numbers{38, 138, 0, 60}));
  EXPECT_EQ(mirrored.at(mirrored.d.divisor), (Numbers{10, 26}));
  EXPECT_EQ(mirrored.at(mirrored.d.result), (Numbers{0, 53}));
  EXPECT_EQ(mirrored.bars(), "33,0,2,60 0,34,33,2");
  const Division chinese("righttop"), arabic("stackedleftlinetop");
  EXPECT_EQ(chinese.around(), (Numbers{0, 128, 0, 60}));
  EXPECT_EQ(chinese.at(chinese.d.divisor), (Numbers{108, 26}));
  EXPECT_EQ(chinese.bars(), "0,5,128,2 103,5,2,31 105,34,23,2");
  EXPECT_EQ(arabic.around(), (Numbers{28, 128, 0, 60}));
  EXPECT_EQ(arabic.at(arabic.d.divisor), (Numbers{0, 26}));
  EXPECT_EQ(arabic.bars(), "23,5,105,2 23,5,2,31 0,34,23,2");
  const Division dutch("left/\\right"), german(":right=right");
  EXPECT_EQ(dutch.around(), (Numbers{31, 172, 0, 60}));
  EXPECT_EQ(dutch.at(dutch.d.signs[1]), (Numbers{132, 26}));
  EXPECT_EQ(dutch.at(dutch.d.result), (Numbers{142, 26}));
  EXPECT_EQ(dutch.bars(), "");
  EXPECT_EQ(german.around(), (Numbers{0, 172, 0, 60}));
  EXPECT_EQ(german.at(german.d.signs[0]), (Numbers{101, 26}));
  EXPECT_EQ(german.at(german.d.divisor), (Numbers{111, 26}));
  EXPECT_EQ(german.at(german.d.result), (Numbers{142, 26}));
}

// Three cells, two of them before the point: at 0, moved left (above 0) and moved right.
TEST(MathStack, PutsARowInItsColumns) {
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_DECIMALPOINT, 3, 0, 2), "-2..1 -2");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_DECIMALPOINT, 3, 2, 2), "-4..1 -4");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_DECIMALPOINT, 3, -2, 2), "-2..3 0");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_RIGHT, 3, 0), "-3..0 -3");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_RIGHT, 3, 2), "-5..0 -5");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_RIGHT, 3, -2), "-5..0 -3");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_LEFT, 3, 0), "0..3 0");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_LEFT, 3, 2), "0..5 0");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_LEFT, 3, -2), "0..5 2");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_CENTER, 3, 0), "-1..2 -1");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_CENTER, 3, 2), "-2..3 -2");
  EXPECT_EQ(columns(GLAY_MATH_STACK_ALIGN_CENTER, 3, -2), "-2..3 0");
}

TEST(MathStack, AColumnIsAsWideAsItsWidestCell) {
  const std::vector<GLAY_MathStackCell> cells = {cell(8, 9, 1), cell(20, 9, 1), cell(12, 9, 1), cell(4, 9, 1), cell(0, 0, 0, GLAY_MATH_CARRY_N, true)};
  const Placed right({row_of(2), row_of(3)}, cells), left({row_of(2), row_of(3)}, cells, GLAY_MATH_STACK_SIDE_LEFT, 5);
  // The columns: 12, 8 and 20 wide.
  EXPECT_EQ(right.xs(), (Numbers{12, 20, 0, 16, 40}));
  EXPECT_EQ(right.width, 40);
  EXPECT_EQ(left.xs(), (Numbers{17, 30, 0, 17, 30}));
  EXPECT_EQ(left.width, 50);
  EXPECT_EQ(Placed({row_of(2), row_of(3)}, cells, GLAY_MATH_STACK_SIDE_CENTER).xs(), (Numbers{12, 20, 0, 14, 30}));
  // A column of nothing is as wide as a "0", 10; so are those a position adds.
  EXPECT_EQ(Placed({row_of(1)}, {cell(0, 0, 0, GLAY_MATH_CARRY_N, true)}).width, 10);
  EXPECT_EQ(Placed({row_of(1, 2)}, {cell(7, 1, 1)}).width, 27);
}

TEST(MathStack, RowsAndLinesLieUnderOneAnother) {
  GLAY_MathStackRow low = row_of(1), line = row_of(0, 0, 0, GLAY_MATH_STACK_LINE);
  low.over = U(9);
  low.under = U(3);
  line.under = U(2);
  const Placed p({low, row_of(1), line, row_of(1), line, line}, {cell(10, 5, 1), cell(10, 8, 2), cell(10, 7, 0)});
  // 9 and 3; 3 between; 8 and 2; 4, the line's 2, 5; 7; 4, 2, 5 (under the one before), 2.
  EXPECT_EQ(p.ys(), (Numbers{9, 23, 43}));
  EXPECT_EQ(Px(p.rows[2].top), 29);
  EXPECT_EQ(Px(p.rows[4].top), 47);
  EXPECT_EQ(Px(p.rows[5].top), 54);
  EXPECT_EQ(p.height, 56);
  bool clamped = false;
  const auto baseline = [&](const char * align) {
    return Px(glay__math_stack_baseline_of(glay__math_stack_baseline(align, std::strlen(align)), p.rows.data(), p.rows.size(), SIZE_MAX, U(56), U(3), &clamped));
  };
  EXPECT_EQ(baseline(""), 28);
  EXPECT_EQ(baseline("center"), 28);
  EXPECT_EQ(baseline("axis"), 31);
  EXPECT_EQ(baseline("top"), 0);
  EXPECT_EQ(baseline("bottom"), 56);
  EXPECT_EQ(baseline("baseline 2"), 23);
  EXPECT_EQ(baseline(" top 2 "), 15);
  EXPECT_EQ(baseline("bottom -3"), 43);
  EXPECT_EQ(baseline("bottom -4"), 31) << "a line is a row";
  EXPECT_EQ(baseline("center 1"), 6);
  EXPECT_EQ(baseline("top 7"), 0) << "no such row";
  EXPECT_EQ(baseline("top 1.5"), 0);
}

TEST(MathStack, CarriesAreOverUnderAndBesideTheRowAfterThem) {
  using C = std::vector<GLAY_MathStackCell>;
  const GLAY_MathStackRow carries = row_of(1, 0, 1, GLAY_MATH_STACK_CARRIES);
  // Over: 1 from the row's 8, and 4 and 1 of its own.
  Placed p({carries, row_of(1)}, C{cell(6, 4, 1), cell(10, 8, 2)});
  EXPECT_EQ(p.ys(), (Numbers{4, 14}));
  EXPECT_EQ(p.height, 16);
  EXPECT_EQ(p.xs(), (Numbers{4, 0}));
  EXPECT_EQ(p.rows[0].target, 1u);
  p = Placed({carries, row_of(1)}, C{cell(6, 4, 1, GLAY_MATH_CARRY_S), cell(10, 8, 2)});
  EXPECT_EQ(p.ys(), (Numbers{16, 8})) << "2 from the row's 2, and its own 4";
  EXPECT_EQ(p.height, 17);
  p = Placed({carries, row_of(1)}, C{cell(6, 4, 1, GLAY_MATH_CARRY_NE), cell(10, 8, 2)});
  EXPECT_EQ(p.ys(), (Numbers{4, 10})) << "raised by 6, so 10 over the baseline";
  EXPECT_EQ(p.xs(), (Numbers{10, 0}));
  EXPECT_EQ(p.width, 10);
  p = Placed({carries, row_of(1)}, C{cell(6, 4, 1, GLAY_MATH_CARRY_SW), cell(10, 8, 2)});
  EXPECT_EQ(p.ys(), (Numbers{15, 8}));
  EXPECT_EQ(p.xs(), (Numbers{-6, 0}));
  EXPECT_EQ(p.height, 16);
  p = Placed({carries, row_of(1)}, C{cell(6, 4, 1, GLAY_MATH_CARRY_W), cell(10, 8, 2)});
  EXPECT_EQ(p.ys(), (Numbers{8, 8}));
  // One over another that draws nothing, which is as high as its own "0", 3 and 1.
  GLAY_MathStackRow held = carries;
  held.over = U(3);
  held.under = U(1);
  p = Placed({carries, held, row_of(1)}, C{cell(6, 4, 1, GLAY_MATH_CARRY_SW), cell(0, 0, 0, GLAY_MATH_CARRY_N, true), cell(10, 8, 2)});
  EXPECT_EQ(p.ys(), (Numbers{4, 9, 19}));
  EXPECT_EQ(p.rows[0].target, 1u);
  // Before a line and at the end they are a row of their own.
  GLAY_MathStackRow line = row_of(0, 0, 0, GLAY_MATH_STACK_LINE);
  p = Placed({carries, line, carries}, C{cell(6, 4, 1), cell(6, 4, 1, GLAY_MATH_CARRY_NE)});
  EXPECT_EQ(p.ys(), (Numbers{4, 18}));
  EXPECT_EQ(p.rows[0].target, SIZE_MAX);
  EXPECT_EQ(p.rows[2].target, SIZE_MAX);
}

// "The width of a carry is ignored" for its column, so two wide ones need room between the columns; a length is all the author gives.
TEST(MathStack, WideCarriesPushTheColumnsApart) {
  using C = std::vector<GLAY_MathStackCell>;
  const GLAY_MathStackRow carries = row_of(2, 0, 2, GLAY_MATH_STACK_CARRIES);
  const std::vector<GLAY_MathStackRow> rows = {carries, row_of(2)};
  EXPECT_EQ(Placed(rows, C{cell(10, 1, 1), cell(16, 1, 1), cell(10, 1, 1), cell(10, 1, 1)}).width, 26) << "6 over the other";
  EXPECT_EQ(Placed(rows, C{cell(0, 0, 0, GLAY_MATH_CARRY_N, true), cell(16, 1, 1), cell(10, 1, 1), cell(10, 1, 1)}).width, 20) << "over nothing";
  EXPECT_EQ(Placed(rows, C{cell(5, 1, 1, GLAY_MATH_CARRY_NE), cell(0, 0, 0, GLAY_MATH_CARRY_N, true), cell(10, 1, 1), cell(10, 1, 1)}).width, 25) << "beside a digit";
  EXPECT_EQ(Placed(rows, C{cell(5, 1, 1, GLAY_MATH_CARRY_NE), cell(3, 1, 1, GLAY_MATH_CARRY_NW), cell(10, 1, 1), cell(10, 1, 1)}).width, 28);
  EXPECT_EQ(Placed(rows, C{cell(5, 1, 1, GLAY_MATH_CARRY_NE), cell(3, 1, 1, GLAY_MATH_CARRY_NW), cell(10, 1, 1), cell(10, 1, 1)}, GLAY_MATH_STACK_SIDE_RIGHT, 4).width, 32);
  EXPECT_EQ(Placed(rows, C{cell(5, 1, 1, GLAY_MATH_CARRY_NE), cell(3, 1, 1, GLAY_MATH_CARRY_NW), cell(10, 1, 1), cell(10, 1, 1)}, GLAY_MATH_STACK_SIDE_RIGHT, 4, true).width, 24);
}

// ---- the text's examples, Ahem at 20px: every character is 20px wide

TEST(MathStackBox, Sums) {
  const std::string plus = "<mn>424</mn><msrow><mo>+</mo><mn>33</mn></msrow><msline></msline>";
  EXPECT_EQ(shown(plus), "4@0 2@20 4@40 | +@0 3@20 3@40 _0+60");
  EXPECT_EQ(shown("<mn>424</mn><msrow><mo>+</mo><mrow></mrow><mn>33</mn></msrow><msline></msline>"), "4@20 2@40 4@60 | +@0 3@40 3@60 _0+80");
  EXPECT_EQ(shown("<mn>123</mn><msrow><mn>456</mn><mo>+</mo></msrow><msline></msline><mn>579</mn>"),
      "1@0 2@20 3@40 | 4@0 5@20 6@40 +@60 _0+80 | 5@0 7@20 9@40");
  EXPECT_EQ(shown("<mn>1.5</mn><mn>22.25</mn>"), "1@20 .@40 5@60 | 2@0 2@20 .@40 2@60 5@80");
  EXPECT_EQ(shown("<mn>1.5</mn><mn>22.25</mn>", "stackalign=left"), "1@0 .@20 5@40 | 2@0 2@20 .@40 2@60 5@80");
  EXPECT_EQ(shown("<mn>1.5</mn><mn>22.25</mn>", "stackalign=right"), "1@40 .@60 5@80 | 2@0 2@20 .@40 2@60 5@80");
  EXPECT_EQ(shown("<mn>1.5</mn><mn>22.25</mn>", "stackalign=center"), "1@20 .@40 5@60 | 2@0 2@20 .@40 2@60 5@80");
}

TEST(MathStackBox, GroupsShiftTheirRows) {
  EXPECT_EQ(shown("<msgroup><mn>123</mn><msrow><mo>*</mo><mn>321</mn></msrow></msgroup><msline></msline>"
                  "<msgroup shift=1><mn>123</mn><mn>246</mn><mn>369</mn></msgroup><msline></msline>"),
      "1@40 2@60 3@80 | *@20 3@40 2@60 1@80 _0+100 | 1@40 2@60 3@80 | 2@20 4@40 6@60 | 3@0 6@20 9@40 _0+100");
  // A group in a group, and a position of its own on each: 1; 1 - 1 + 2 and one more; and -1.
  EXPECT_EQ(shown("<msgroup position=1 shift=-1><mn>1</mn><msgroup position=2 shift=1><mn>2</mn><mn>3</mn></msgroup></msgroup><msrow position=-1><mn>4</mn></msrow>"),
      "1@40 | 2@20 | 3@0 | 4@80");
}

TEST(MathStackBox, LinesSpanColumns) {
  EXPECT_EQ(shown("<mn>0.3333</mn><msline length=1></msline>", "stackalign=right"), "0@0 .@20 3@40 3@60 3@80 3@100 _100+20");
  EXPECT_EQ(shown("<mn>1234</mn><msline length=2 position=1></msline>", "stackalign=right"), "1@0 2@20 3@40 4@60 _20+40");
  EXPECT_EQ(shown("<mn>1234</mn><msline leftoverhang=5px rightoverhang=3px></msline>"), "1@0 2@20 3@40 4@60 _-5+88");
  EXPECT_EQ(shown("<msline></msline>"), "") << "no column";
  const auto thick = [](const std::string & value) {
    return Laid(stack("<mn>1</mn><msline id=l " + value + "></msline>")).rect("#l")[3];
  };
  const double medium = thick("");
  EXPECT_GT(medium, 0);
  EXPECT_NEAR(thick("mslinethickness=thin"), medium / 2, 1. / 64);
  EXPECT_EQ(thick("mslinethickness=thick"), medium * 2);
  EXPECT_EQ(thick("mslinethickness=7px"), 7);
}

TEST(MathStackBox, CarriesAndCrossouts) {
  const std::string borrow = "<mscarries id=c crossout=updiagonalstrike><mn>2</mn><mn>12</mn><mscarry id=n crossout=none><mrow></mrow></mscarry></mscarries><mn>2,327</mn>"
                             "<msrow><mo>-</mo><mn>1,156</mn></msrow>";
  const Laid p("<math><mstack id=s charspacing=tight charalign=center>" + borrow + "</mstack></math>");
  // The carries are over 3, 2 and 7; "12" is wider than its column by 20, 10 each side, which "2" beside it needs.
  EXPECT_EQ(p.shown(), "/90>110 /120>140 2@90 12@110 | 2@30 ,@60 3@90 2@120 7@150 | -@0 1@30 ,@60 1@90 5@120 6@150");
  EXPECT_EQ(p.size("#s")[0], 170);
  EXPECT_EQ(p.rect("#c")[2], 170) << "a row is as wide as the stack";
  EXPECT_EQ(shown(borrow, "charalign=center"), "/60>80 /80>100 2@60 12@70 | 2@20 ,@40 3@60 2@80 7@100 | -@0 1@20 ,@40 1@60 5@80 6@100") << "a length is what there is";
  EXPECT_EQ(shown("<mscarries location=nw><mscarry crossout='updiagonalstrike' location=n><mn>1</mn></mscarry><none></none></mscarries><mn>52</mn>"), "/0>20 1@0 | 5@0 2@20");
  // `mscarry` outside a row of carries, and `mscarries` outside a stack, are rows.
  EXPECT_EQ(Laid("<math id=s><mscarries><mscarry><mn>12</mn></mscarry></mscarries></math>").shown(), "12@0");
}

// The text's 1306 divided by 3, whose columns are the text's; Ahem has no U+27CC, and its parenthesis is 20px wide.
TEST(MathStackBox, LongDivision) {
  const std::string rest = "<mn>1306</mn><msgroup position=2 shift=-1><msgroup><mn>12</mn><msline length=2></msline></msgroup><msgroup><mn>10</mn><mn>9</mn><msline length=2></msline></msgroup>"
                           "<msgroup><mn>16</mn><mn>15</mn><msline length=2></msline><mn>1.0</mn></msgroup><msgroup position=-1><mn>9</mn><msline length=3></msline><mn>1</mn></msgroup></msgroup>";
  const auto page = [&](const std::string & style, const std::string & result = "<mn>435.3</mn>") {
    return Laid("<math><mlongdiv id=s charspacing=0 longdivstyle='" + style + "'><mn id=d>3</mn>" + result + rest + "</mlongdiv></math>");
  };
  // The sign and the rule are the element's own, before its rows; the divisor is 20px wide, and so is the sign.
  EXPECT_EQ(page("lefttop").shown().substr(0, 107), "_20+20 _40+120 3@0 4@60 3@80 5@100 .@120 3@140 | 1@40 3@60 0@80 6@100 | 1@40 2@60 _40+40 | 1@60 0@80 | 9@80");
  EXPECT_EQ(page("nonsense").shown(), page("lefttop").shown());
  // No row for a result that is nothing, and the rule all the same.
  EXPECT_EQ(page("lefttop", "<mrow></mrow>").shown().substr(0, 50), "_20+20 _40+120 3@0 1@40 3@60 0@80 6@100 | 1@40 2@6");
  EXPECT_LT(page("lefttop", "<mrow></mrow>").size("#s")[1], page("lefttop", "<mn></mn>").size("#s")[1]);
  // Beside: 0.4em, 8px, on each side of the upright rule.
  const Laid french = page("stackedrightright", "<mn id=q>435.3</mn>");
  const Numbers d = french.rect("#d"), q = french.rect("#q");
  const double rule = french.size("#s")[0] - 120 - 16 - 100;
  EXPECT_GT(rule, 0);
  EXPECT_EQ(d[0], 120 + 16 + rule);
  EXPECT_EQ(q[0], d[0]);
  EXPECT_GT(q[1], d[1] + 20);
  EXPECT_EQ(q[2], 100) << "a box of its own, whose text is no digits";
  const Laid german = page(":right=right", "<mn id=q>435.3</mn>");
  EXPECT_EQ(german.rect("#d")[1], german.rect("#q")[1]);
  EXPECT_GT(german.rect("#q")[0], german.rect("#d")[0] + 40);
  // The page's direction moves nothing.
  EXPECT_EQ(Laid("<math dir=rtl><mlongdiv id=s charspacing=0><mn>3</mn><mn>435.3</mn>" + rest + "</mlongdiv></math>").shown(), page("lefttop").shown());
  for (const char * few : {"", "<mn>3</mn>", "<mn>3</mn><mn>4</mn>", "<mn>3</mn><msline></msline>", "<mscarries></mscarries><mn>1</mn>"}) {
    for (const char * style : {"lefttop", "stackedrightright", "left)(right"}) {
      (void)Laid(std::string("<math><mlongdiv id=s longdivstyle='") + style + "'>" + few + "</mlongdiv></math>").shown();
    }
  }
}

TEST(MathStackBox, TheDecimalPointOfAnMstyle) {
  const std::string rows = "<mn>1,5</mn><mn>22,25</mn>";
  const std::string aligned = "1@20 ,@40 5@60 | 2@0 2@20 ,@40 2@60 5@80";
  EXPECT_NE(shown(rows), aligned);
  EXPECT_EQ(Laid("<math><mstyle decimalpoint=','><mrow><mstack id=s charspacing=0>" + rows + "</mstack></mrow></mstyle></math>").shown(), aligned);
  EXPECT_EQ(Laid("<math><mstyle decimalpoint=','><mtable><mtr><mtd><mstack id=s charspacing=0>" + rows + "</mstack></mtd></mtr></mtable></mstyle></math>").shown(), aligned);
  EXPECT_NE(Laid("<math><mstyle decimalpoint=','><mstyle decimalpoint='.'><mstack id=s charspacing=0>" + rows + "</mstack></mstyle></mstyle></math>").shown(), aligned);
}

TEST(MathStackBox, TheCellsOfARow) {
  EXPECT_EQ(shown("<mn> 1 2\n3 </mn>"), "1@0 2@20 3@40") << "white space is no digit";
  EXPECT_EQ(shown("<mn>e\xCC\x81" "2</mn>"), "e\xCC\x81@0 2@20") << "one character of two";
  EXPECT_EQ(shown("<msrow><mstyle><mn>12</mn><mi>xy</mi></mstyle><mn>3</mn></msrow>"), "1@0 2@20 xy@40 3@80");
  EXPECT_EQ(shown("<mi>ab</mi><mn>7</mn>"), "ab@0 | 7@20") << "a row of one cell";
  EXPECT_EQ(shown(""), "");
  EXPECT_EQ(shown("<mn></mn><msrow></msrow><msgroup></msgroup><mscarries></mscarries>"), "");
}

TEST(MathStackBox, AStackIsLaidOutTheSameWhateverTheDirection) {
  const std::string rows = "<mscarries location=ne><mn>1</mn><mrow></mrow></mscarries><mn>424</mn><msrow><mo>+</mo><mn>33</mn></msrow><msline length=2></msline>";
  const std::string ltr = Laid("<math><mstack id=s>" + rows + "</mstack></math>").shown();
  EXPECT_EQ(Laid("<math dir=rtl><mstack id=s>" + rows + "</mstack></math>").shown(), ltr);
}

TEST(MathStackBox, InCoreItIsARow) {
  const std::string body = "<math><mstack id=s><mn>12</mn><msline></msline><mn>34</mn></mstack></math>";
  EXPECT_EQ(Laid(body, "", 0).shown(), "12@0 34@40");
}

// A part is a box: what is positioned in it, and it by itself, are placed by it.
TEST(MathStackBox, APartHoldsItsPositionedBoxes) {
  const auto page = [](const char * sheet) {
    return Laid(stack("<mn>12</mn><msgroup id=g><msrow id=r><mn id=n>34</mn><mspace id=a width=5px height=6px></mspace></msrow></msgroup><mn id=z>5</mn>"),
        std::string("#a{position:absolute;right:1px;bottom:2px}") + sheet);
  };
  const Laid own = page("#r{position:relative;left:3px;top:4px}"), up = page("#s{position:relative}"), number = page("#g{position:relative}");
  const Numbers r = own.rect("#r"), a = own.rect("#a"), s = up.rect("#s"), b = up.rect("#a");
  EXPECT_EQ(r[0], 3);
  EXPECT_EQ(r[1], up.rect("#r")[1] + 4);
  EXPECT_EQ(a, (Numbers{3 + 40 - 1 - 5, r[1] + r[3] - 2 - 6, 5, 6}));
  EXPECT_EQ(b, (Numbers{40 - 1 - 5, s[3] - 2 - 6, 5, 6}));
  EXPECT_EQ(number.rect("#a")[1], number.rect("#g")[1] + number.rect("#g")[3] - 8);
  EXPECT_EQ(own.rect("#n")[0], 3);
  // With no inset it is at the start of the stack, whichever box contains it.
  const auto still = [](const char * by) {
    return Laid(stack("<mn>12</mn><msrow id=r><mn>34</mn><mspace id=a width=5px height=6px></mspace></msrow>"), std::string("#a{position:absolute}") + by + "{position:relative}");
  };
  EXPECT_GT(still("#r").rect("#r")[1], 0);
  EXPECT_EQ(still("#r").rect("#a"), (Numbers{0, 0, 5, 6}));
  EXPECT_EQ(still("#s").rect("#a"), (Numbers{0, 0, 5, 6}));
  // An exclusion is of the box that contains it, and a part has no lines.
  MathPage wraps(stack("<mn>12</mn><msrow id=r><mn>34</mn><mspace id=a></mspace></msrow>"), "#r{position:relative}#a{position:absolute;wrap-flow:both}");
  Context cx(wraps, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, GLAY_MATH_EXTENSION_ELEMENTARY);
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
  EXPECT_EQ(cx.refused.features, std::vector<std::string>{"an exclusion whose containing block is a part of a stack of elementary math (7.Z9)"});
  glay_layout_result_unref(res);
  // The box is a child of the fragment that contains it.
  const GLAY_Fragment * f = own.under("#r")[0].f;
  EXPECT_EQ(glay_fragment_child_count(f), 2u);
}

namespace {

std::vector<int64_t> flat(GLAY_Context * c) {
  std::vector<int64_t> out;
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
  if (!res) {
    return out;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    out.push_back(glay_unit_to_raw(glay_fragment_size(f).inline_size));
    out.push_back(glay_unit_to_raw(glay_fragment_size(f).block_size));
    const GLAY_FragmentMath * m = glay_fragment_math(f);
    for (size_t i = 0; m && i < m->count; i++) {
      const GLAY_MathItem & it = m->items[i];
      for (const GLAY_Unit u : {it.rect.offset.inline_offset, it.rect.offset.block_offset, it.rect.size.inline_size, it.rect.size.block_size, it.from.inline_offset,
               it.from.block_offset, it.to.inline_offset, it.to.block_offset}) {
        out.push_back(glay_unit_to_raw(u));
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
}

const char * const kAll =
    "<math><mstyle id=p><mstack id=s><mscarries id=c><mscarry id=y><mn id=k>12</mn></mscarry><none></none><mn>3</mn></mscarries><mn id=n>1,2.75</mn>"
    "<msgroup id=g><msrow id=r><mo>+</mo><mn>31.5</mn><mspace id=a width=5px height=6px></mspace></msrow><mn>42</mn></msgroup><msline id=l></msline><mn>9</mn></mstack>"
    "<mlongdiv id=v><mn id=w>3</mn><mn id=q>12.5</mn><mn>375</mn><msrow id=u position=1><mn>3</mn></msrow></mlongdiv></mstyle></math>";

struct Edit {
  const char * element;
  const char * name;
  std::vector<const char *> values;
};

const std::vector<Edit> & edits() {
  static const std::vector<Edit> all = {{"#s", "stackalign", {"left", "right", "center", "decimalpoint", "x"}}, {"#s", "charalign", {"left", "center", "right"}},
      {"#s", "charspacing", {"0", "tight", "loose", "4px", "-3px"}}, {"#s", "align", {"axis", "top 2", "baseline -1", "bottom"}}, {"#g", "shift", {"0", "1", "-2"}},
      {"#g", "position", {"0", "2", "-1"}}, {"#r", "position", {"0", "1", "-3"}}, {"#l", "length", {"0", "2", "5"}}, {"#l", "position", {"1", "-1"}},
      {"#l", "mslinethickness", {"thin", "thick", "3px"}}, {"#l", "leftoverhang", {"0", "4px"}}, {"#l", "rightoverhang", {"0", "4px"}},
      {"#c", "location", {"n", "s", "ne", "w"}}, {"#c", "crossout", {"none", "updiagonalstrike horizontalstrike"}}, {"#c", "position", {"0", "1"}},
      {"#y", "location", {"sw", "e", "n"}}, {"#y", "crossout", {"none", "verticalstrike"}}, {"#p", "decimalpoint", {",", "."}},
      {"#v", "longdivstyle", {"lefttop", "righttop", "stackedrightright", "left/\\right", ":right=right", "stackedleftlinetop"}}, {"#u", "position", {"0", "2"}}};
  return all;
}

} // namespace

TEST(MathStackBox, AnEditIsLaidOutAsFromScratch) {
  std::mt19937 random(819);
  MathPage live(kAll);
  Context cx(live, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, GLAY_MATH_EXTENSION_ELEMENTARY);
  std::vector<int64_t> last = flat(cx.c);
  std::map<std::string, int> moved;
  for (int step = 0; step < 600 && !HasFailure(); step++) {
    GLAY_Change change{};
    std::string what;
    if (random() % 2 == 0) {
      // A style, on a part, a cell, or what is in one: some keep the boxes and some do not.
      static const char * const on[] = {"#s", "#c", "#y", "#k", "#n", "#g", "#r", "#a", "#l", "#v", "#w", "#q"};
      static const char * const styles[] = {"", "font-size:30px", "position:relative;top:3px", "position:absolute", "display:none", "padding:3px", "color:red", "transform:scale(2)",
          "display:block", "display:inline", "float:left", "display:contents", "direction:rtl", "math-style:compact"};
      const char * const element = on[random() % 12], * const style = styles[random() % 14];
      ASSERT_EQ(gmark_tree_element_set_attribute(live.el(element), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
      change = {live.el(element), GLAY_CHANGE_STYLE};
      what = std::string(element) + style;
    }
    else {
      const Edit & e = edits()[random() % edits().size()];
      const char * const value = e.values[random() % e.values.size()];
      ASSERT_EQ(gmark_tree_element_set_attribute(live.el(e.element), nullptr, nullptr, e.name, value, std::strlen(value)), GMARK_TREE_OK);
      change = {live.el(e.element), GLAY_CHANGE_CHILDREN};
      what = std::string(e.element) + e.name;
    }
    live.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    const std::vector<int64_t> got = flat(cx.c);
    Context fresh(live, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, GLAY_MATH_EXTENSION_ELEMENTARY);
    ASSERT_EQ(got, flat(fresh.c)) << step << ": " << what;
    moved[what] += got != last;
    last = got;
  }
  for (const Edit & e : edits()) {
    EXPECT_GT(moved[std::string(e.element) + e.name], 0) << e.element << " " << e.name << " never moved anything";
  }
}

TEST(MathStackBox, ItsCostIsLinear) {
  const auto work = [](const std::string & body) {
    MathPage page(body);
    Context c(page, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, GLAY_MATH_EXTENSION_ELEMENTARY);
    return glay_test_work(c, viewport(800, 600));
  };
  const auto times = [](const std::string & s, size_t n) {
    std::string out;
    for (size_t i = 0; i < n; i++) {
      out += s;
    }
    return out;
  };
  const auto body = [&](int shape, size_t n) {
    switch (shape) {
    case 0: return stack(times("<mn>1</mn>", n));
    case 1: return stack("<mn>" + times("1", n) + "</mn>");
    case 2: return stack(times("<msgroup shift=1>", n) + "<mn>1</mn>" + times("</msgroup>", n));
    case 3: return stack(times("<mscarries crossout=verticalstrike><mn>1</mn></mscarries>", n) + "<mn>1</mn>");
    case 4: return stack("<mscarries crossout=verticalstrike>" + times("<mn>1</mn>", n) + "</mscarries><mn>" + times("1", n) + "</mn>");
    case 5: return stack(times("<msline></msline>", n) + "<mn>1</mn>");
    case 6: return times("<math><mlongdiv><mn>3</mn>", n) + times("</mlongdiv></math>", n);
    default: return stack("<msrow>" + times("<mstyle>", n) + "<mn>1</mn>" + times("</mstyle>", n) + "</msrow>");
    }
  };
  for (int shape = 0; shape < 8; shape++) {
    glay_test_expect_linear(work(body(shape, 60)), work(body(shape, 120)), 2, "shape " + std::to_string(shape));
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
