// Lines of a formula (MathML 4, "Linebreaking of Expressions"): which breaks are taken, where the lines go, and the fragments of what is on
// them. Every expected value is worked by hand from design.md, section 20: a letter is an `mspace` of 40 by 20 px, an operator a "+"
// of Ahem, 20 by 20, with 5px on each side.

#include "../test_helpers.h"

#include <ghoti.io/layout/math.h>

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/math/lines_internal.h"
}

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "../math_fonts.h"

namespace {

double Px(GLAY_Unit u) {
  return static_cast<double>(glay_unit_to_raw(u)) / 64;
}

GLAY_Unit U(int32_t raw) {
  bool clamped = false;
  return glay_unit_from_raw(raw, &clamped);
}

// "STIX" is that font of third_party/fonts, every other family Ahem.
GLAY_Result match(void *, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * faces[2];
  const bool stix = query->family_count && !std::strcmp(query->families[0], "STIX");
  const GFNT_Face *& face = faces[stix];
  if (!face) {
    face = stix ? math_fonts::pinned("../STIXTwoMath-Regular.otf") : glay_test_ahem();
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
  MathPage(const std::string & body, const std::string & sheet, bool user_agent)
      : Page(body, "body, math { font: 20px/1 Ahem }" + sheet, false, user_agent, fonts(), nullptr, nullptr, nullptr, nullptr, user_agent) {
    EXPECT_EQ(gmark_cssom_document_register_mathml_presentational_hints(doc, nullptr), GMARK_CSS_OK);
    sync();
  }
};

std::string number(double v) {
  char text[32];
  std::snprintf(text, sizeof text, "%g", v);
  return text;
}

struct Laid {
  MathPage page;
  Context context;
  GLAY_LayoutResult * result = nullptr;
  explicit Laid(const std::string & body, const std::string & sheet = "", uint32_t extensions = GLAY_MATH_EXTENSION_LINEBREAK,
      bool user_agent = true)
      : page(body, sheet, user_agent), context(page, true, GLAY_DOCUMENT_NO_QUIRKS, fonts(), nullptr, false, extensions) {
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
  // Every fragment in the one of `selector`, that first, by where its inline-start and block-start edges are in it.
  std::vector<Found> under(const char * selector) const {
    const GMARK_Tree_Node * node = page.el(selector);
    std::vector<Found> todo(1, Found{glay_layout_result_fragment(result), 0, 0}), out;
    while (!todo.empty()) {
      const Found at = todo.back();
      const GLAY_Box * b = glay_fragment_box(at.f);
      todo.pop_back();
      if (out.empty() && b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
        todo.assign(1, Found{at.f, 0, 0});
        out.push_back({at.f, 0, 0});
        todo.pop_back();
        push(todo, out[0]);
        continue;
      }
      if (!out.empty()) {
        out.push_back(at);
      }
      push(todo, at);
    }
    EXPECT_FALSE(out.empty()) << selector;
    return out;
  }
  static void push(std::vector<Found> & todo, const Found & at) {
    for (size_t i = glay_fragment_child_count(at.f); i--;) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, i);
      todo.push_back({glay_fragment_child(at.f, i), at.x + Px(o.inline_offset), at.y + Px(o.block_offset)});
    }
  }
  static std::string id(const GLAY_Fragment * f) {
    GMARK_Tree_Attribute at;
    const GLAY_Box * b = glay_fragment_box(f);
    const auto * n = b && !glay_box_anonymous(b) ? static_cast<const GMARK_Tree_Node *>(glay_box_node(b)) : nullptr;
    return n && gmark_tree_node_kind(n) == GMARK_TREE_KIND_ELEMENT && gmark_tree_element_get_attribute(n, nullptr, "id", &at)
        ? std::string(at.value, at.value_length)
        : "";
  }
  // Where everything with an `id` of one letter is in the formula.
  std::string shown(const char * selector = "#math") const {
    std::string out;
    for (const Found & k : under(selector)) {
      const std::string name = id(k.f);
      if (name.size() == 1) {
        out += (out.empty() ? "" : " ") + name + number(k.x) + "," + number(k.y);
      }
    }
    return out;
  }
  std::string size(const char * selector) const {
    const GLAY_LogicalSize s = glay_fragment_size(under(selector)[0].f);
    return number(Px(s.inline_size)) + "x" + number(Px(s.block_size));
  }
};

// 40px wide, 16 above the baseline and 4 below it. (An `mspace` of that size would not count for an operator's form.)
std::string letter(const std::string & id, const std::string & style = "") {
  return "<mi id=" + id + " style='font-family:Ahem;" + style + "'>XX</mi>";
}

std::string plus(const std::string & id, const std::string & attributes = "") {
  return "<mo id=" + id + " lspace=5px rspace=5px " + attributes + ">+</mo>";
}

// "a + b + c", 180px wide: a 0 to 40, p 45 to 65, b 70 to 110, q 115 to 135, c 140 to 180.
std::string sum(const std::string & p = "", const std::string & q = "") {
  return letter("a") + plus("p", p) + letter("b") + plus("q", q) + letter("c");
}

std::string in(int width, const std::string & content, const std::string & attributes = "") {
  return "<div style='width:" + std::to_string(width) + "px'><math id=math display=block " + attributes + ">" + content + "</math></div>";
}

std::string lines_of(int width, const std::string & content, const std::string & attributes = "", const std::string & sheet = "") {
  return Laid(in(width, content, attributes), sheet).shown();
}

// ---- the arithmetic

struct Breaker {
  std::vector<GLAY_MathLeaf> leaves;
  std::map<size_t, GLAY_MathIndent> indents;
  std::vector<GLAY_MathLine> lines;
  std::vector<int> places;
  int32_t end = 0;
  void add(int32_t size, GLAY_MathBreakKind before = GLAY_MATH_BREAK_NONE, int32_t space = 0, bool repeats = false) {
    GLAY_MathLeaf l;
    std::memset(&l, 0, sizeof l);
    l.x = U(end + space);
    l.inline_size = U(size);
    l.ascent = U(3);
    l.descent = U(1);
    l.before = before;
    l.repeats = repeats;
    end += space + size;
    leaves.push_back(l);
  }
  static GLAY_Result indent(void * user, size_t at, GLAY_MathLinePlace, GLAY_MathIndent * out, GLAY_Error *) {
    const auto * b = static_cast<const Breaker *>(user);
    const auto found = b->indents.find(at);
    if (found != b->indents.end()) {
      *out = found->second;
    }
    return GLAY_OK;
  }
  // The leaves of each line and where it starts, "~" for one of the group.
  std::string run(int32_t room, bool bounded = true, bool automatic = true, size_t from = 0) {
    GLAY_MathRoom r{bounded, automatic, U(room), from};
    size_t count = 0;
    bool clamped = false;
    lines.assign(leaves.size(), GLAY_MathLine{});
    EXPECT_EQ(glay__math_lines_break(leaves.data(), leaves.size(), &r, &indent, this, lines.data(), &count, &clamped, nullptr), GLAY_OK);
    EXPECT_FALSE(clamped);
    lines.resize(count);
    std::string out;
    for (const GLAY_MathLine & l : lines) {
      out += (out.empty() ? "" : " ") + std::to_string(l.first) + "-" + std::to_string(l.end) + (l.grouped ? "~" : "@") +
          std::to_string(glay_unit_to_raw(l.x));
    }
    return out;
  }
};

constexpr GLAY_MathBreakKind kPlain = GLAY_MATH_BREAK_PLAIN, kGood = GLAY_MATH_BREAK_GOOD, kBad = GLAY_MATH_BREAK_BAD,
                             kForced = GLAY_MATH_BREAK_FORCED;

} // namespace

TEST(MathLines, ALineEndsAtTheLastBreakThatFits) {
  Breaker b;
  b.add(10);
  b.add(10, kPlain, 2);
  b.add(10, kPlain, 2);
  b.add(10, kPlain, 2);
  EXPECT_EQ(b.run(46), "0-4~0");
  EXPECT_EQ(b.run(45), "0-3~0 3-4~0");
  EXPECT_EQ(b.run(34), "0-3~0 3-4~0");
  EXPECT_EQ(b.run(33), "0-2~0 2-4~0") << "the space at a break is on no line";
  EXPECT_EQ(b.run(5), "0-1~0 1-2~0 2-3~0 3-4~0") << "a piece that does not fit is alone";
  EXPECT_EQ(b.run(5, false), "0-4~0");
  EXPECT_EQ(b.run(5, true, false), "0-4~0");
  EXPECT_EQ(Breaker().run(5), "");
}

TEST(MathLines, ABetterBreakIsTakenBeforeALaterOne) {
  Breaker b;
  b.add(10);
  b.add(10, kGood);
  b.add(10, kPlain);
  b.add(10, kBad);
  b.add(10);
  EXPECT_EQ(b.run(50), "0-5~0");
  EXPECT_EQ(b.run(40), "0-1~0 1-5~0");
  EXPECT_EQ(b.run(39), "0-1~0 1-2~0 2-5~0");
  EXPECT_EQ(b.run(20), "0-1~0 1-2~0 2-3~0 3-5~0") << "a poor one where there is no other";
}

TEST(MathLines, WhatIsLeftOfAFormulaStartsAtItsBreak) {
  Breaker b;
  b.add(10);
  b.add(2);
  b.add(10, kPlain, 0, true);
  b.add(2);
  b.add(10, kPlain, 0, true);
  EXPECT_EQ(b.run(20, true, true, 2), "1-4~0 3-5~0") << "with the operator that repeats";
  EXPECT_EQ(b.run(24, true, true, 2), "1-5~0");
  b.indents[2] = GLAY_MathIndent{GLAY_MATH_INDENT_LEAF, 0, U(3)};
  EXPECT_EQ(b.run(40, true, true, 2), "1-5~3") << "a target before all of these lines is as good as none";
}

TEST(MathLines, AForcedBreakIsTakenInAnyRoom) {
  Breaker b;
  b.add(10);
  b.add(10, kForced);
  b.add(10, kPlain);
  EXPECT_EQ(b.run(100), "0-1~0 1-3~0");
  EXPECT_EQ(b.run(100, false), "0-1~0 1-3~0");
  EXPECT_EQ(b.run(5, true, false), "0-1~0 1-3~0");
}

TEST(MathLines, AnOperatorThatRepeatsIsOnBothLines) {
  Breaker b;
  b.add(10);
  b.add(2);
  b.add(10, kPlain, 0, true);
  b.add(2);
  b.add(10, kPlain, 0, true);
  EXPECT_EQ(b.run(20), "0-2~0 1-4~0 3-5~0");
  EXPECT_EQ(b.run(1), "0-2~0 1-4~0 3-5~0");
}

TEST(MathLines, AnIndentIsKeptWhereTheFirstPieceFitsWithIt) {
  const auto at = [](GLAY_MathIndentAlign align, int32_t shift, size_t leaf = 0) { return GLAY_MathIndent{align, leaf, U(shift)}; };
  Breaker b;
  b.add(20);
  b.add(10, kForced);
  b.add(10, kPlain);
  const auto line = [&](GLAY_MathIndent i, int32_t room = 100) {
    b.indents[1] = i;
    const std::string all = b.run(room);
    return all.substr(all.find(' ') + 1);
  };
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_START, 0)), "1-3@0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_START, 80)), "1-3@80");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_START, 81)).substr(0, 6), "1-2@81") << "one piece fits";
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_START, 90)).substr(0, 6), "1-2@90");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_START, 91)), "1-3~0") << "none does";
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_START, -1)), "1-3~0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_CENTER, 0)), "1-3@40");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_CENTER, 40)), "1-3@80");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_CENTER, -40)), "1-3@0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_CENTER, 46)), "1-3~0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_END, 0)), "1-3@80");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_END, -80)), "1-3@0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_END, 1)), "1-3~0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_AUTO, 7)), "1-3~7");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_LEAF, 3, 0)), "1-3~3");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_LEAF_END, 0, 0)), "1-3~0");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_LEAF_END, 5, 0)), "1-3~5");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_LEAF, 3, 1)), "1-3~3") << "what is on no line yet is as good as nothing";
  b.indents[0] = at(GLAY_MATH_INDENT_START, 30);
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_LEAF, 3, 0)), "1-3@33");
  EXPECT_EQ(line(at(GLAY_MATH_INDENT_LEAF_END, 0, 0)), "1-3@30");
}

TEST(MathLines, EveryLineIsTheLongestOfTheBestBreaks) {
  std::mt19937 rng(17);
  for (int round = 0; round < 2000; round++) {
    Breaker b;
    const size_t n = 1 + rng() % 12;
    const int32_t room = static_cast<int32_t>(rng() % 60);
    for (size_t i = 0; i < n; i++) {
      const uint32_t kind = rng() % 8;
      b.add(static_cast<int32_t>(rng() % 20), kind == 7 ? kForced : static_cast<GLAY_MathBreakKind>(kind % 4), static_cast<int32_t>(rng() % 4));
    }
    (void)b.run(room);
    size_t at = 0;
    for (const GLAY_MathLine & l : b.lines) {
      ASSERT_EQ(l.first, at);
      const auto size = [&](size_t end) {
        return glay_unit_to_raw(b.leaves[end - 1].x) + glay_unit_to_raw(b.leaves[end - 1].inline_size) - glay_unit_to_raw(b.leaves[at].x);
      };
      size_t stop = at + 1; // the end of what may be on the line at all
      while (stop < n && b.leaves[stop].before != kForced) {
        stop++;
      }
      size_t want = size(stop) <= room ? stop : 0;
      for (int kind = kGood; !want && kind >= kBad; kind--) {
        for (size_t k = stop - 1; k > at && !want; k--) {
          want = b.leaves[k].before == kind && size(k) <= room ? k : 0;
        }
      }
      for (size_t k = at + 1; !want; k++) {
        want = k == stop || b.leaves[k].before != GLAY_MATH_BREAK_NONE ? k : 0;
      }
      ASSERT_EQ(l.end, want) << "round " << round;
      at = l.end;
    }
    ASSERT_EQ(at, n);
  }
}

TEST(MathLines, LinesAreStackedByTheirHighestAndLowestLeaves) {
  Breaker b;
  b.add(10);
  b.add(10);
  b.add(10, kForced);
  b.leaves[1].ascent = U(7);
  b.leaves[0].descent = U(5);
  b.leaves[2].ascent = U(20);
  (void)b.run(100);
  GLAY_Unit space[2] = {U(99), U(6)}, ascent, descent;
  bool clamped = false;
  glay__math_lines_stack(b.leaves.data(), b.lines.data(), 2, space, &ascent, &descent, &clamped);
  EXPECT_EQ(glay_unit_to_raw(b.lines[0].baseline), 7);
  EXPECT_EQ(glay_unit_to_raw(b.lines[1].baseline), 7 + 5 + 6 + 20);
  EXPECT_EQ(glay_unit_to_raw(ascent), 7);
  EXPECT_EQ(glay_unit_to_raw(descent), 5 + 6 + 20 + 1);
}

// ---- formulas

TEST(MathLines, AFormulaIsBrokenOnlyWhereTheCallerAsks) {
  const std::string body = in(120, sum("", "linebreak=newline"), "indentalign=right");
  const Laid core(body, "", 0), all(body, "", ~GLAY_MATH_EXTENSION_LINEBREAK & 15);
  EXPECT_EQ(core.shown(), "a0,0 p45,0 b70,0 q115,0 c140,0");
  EXPECT_EQ(all.shown(), core.shown());
  EXPECT_EQ(core.size("#math"), "120x20");
}

TEST(MathLines, AFormulaWiderThanItsRoomIsBrokenBeforeAnOperator) {
  const Laid l(in(120, sum()));
  EXPECT_EQ(l.shown(), "a5,0 p50,0 b75,0 q5,20 c30,20") << "110 and 65 wide, flush, the wider in the middle";
  EXPECT_EQ(l.size("#math"), "120x40");
  const GLAY_Baselines b = glay_fragment_baselines(l.under("#math")[0].f);
  EXPECT_EQ(Px(b.first), 16);
  EXPECT_EQ(Px(b.last), 36);
  EXPECT_EQ(lines_of(180, sum()), "a0,0 p45,0 b70,0 q115,0 c140,0");
  EXPECT_EQ(lines_of(179, sum()), "a34.5,0 p79.5,0 b104.5,0 q34.5,20 c59.5,20");
  EXPECT_EQ(lines_of(64, sum()), "a0,0 p0,20 b25,20 q0,40 c25,40") << "a piece wider than the room is alone";
}

TEST(MathLines, AnOperatorIsBeforeOrAfterTheBreakOrBoth) {
  EXPECT_EQ(lines_of(120, sum("", "linebreakstyle=after")), "a15,0 p15,20 b40,20 q85,20 c15,40");
  EXPECT_EQ(lines_of(120, sum("", "linebreakstyle=AFTER")), "a15,0 p15,20 b40,20 q85,20 c15,40");
  EXPECT_EQ(lines_of(120, sum(), "infixlinebreakstyle=after"), "a5,0 p50,0 b5,20 q50,20 c75,20");
  EXPECT_EQ(lines_of(120, sum(), "infixlinebreakstyle=duplicate"), "a15,0 p60,0 p15,20 b40,20 q85,20 q15,40 c40,40");
  EXPECT_EQ(lines_of(120, sum("linebreakstyle=before", "linebreakstyle=before"), "infixlinebreakstyle=duplicate"), "a5,0 p50,0 b75,0 q5,20 c30,20");
}

TEST(MathLines, TheDictionaryHasACommaAtTheEndOfItsLine) {
  const auto comma = [](const std::string & attributes) { return letter("a") + "<mo id=p lspace=5px rspace=5px " + attributes + ">,</mo>" + letter("b"); };
  EXPECT_EQ(lines_of(100, comma("")), "a17.5,0 p62.5,0 b17.5,20");
  EXPECT_EQ(lines_of(100, comma("linebreakstyle=before")), "a17.5,0 p17.5,20 b42.5,20");
  EXPECT_EQ(lines_of(100, comma("linebreakstyle=infixlinebreakstyle")), "a17.5,0 p17.5,20 b42.5,20");
}

TEST(MathLines, AnOperatorSaysWhetherItIsAGoodPlace) {
  EXPECT_EQ(lines_of(100, letter("a") + plus("p", "linebreak=nobreak") + letter("b")), "a0,0 p45,0 b70,0");
  EXPECT_EQ(lines_of(120, sum("linebreak=goodbreak")), "a27.5,0 p27.5,20 b52.5,20 q27.5,40 c52.5,40");
  EXPECT_EQ(lines_of(120, sum("", "linebreak=badbreak")), "a27.5,0 p27.5,20 b52.5,20 q27.5,40 c52.5,40");
  EXPECT_EQ(lines_of(100, letter("a") + plus("p", "form=prefix") + letter("b")), "a0,0 p45,0 b70,0") << "only an infix operator is a place by itself";
  EXPECT_EQ(lines_of(100, letter("a") + plus("p", "form=prefix linebreak=badbreak") + letter("b")), "a17.5,0 p17.5,20 b42.5,20");
}

TEST(MathLines, NothingIsBrokenAtAnInvisibleOperatorThatWouldNotBeMissed) {
  const auto with = [](const char * c) { return Laid(in(60, letter("a") + "<mo>" + c + "</mo>" + letter("b"))).size("#math"); };
  EXPECT_EQ(with("&#x2061;"), "60x20");
  EXPECT_EQ(with("&#x2064;"), "60x20");
  EXPECT_EQ(with("&#x2062;"), "60x40");
  EXPECT_EQ(with("&#x2063;"), "60x40");
  EXPECT_EQ(lines_of(120, letter("a") + plus("p") + letter("b") + "<mo>&#x2062;</mo>" + letter("c")), "a7.5,0 p7.5,20 b32.5,20 c72.5,20")
      << "the plus is a better place, though more would fit";
}

TEST(MathLines, OverflowOfTheFormulaStopsTheBreaksThatAreNotForced) {
  EXPECT_EQ(lines_of(120, sum(), "overflow=scale"), "a0,0 p45,0 b70,0 q115,0 c140,0");
  EXPECT_EQ(lines_of(120, sum(), "overflow=linebreak"), "a5,0 p50,0 b75,0 q5,20 c30,20");
  EXPECT_EQ(lines_of(120, sum("linebreak=newline"), "overflow=scroll"), "a0,0 p0,20 b25,20 q70,20 c95,20");
  EXPECT_EQ(lines_of(120, sum("linebreak=newline indentalign=right"), "overflow=scroll"), "a0,0 p0,20 b25,20 q70,20 c95,20") << "it has no room for that";
}

TEST(MathLines, ASpaceBreaksAfterItself) {
  const auto space = [](const std::string & a) { return letter("a") + "<mspace id=s width=10px " + a + "></mspace>" + letter("b"); };
  EXPECT_EQ(lines_of(400, space("linebreak=newline")), "a175,0 s215,16 b175,20");
  EXPECT_EQ(lines_of(80, space("")), "a0,0 s40,16 b50,0");
  EXPECT_EQ(lines_of(80, space("linebreak=goodbreak")), "a15,0 s55,16 b15,20");
}

TEST(MathLines, ALineIsIndentedAsItsBreakSays) {
  const auto two = [](const std::string & p, const std::string & math = "", int width = 400) {
    return lines_of(width, letter("a") + plus("p", "linebreak=newline " + p) + letter("b"), math);
  };
  EXPECT_EQ(two(""), "a167.5,0 p167.5,20 b192.5,20");
  EXPECT_EQ(two("indentalign=left"), "a180,0 p0,20 b25,20");
  EXPECT_EQ(two("indentalign=left indentshift=10px"), "a180,0 p10,20 b35,20");
  EXPECT_EQ(two("indentalign=left indentshift=25%"), "a180,0 p100,20 b125,20");
  EXPECT_EQ(two("indentalign=center"), "a180,0 p167.5,20 b192.5,20");
  EXPECT_EQ(two("indentalign=right"), "a180,0 p335,20 b360,20");
  EXPECT_EQ(two("indentalign=right indentalignlast=left"), "a180,0 p0,20 b25,20");
  EXPECT_EQ(two("indentalign=right indentalignlast=indentalign"), "a180,0 p335,20 b360,20");
  EXPECT_EQ(two("indentalign=wrong", "indentalign=right"), "a360,0 p335,20 b360,20") << "an invalid value is none";
  EXPECT_EQ(two("", "indentalign=right indentalignfirst=left"), "a0,0 p335,20 b360,20");
  EXPECT_EQ(two("", "indentalign=left indentshift=100px", 120), "a27.5,0 p27.5,20 b52.5,20") << "neither line has room for that";
  EXPECT_EQ(lines_of(400, sum("linebreak=newline", "linebreak=newline"),
                "indentalign=left indentshift=10px indentalignlast=right indentshiftlast=-20px"),
      "a10,0 p10,20 b35,20 q315,40 c340,40");
  EXPECT_EQ(lines_of(400, letter("a") + plus("p") + letter("b"), "indentalignfirst=right"), "a290,0 p335,0 b360,0") << "the only line";
}

TEST(MathLines, AnMstyleHandsItsAttributesDownAndAnMrowDoesNot) {
  const std::string two = letter("a") + plus("p", "linebreak=newline") + letter("b");
  EXPECT_EQ(lines_of(400, "<mstyle id=s indentalign=left>" + two + "</mstyle>"), "s0,0 a0,0 p0,20 b25,20");
  EXPECT_EQ(lines_of(400, "<mrow id=s indentalign=left>" + two + "</mrow>"), "s167.5,0 a167.5,0 p167.5,20 b192.5,20");
  EXPECT_EQ(lines_of(400, "<mstyle id=s indentalign=left>" + two + "</mstyle>", "indentalign=right"), "s0,0 a0,0 p0,20 b25,20") << "the nearest";
  EXPECT_EQ(lines_of(400, letter("a") + "<mstyle indentalign=left>" + plus("p", "linebreak=newline") + "</mstyle>" + letter("b")),
      "a180,0 p0,20 b25,20") << "around an operator";
}

TEST(MathLines, ALineIsAlignedWithAnElementBeforeIt) {
  const auto with = [](const std::string & q, const std::string & math = "") { return lines_of(400, sum("", "linebreak=newline " + q), math); };
  EXPECT_EQ(with("indentalign=id indenttarget=b"), "a132.5,0 p177.5,0 b202.5,0 q202.5,20 c227.5,20");
  EXPECT_EQ(with("indentalign=ID", "indenttarget=b"), "a132.5,0 p177.5,0 b202.5,0 q202.5,20 c227.5,20");
  EXPECT_EQ(with("indentalign=id indenttarget=none"), "a145,0 p190,0 b215,0 q145,20 c170,20");
  EXPECT_EQ(with("indentalign=id indenttarget=c"), "a145,0 p190,0 b215,0 q145,20 c170,20") << "it is after the break";
  EXPECT_EQ(with("indentalign=id"), "a145,0 p190,0 b215,0 q145,20 c170,20");
}

TEST(MathLines, LeftIsLeftInAFormulaRightToLeft) {
  // Inline offsets, from the right.
  EXPECT_EQ(lines_of(120, sum(), "dir=rtl"), "a5,0 p50,0 b75,0 q5,20 c30,20");
  EXPECT_EQ(lines_of(400, sum("", "linebreak=newline indentalign=left"), "dir=rtl"), "a145,0 p190,0 b215,0 q335,20 c360,20");
  EXPECT_EQ(lines_of(400, sum("", "linebreak=newline indentalign=right"), "dir=rtl"), "a145,0 p190,0 b215,0 q0,20 c25,20");
  EXPECT_EQ(lines_of(400, sum("", "linebreak=newline indentalign=id indenttarget=b"), "dir=rtl"), "a145,0 p190,0 b215,0 q190,20 c215,20");
}

TEST(MathLines, TheSpaceBetweenLinesIsOfTheFontOrTheAuthor) {
  const Laid l(in(120, sum(), "lineleading=6px"));
  EXPECT_EQ(l.shown(), "a5,0 p50,0 b75,0 q5,26 c30,26");
  EXPECT_EQ(l.size("#math"), "120x46");
  EXPECT_EQ(lines_of(120, sum("lineleading=6px", "lineleading=2px")), "a5,0 p50,0 b75,0 q5,22 c30,22") << "that of the break";
  // MathLeading is 150 of 1000 units, so 3px.
  const std::string two = letter("a") + "<mspace width=0 linebreak=newline></mspace>" + letter("b"), stix = "math{font-family:STIX}";
  EXPECT_EQ(lines_of(40, two, "", stix), "a0,0 b0,23");
  EXPECT_EQ(lines_of(40, two, "lineleading=50%", stix), "a0,0 b0,21.5");
}

TEST(MathLines, ARowIsBrokenAndHasOneFragmentAroundItsLines) {
  const Laid l(in(120, letter("a") + plus("p") + "<mrow id=r><mrow id=s>" + letter("b") + "</mrow>" + plus("q") + letter("c") + "</mrow>"));
  EXPECT_EQ(l.shown(), "a5,0 p50,0 r5,0 s75,0 b75,0 q5,20 c30,20");
  EXPECT_EQ(l.size("#r"), "110x40");
  EXPECT_EQ(l.size("#s"), "40x20");
  const GLAY_Baselines b = glay_fragment_baselines(l.under("#r")[0].f);
  EXPECT_EQ(Px(b.first), 16);
  EXPECT_EQ(Px(b.last), 36);
  // The space at the break is not the row's either.
  const Laid t(in(60, letter("a") + "<mrow id=r>" + plus("p", "form=infix") + letter("b") + "</mrow>"));
  EXPECT_EQ(t.shown(), "a0,0 r0,20 p0,20 b25,20");
  EXPECT_EQ(t.size("#r"), "65x20");
  EXPECT_EQ(lines_of(120, letter("a") + plus("p") + "<mrow id=r>" + letter("b") + plus("q") + letter("c") + "</mrow>", "infixlinebreakstyle=duplicate"),
      "a15,0 p60,0 p15,20 r15,20 b40,20 q85,20 q15,40 c40,40")
      << "an operator of the formula's own is in no row";
}

TEST(MathLines, ARowWithABoxOfItsOwnStaysWhole) {
  const auto row = [](const std::string & attributes, const std::string & b = letter("b")) {
    const Laid l(in(120, letter("a") + plus("p") + "<mrow id=r " + attributes + ">" + b + plus("q") + letter("c") + "</mrow>"));
    return l.size("#r");
  };
  EXPECT_EQ(row(""), "110x40");
  EXPECT_EQ(row("style='color:red;opacity:.5;transform:translate(1px)'"), "110x40");
  EXPECT_EQ(row("style='padding-left:1px'"), "111x20");
  const Laid moved(in(120, letter("a") + plus("p") + "<mrow id=r style='transform:translate(50%,25%)'>" + letter("b") + plus("q") + letter("c") + "</mrow>"));
  const GLAY_FragmentTransform * t = glay_fragment_transform(moved.under("#r")[0].f);
  ASSERT_NE(t, nullptr);
  EXPECT_EQ(t->m[12], 55) << "half of the box around both lines";
  EXPECT_EQ(t->m[13], 10);
  EXPECT_EQ(row("style='border-top:1px solid'"), "110x21");
  for (const char * style : {"margin:1px", "position:relative", "max-width:200px", "min-height:20px", "overflow:hidden", "contain:layout", "direction:rtl"}) {
    EXPECT_EQ(row(std::string("style='") + style + "'"), "110x20") << style;
  }
  EXPECT_EQ(row("", letter("b") + "<mi style='position:absolute'>1</mi>"), "110x20") << "a positioned box is where its row is";
  EXPECT_EQ(row("", letter("b") + "<mrow><mtext><span style='position:absolute'>1</span></mtext></mrow>"), "110x20");
  EXPECT_EQ(row("", letter("b", "position:relative")), "110x20");
}

TEST(MathLines, WhatIsNoRowIsNotBroken) {
  for (const char * element : {"msqrt", "mpadded", "mphantom"}) {
    const std::string name = element;
    const Laid l(in(60, "<" + name + " id=r>" + sum() + "</" + name + ">"));
    const bool row = name == "mphantom";
    EXPECT_EQ(l.under("#q")[0].f != nullptr && l.shown("#r").find("p0,20") != std::string::npos, row) << name << " " << l.shown("#r");
  }
}

TEST(MathLines, AChildThatIsMovedIsMovedFromItsPlaceOnItsLine) {
  const std::string b = letter("b", "position:relative;left:3px;top:1px");
  EXPECT_EQ(lines_of(60, letter("a") + plus("p") + b), "a0,0 p0,20 b28,21");
}

TEST(MathLines, AFormulaIsAsNarrowAsItsWidestPieceAndAsWideAsItsLines) {
  const auto laid = [](const std::string & style, const std::string & content) {
    const Laid l("<div style='" + style + "'><math id=math>" + content + "</math></div>");
    return l.size("#math") + " " + l.shown();
  };
  EXPECT_EQ(laid("width:min-content", sum()), "65x60 a0,0 p0,20 b25,20 q0,40 c25,40");
  EXPECT_EQ(laid("float:left", sum()), "180x20 a0,0 p45,0 b70,0 q115,0 c140,0");
  EXPECT_EQ(laid("width:120px", sum()), "120x40 a0,0 p45,0 b70,0 q0,20 c25,20");
  EXPECT_EQ(laid("float:left", sum("", "linebreak=newline")), "110x40 a0,0 p45,0 b70,0 q0,20 c25,20");
  EXPECT_EQ(laid("float:left", sum("", "linebreak=newline indentshift=60px")), "125x40 a0,0 p45,0 b70,0 q60,20 c85,20");
  EXPECT_EQ(laid("width:min-content", sum("linebreak=nobreak")), "110x40 a0,0 p45,0 b70,0 q0,20 c25,20");
}

TEST(MathLines, AFormulaOfOneLineIsAsWideAsWithoutTheExtension) {
  // The parentheses are measured at their widest form, and are narrower.
  const std::string body = "<div><math id=math><mo id=l>(</mo>" + sum() + "<mo id=r>)</mo></math></div>", stix = "math{font-family:STIX}";
  const Laid with(body, stix), without(body, stix, 0);
  EXPECT_EQ(with.size("#math"), without.size("#math"));
  EXPECT_EQ(with.shown(), without.shown());
}

TEST(MathLines, AFormulaOfLinesIsAsWideAsItsOperatorsAreDrawn) {
  const Laid l("<div style='float:left'><math id=math><mo>(</mo>" + letter("a") + plus("p", "linebreak=newline") + letter("b") + "<mo id=r>)</mo></math></div>",
      "math{font-family:STIX}");
  const Laid::Found end = l.under("#r")[0];
  double x = 0;
  for (const Laid::Found & k : l.under("#math")) {
    x = k.f == end.f ? k.x : x;
  }
  EXPECT_GT(x, 40);
  EXPECT_EQ(x + Px(glay_fragment_size(end.f).inline_size), Px(glay_fragment_size(l.under("#math")[0].f).inline_size));
}

TEST(MathLines, AnEntryOfATableIsBrokenInItsColumn) {
  const auto cell = [](const std::string & style) {
    const Laid l("<math><mtable><mtr><mtd id=d style='padding:0;" + style + "'>" + sum() + "</mtd></mtr></mtable></math>");
    return l.size("#d") + " " + l.shown("#d");
  };
  EXPECT_EQ(cell(""), "180x20 d0,0 a0,0 p45,0 b70,0 q115,0 c140,0");
  EXPECT_EQ(cell("width:120px"), "120x40 d0,0 a5,0 p50,0 b75,0 q5,20 c30,20");
}

TEST(MathLines, LinesFollowOneAnotherInAColumnToo) {
  // (The user-agent sheet has every formula horizontal.)
  const std::string sheet = "html, body, div { display: block; margin: 0 } math, math * { display: block math }", mn = "<mn id=";
  const auto laid = [&](const std::string & style) {
    const Laid l("<div style='writing-mode:vertical-lr;height:80px;" + style + "'><math id=math>" + mn + "a>1</mn>" + plus("p") + mn + "b>1</mn>" + plus("q") +
            mn + "c style='font-size:30px'>1</mn></math></div>",
        sheet, GLAY_MATH_EXTENSION_LINEBREAK, false);
    EXPECT_EQ(glay_fragment_flow(l.under("#math")[0].f)->writing_mode, GMARK_CSS_WRITING_MODE_VERTICAL_LR);
    return l.shown();
  };
  EXPECT_EQ(laid(""), "a5,0 p30,0 b55,0 q5,25 c30,20") << "on the central baseline";
  EXPECT_EQ(laid("text-orientation:sideways"), "a5,0 p30,0 b55,0 q5,22 c30,20") << "on the alphabetic one, 4 and 6px from the block-start side";
}

TEST(MathLines, ALongFormulaCostsWhatItHolds) {
  std::string content = letter("a");
  for (int i = 0; i < 4000; i++) {
    content += "<mstyle indentshift=0>" + plus("p") + letter("b") + "</mstyle>";
  }
  const Laid l(in(70, content));
  EXPECT_EQ(l.size("#math").substr(0, 3), "70x");
}

// "a b", with an invisible times `t` between them that shows an X, 20px wide, at a break; and "a b c" with `u` too. One that shows nothing is an
// empty box on the baseline, which is 16px down.
std::string times(const std::string & id, const std::string & attributes = "linebreakmultchar=X") {
  return "<mo id=" + id + " " + attributes + ">&#x2062;</mo>";
}

std::string product(const std::string & attributes = "linebreakmultchar=X") {
  return letter("a") + times("t", attributes) + letter("b");
}

TEST(MathLines, AnInvisibleTimesIsSeenAtABreak) {
  EXPECT_EQ(lines_of(400, product()), "a160,0 t200,16 b200,0");
  EXPECT_EQ(lines_of(60, product()), "a0,0 t0,20 b20,20");
  EXPECT_EQ(lines_of(60, product("linebreakmultchar=X linebreakstyle=after")), "a0,0 t40,0 b0,20");
  EXPECT_EQ(lines_of(60, product("linebreakmultchar=X linebreakstyle=duplicate")), "a0,0 t40,0 t0,20 b20,20");
  EXPECT_EQ(lines_of(60, product("linebreakmultchar=X linebreakstyle=duplicate"), "dir=rtl"), "a0,0 t40,0 t0,20 b20,20");
  EXPECT_EQ(lines_of(80, product("linebreakmultchar=XX linebreak=newline")), "a0,0 t0,20 b40,20") << "the value is a string";
  for (const char * none : {"", "linebreakmultchar=''", "linebreakmultchar='&#x2062;'"}) {
    EXPECT_EQ(lines_of(60, product(none)), "a10,0 t10,36 b10,20") << none;
  }
  EXPECT_EQ(Laid(in(60, product()), "", 0).shown(), "a0,0 t40,16 b40,0");
  EXPECT_EQ(lines_of(60, letter("a") + plus("p", "linebreakmultchar=XX") + letter("b")), "a0,0 p0,20 b25,20") << "it is seen already";
}

TEST(MathLines, WhatAnInvisibleTimesShowsIsInherited) {
  EXPECT_EQ(lines_of(60, product(""), "linebreakmultchar=X"), "a0,0 t0,20 b20,20");
  EXPECT_EQ(lines_of(60, "<mstyle linebreakmultchar=X>" + product("") + "</mstyle>", "linebreakmultchar=XX"), "a0,0 t0,20 b20,20");
  EXPECT_EQ(lines_of(60, "<mrow linebreakmultchar=XX>" + product("") + "</mrow>", "linebreakmultchar=X"), "a0,0 t0,20 b20,20");
  EXPECT_EQ(lines_of(60, "<mstyle linebreakmultchar=''>" + product("") + "</mstyle>", "linebreakmultchar=X"), "a0,0 t0,20 b20,20");
}

TEST(MathLines, ALineHasRoomForWhatIsShownOnIt) {
  const auto three = [](int width, const std::string & style) {
    const std::string attributes = "linebreakmultchar=X linebreakstyle=" + style;
    return lines_of(width, letter("a") + times("t", attributes) + letter("b") + times("u", attributes) + letter("c"));
  };
  EXPECT_EQ(three(100, "after"), "a0,0 t40,16 b40,0 u80,0 c0,20");
  EXPECT_EQ(three(99, "after"), "a9.5,0 t49.5,0 b9.5,20 u49.5,36 c49.5,20");
  EXPECT_EQ(three(99, "before"), "a9.5,0 t49.5,16 b49.5,0 u9.5,20 c29.5,20");
  const auto size = [](const std::string & style, const std::string & attributes) {
    return Laid("<div style='" + style + "'><math id=math>" + product("linebreakmultchar=X " + attributes) + "</math></div>").size("#math");
  };
  EXPECT_EQ(size("width:min-content", ""), "60x40");
  EXPECT_EQ(size("float:left", ""), "80x20");
  EXPECT_EQ(size("float:left", "linebreak=newline linebreakstyle=after"), "60x40");
  EXPECT_EQ(size("float:left", "linebreak=newline style=width:10px"), "50x40") << "of a size of its own";
}

TEST(MathLines, ALineIsAlignedWithWhatIsAfterACharacterThatIsShown) {
  const std::string content = letter("a") + times("t", "linebreakmultchar=X linebreak=newline") + letter("b") +
      plus("q", "form=infix linebreak=newline indentalign=id indenttarget=b") + "<mspace id=c width=10px height=16px depth=4px></mspace>";
  EXPECT_EQ(lines_of(400, content), "a170,0 t170,20 b190,20 q190,40 c215,40");
  EXPECT_EQ(lines_of(400, content, "dir=rtl"), "a170,0 t170,20 b190,20 q195,40 c220,40") << "their left sides, from the right";
}

TEST(MathLines, ARowHoldsWhatIsShownInIt) {
  const std::string attributes = "form=infix linebreakmultchar=X linebreakstyle=duplicate";
  const Laid l(in(100, "<mrow id=r><mrow id=s>" + letter("a") + times("t", attributes) + letter("b") + times("u", attributes) + "</mrow>" + letter("c") + "</mrow>"));
  EXPECT_EQ(l.shown(), "r0,0 s0,0 a0,0 t40,16 b40,0 u80,0 u0,20 c20,20");
  EXPECT_EQ(l.size("#r"), "100x40");
  EXPECT_EQ(l.size("#s"), "100x40");
  const Laid after(in(60, "<mrow id=r>" + letter("a") + times("t", "form=infix linebreakmultchar=X linebreakstyle=after") + "</mrow>" + letter("b")));
  EXPECT_EQ(after.shown(), "r0,0 a0,0 t40,0 b0,20");
  EXPECT_EQ(after.size("#r"), "60x20") << "wider than on the one line";
}

TEST(MathLines, AnInvisibleTimesThatIsEmbellishedIsSeenToo) {
  const auto width = [](int room, const std::string & open, const std::string & close) {
    const Laid l(in(room, letter("a") + open + times("t") + close + letter("b")));
    return Px(glay_fragment_size(l.under("#e")[0].f).inline_size);
  };
  for (const char * element : {"msup", "mfrac"}) {
    const std::string open = std::string("<") + element + " id=e>", close = std::string("<mspace width=1px></mspace></") + element + ">";
    const double one = width(400, open, close), broken = width(70, open, close);
    EXPECT_EQ(broken - one, element[1] == 's' ? 20 : 19) << element;
  }
  EXPECT_EQ(width(70, "<mstyle id=e>", "</mstyle>"), 20);
}

TEST(MathLines, WhatIsShownStandsForTheTextOfItsOperator) {
  const Laid l(in(80, product("linebreakmultchar=XX linebreak=newline")));
  const GLAY_Fragment * line = nullptr;
  for (const Laid::Found & k : l.under("#t")) {
    line = glay_fragment_box(k.f) ? line : k.f;
  }
  ASSERT_NE(line, nullptr);
  GLAY_TextSource source;
  ASSERT_TRUE(glay_text_source(line, 1, &source));
  EXPECT_EQ(source.box_offset, 1u);
  EXPECT_EQ(source.node_offset, 0u);
  size_t start = 9, end = 9;
  ASSERT_TRUE(glay_text_range(line, source.node, 1, 2, &start, &end));
  EXPECT_EQ(start, 0u);
  EXPECT_EQ(end, 2u);
  EXPECT_FALSE(glay_text_range(line, source.node, 3, 4, &start, &end));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// ---- apart in columns (CSS Fragmentation 3, 3.1: between lines is a place to break at)

namespace {

// `content` in columns without a gap, of which each is `width` by `height`.
std::string columns(int width, int height, const std::string & content, const std::string & style = "", const std::string & sheet = "") {
  const Laid l("<div id=page style='column-fill:auto;column-gap:0;column-count:6;width:" + std::to_string(6 * width) + "px;height:" + std::to_string(height) +
          "px;" + style + "'>" + content + "</div>",
      sheet);
  return l.result ? l.shown("#page") : "";
}

std::string formula(const std::string & content, const std::string & attributes = "") {
  return "<math id=math display=block " + attributes + ">" + content + "</math>";
}

} // namespace

TEST(MathLines, LinesGoApartInColumns) {
  // 120px wide it is "a + b" over "+ c", of 20px each: a5,0 p50,0 b75,0 q5,20 c30,20.
  EXPECT_EQ(columns(120, 40, formula(sum())), "a5,0 p50,0 b75,0 q5,20 c30,20");
  EXPECT_EQ(columns(120, 39, formula(sum())), "a5,0 p50,0 b75,0 q125,0 c150,0") << "flush with the line in the column before";
  EXPECT_EQ(columns(120, 20, formula(sum())), "a5,0 p50,0 b75,0 q125,0 c150,0");
  EXPECT_EQ(columns(120, 40, "<div style='height:20px'></div>" + formula(sum())), "a5,20 p50,20 b75,20 q125,0 c150,0");
  EXPECT_EQ(columns(120, 40, "<div style='height:21px'></div>" + formula(sum())), "a125,0 p170,0 b195,0 q125,20 c150,20") << "no line fits: all of it moves";
  EXPECT_EQ(columns(120, 40, "<div style='height:21px'></div><math id=f display=block>" + sum() + "</math>"), "f120,0 a125,0 p170,0 b195,0 q125,20 c150,20");
  EXPECT_EQ(columns(120, 40, "<div style='height:21px'></div><math id=f display=block style='border-top:5px solid'>" + letter("a") + "</math>"),
      "f120,0 a160,5")
      << "nothing of it is left behind";
  const std::string five = sum() + plus("r") + letter("d") + plus("s") + letter("e") + plus("t") + letter("g");
  EXPECT_EQ(columns(120, 40, formula(five)), "a5,0 p50,0 b75,0 q5,20 c30,20 r125,0 d150,0 s125,20 e150,20 t245,0 g270,0") << "two to a column";
  EXPECT_EQ(columns(120, 10, formula(sum())), "a5,0 p50,0 b75,0 q125,0 c150,0") << "a line higher than a column is one to a column";
  EXPECT_EQ(columns(200, 20, formula(sum())), "a10,0 p55,0 b80,0 q125,0 c150,0") << "one line";
}

TEST(MathLines, BalancedColumnsShareOutTheLines) {
  const std::string five = sum() + plus("r") + letter("d") + plus("s") + letter("e") + plus("t") + letter("g");
  const auto balanced = [](int count, const std::string & content) {
    return columns(120, 400, content,
        "column-fill:balance;height:auto;column-count:" + std::to_string(count) + ";width:" + std::to_string(120 * count) + "px");
  };
  EXPECT_EQ(balanced(3, formula(five)), columns(120, 40, formula(five))) << "two to a column and one";
  EXPECT_EQ(balanced(2, formula(five)), columns(120, 60, formula(five)));
  EXPECT_EQ(balanced(5, formula(five)), columns(120, 20, formula(five)));
  EXPECT_EQ(balanced(6, formula(five)), columns(120, 20, formula(five))) << "a column more changes nothing";
  const std::string first = "<div style='contain:size;height:30px'></div>" + formula(five);
  EXPECT_EQ(balanced(2, first), columns(120, 70, first)) << "the first line that has no room says how much is lacking";
}

TEST(MathLines, WhatFollowsALineBrokenOffComesAfterIt) {
  const std::string after = "<div id=z style='height:3px'></div>";
  EXPECT_EQ(columns(120, 30, formula(sum()) + after), "a5,0 p50,0 b75,0 q125,0 c150,0 z120,20");
  EXPECT_EQ(columns(120, 30, formula(sum(), "style='padding:5px 0;border-bottom:2px solid'") + after), "a5,5 p50,5 b75,5 q125,0 c150,0 z120,27");
  EXPECT_EQ(columns(120, 40, formula(sum(), "style='height:50px'") + after), "a5,0 p50,0 b75,0 q5,20 c30,20 z120,10") << "its height goes on after its lines";
  EXPECT_EQ(columns(120, 20, formula(sum(), "style='height:50px'") + after), "a5,0 p50,0 b75,0 q125,0 c150,0 z240,10");
  EXPECT_EQ(columns(120, 40, "<div style='height:10px'></div>" + formula(sum(), "style='break-inside:avoid'") + after),
      "a125,0 p170,0 b195,0 q125,20 c150,20 z240,0");
}

TEST(MathLines, OrphansAndWidowsAreNotOfAFormula) {
  // "Applies to: block containers that establish an inline formatting context".
  EXPECT_EQ(columns(120, 20, formula(sum(), "style='orphans:2;widows:2'")), "a5,0 p50,0 b75,0 q125,0 c150,0");
}

TEST(MathLines, AnOperatorOnBothLinesIsInBothColumns) {
  const std::string both = "linebreakstyle=duplicate";
  const std::string whole = columns(140, 40, formula(sum("", both))), apart = columns(140, 20, formula(sum("", both)));
  EXPECT_EQ(whole, "a2.5,0 p47.5,0 b72.5,0 q117.5,0 q2.5,20 c27.5,20");
  EXPECT_EQ(apart, "a2.5,0 p47.5,0 b72.5,0 q117.5,0 q142.5,0 c167.5,0");
}

TEST(MathLines, ARowOnLinesInTwoColumnsHasAFragmentInEach) {
  const auto rows = [](int height) {
    const Laid l("<div id=page style='column-fill:auto;column-gap:0;column-count:3;width:360px;height:" + std::to_string(height) + "px'>" +
        formula("<mrow id=r>" + sum() + "</mrow>") + "</div>");
    std::string out;
    for (const Laid::Found & k : l.under("#page")) {
      if (Laid::id(k.f) == "r") {
        const GLAY_LogicalSize s = glay_fragment_size(k.f);
        out += (out.empty() ? "" : " ") + number(k.x) + "," + number(k.y) + ":" + number(Px(s.inline_size)) + "x" + number(Px(s.block_size)) +
            "^" + number(Px(glay_fragment_baselines(k.f).first)) + (glay_fragment_part(k.f) == GLAY_FRAGMENT_CONTINUED ? "+" + number(Px(glay_fragment_consumed_block_size(k.f))) : "");
      }
    }
    return out + " | " + l.shown("#page");
  };
  EXPECT_EQ(rows(40), "5,0:110x40^16 | r5,0 a5,0 p50,0 b75,0 q5,20 c30,20");
  EXPECT_EQ(rows(20), "5,0:110x20^16 125,0:65x20^16+20 | r5,0 a5,0 p50,0 b75,0 r125,0 q125,0 c150,0");
}

TEST(MathLines, ABreakValueInAFormulaAsksForNothing) {
  const std::string p = plus("p", "style='break-before:column'");
  EXPECT_EQ(columns(200, 40, formula(letter("a") + p + letter("b"))), columns(200, 40, formula(letter("a") + plus("p") + letter("b"))));
  const std::string first = formula("<mi id=a style='font-family:Ahem;break-before:column'>XX</mi>" + plus("p") + letter("b"));
  EXPECT_EQ(columns(200, 40, "<div style='height:10px'></div>" + first), "a45,10 p90,10 b115,10");
  EXPECT_EQ(columns(200, 40, "<div style='position:relative'><b style='display:inline-block'>X<i style='position:absolute;top:0;left:0;width:200px'>" + first +
                  "</i></b></div>"),
      "a45,0 p90,0 b115,0")
      << "nor is one said to be forced in a box around it";
  EXPECT_EQ(columns(200, 40, "<div><i style='float:left;width:200px'>" + first + "</i>X</div>"), "a45,0 p90,0 b115,0");
}

TEST(MathLines, AFormulaInALineStaysWhole) {
  // An atomic box of the line; and one that is not asked to break has no lines.
  EXPECT_EQ(columns(120, 20, "<math style='width:120px'>" + sum() + "</math>"), "a0,0 p45,0 b70,0 q0,20 c25,20");
  const Laid l("<div id=page style='column-fill:auto;column-gap:0;column-count:3;width:360px;height:20px'>" + formula(sum()) + "</div>", "", 0);
  EXPECT_EQ(l.shown("#page"), "a0,0 p45,0 b70,0 q115,0 c140,0");
}

TEST(MathLines, ColumnsOfOneFormulaAddUpToTheWholeOfIt) {
  // However high the columns are, every line is once in them, in its order, and as far along as in the formula laid whole.
  std::string content = letter("a");
  for (char c = 'b'; c < 'j'; c++) {
    content += plus(std::string(1, static_cast<char>(c + 13))) + letter(std::string(1, c));
  }
  const auto parsed = [](const std::string & text) {
    std::vector<std::string> out;
    for (size_t at = 0; at < text.size();) {
      const size_t end = std::min(text.find(' ', at), text.size());
      const size_t comma = text.find(',', at);
      out.push_back(text.substr(at, 1) + number(std::fmod(std::stod(text.substr(at + 1, comma - at - 1)), 120)));
      at = end + 1;
    }
    return out;
  };
  const std::vector<std::string> whole = parsed(columns(120, 400, formula(content)));
  EXPECT_EQ(whole.size(), 17u);
  for (int height = 20; height < 110; height += 7) {
    EXPECT_EQ(parsed(columns(120, height, formula(content))), whole) << height;
  }
}

namespace {

// `content` in two regions, 20 and 40px high, of these widths.
std::string regions(int first, int second, const std::string & content) {
  const Laid l("<div class=x>" + formula(content) + "</div><div id=page><div class=r style='height:20px;width:" + std::to_string(first) +
          "px'></div><div class=r style='height:40px;width:" + std::to_string(second) + "px'></div></div>",
      ".x{flow-into:x} .r{flow-from:x}");
  return l.shown("#page");
}

} // namespace

TEST(MathLines, WhatIsLeftIsBrokenAnewInAnotherWidth) {
  const std::string content = sum() + plus("r") + letter("d");
  EXPECT_EQ(regions(120, 120, content), "a5,0 p50,0 b75,0 q5,20 c30,20 r5,40 d30,40");
  EXPECT_EQ(regions(120, 200, content), "a5,0 p50,0 b75,0 q32.5,20 c57.5,20 r102.5,20 d127.5,20");
  EXPECT_EQ(regions(200, 120, content), "a10,0 p55,0 b80,0 q125,0 c150,0 r27.5,20 d52.5,20");
}

TEST(MathLines, ALineThatIsBrokenAnewShowsWhatItStartsWith) {
  EXPECT_EQ(regions(70, 200, letter("a") + times("t") + letter("b")), "a5,0 t70,20 b90,20");
}

TEST(MathLines, TheLastLineIsTheLastInAnotherWidthToo) {
  // `indentalignlast` is of the last line, `indentalign` of the ones between, `indentalignfirst` of the first: the one left is not that.
  const std::string content = "<mstyle indentalignfirst=right indentalign=left indentalignlast=left>" + sum() + "</mstyle>";
  EXPECT_EQ(regions(120, 200, content), "a10,0 p55,0 b80,0 q0,20 c25,20");
  EXPECT_EQ(regions(120, 70, "<mstyle indentalignfirst=right indentalign=left indentalignlast=left>" + sum() + plus("r") + letter("d") + "</mstyle>"),
      "a10,0 p55,0 b80,0 q0,20 c25,20 r0,40 d25,40");
}

TEST(MathLines, AnEntryOfATableStaysWhole) {
  const std::string table = "<mtable style='margin:0'><mtr><mtd style='padding:0;width:120px'>" + sum() + "</mtd></mtr></mtable>";
  EXPECT_EQ(columns(120, 20, formula(table)), "a5,0 p50,0 b75,0 q5,20 c30,20");
}

TEST(MathLines, APositionedBoxIsInTheColumnOfItsPlace) {
  const std::string x = "<mspace id=x width=9px height=10px style='position:absolute;";
  const auto placed = [&](int height, const std::string & style, const std::string & around) {
    return columns(120, height, formula(sum() + x + style + "'></mspace>", "style='" + around + "'"), "position:relative");
  };
  // With no place of its own it is at the start corner of the formula, once.
  EXPECT_EQ(placed(40, "", ""), "a5,0 p50,0 b75,0 q5,20 c30,20 x0,0");
  EXPECT_EQ(placed(20, "", ""), "a5,0 p50,0 b75,0 q125,0 c150,0 x0,0");
  EXPECT_EQ(placed(40, "left:0;top:0", "position:relative"), "a5,0 p50,0 b75,0 q5,20 c30,20 x0,0");
  EXPECT_EQ(placed(20, "left:0;top:0", "position:relative"), "a5,0 p50,0 b75,0 x0,0 q125,0 c150,0");
  EXPECT_EQ(placed(20, "left:0;top:25px", "position:relative"), "a5,0 p50,0 b75,0 q125,0 c150,0 x120,5");
  // `bottom` is of the whole formula.
  EXPECT_EQ(placed(40, "left:0;bottom:0", "position:relative"), "a5,0 p50,0 b75,0 q5,20 c30,20 x0,30");
  EXPECT_EQ(placed(20, "left:0;bottom:0", "position:relative"), "a5,0 p50,0 b75,0 q125,0 c150,0 x120,10");
  // A row that holds one stays whole.
  EXPECT_EQ(columns(120, 20, formula("<mrow>" + sum() + x + "'></mspace></mrow>"), "position:relative"), "a0,0 p45,0 b70,0 q115,0 c140,0 x0,0");
}
