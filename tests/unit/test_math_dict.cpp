/**
 * @file
 *
 * MathML Core's operator dictionary: every entry of the text's human-readable list and every character that is in none,
 * the fallback of forms, the stretch axis, the combining equivalences, and text that is no operator.
 *
 * Copyright 2026 by Corey Pennycuff
 */

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include "../../src/math/dict_internal.h"
}

namespace {

const GLAY_MathForm FORMS[] = {GLAY_MATH_FORM_INFIX, GLAY_MATH_FORM_PREFIX, GLAY_MATH_FORM_POSTFIX};
const char * const FORM_NAMES[] = {"infix", "prefix", "postfix"};

/* Written here rather than taken from a library, as the check on what the library decodes. */
std::string utf8(uint32_t c) {
  std::string s;
  if (c < 0x80) {
    s += (char)c;
  }
  else if (c < 0x800) {
    s += (char)(0xC0 | (c >> 6));
    s += (char)(0x80 | (c & 0x3F));
  }
  else if (c < 0x10000) {
    s += (char)(0xE0 | (c >> 12));
    s += (char)(0x80 | ((c >> 6) & 0x3F));
    s += (char)(0x80 | (c & 0x3F));
  }
  else {
    s += (char)(0xF0 | (c >> 18));
    s += (char)(0x80 | ((c >> 12) & 0x3F));
    s += (char)(0x80 | ((c >> 6) & 0x3F));
    s += (char)(0x80 | (c & 0x3F));
  }
  return s;
}

/* Values as the entries' file writes them: "lspace rspace properties". */
std::string show(const GLAY_MathOperatorValues & v) {
  std::string s = std::to_string(v.lspace) + " " + std::to_string(v.rspace);
  s += v.stretchy ? " stretchy" : "";
  s += v.symmetric ? " symmetric" : "";
  s += v.largeop ? " largeop" : "";
  s += v.movablelimits ? " movablelimits" : "";
  return s;
}

/* The text is given in a block of exactly its length, so that reading past it is a memory error under a checker. */
GLAY_MathOperatorValues values(const std::string & text, GLAY_MathForm form, bool is_explicit) {
  std::unique_ptr<char[]> exact(new char[text.size()]);
  std::copy(text.begin(), text.end(), exact.get());
  return glay__math_operator_values_of(exact.get(), text.size(), form, is_explicit);
}

std::string given(const std::string & text, GLAY_MathForm form) { return show(values(text, form, true)); }

std::string placed(const std::string & text, GLAY_MathForm form) { return show(values(text, form, false)); }

bool stretches_inline(const std::string & text) {
  std::unique_ptr<char[]> exact(new char[text.size()]);
  std::copy(text.begin(), text.end(), exact.get());
  return glay__math_stretches_inline(exact.get(), text.size());
}

struct Entry {
  std::string values;
  bool stretches_inline;
};
typedef std::map<std::pair<std::string, int>, Entry> Entries;

/* tests/data/math/operators.tsv: the human-readable dictionary, by content and form. */
Entries read_entries() {
  Entries out;
  std::ifstream in("tests/data/math/operators.tsv");
  EXPECT_TRUE(in.good()) << "tests/data/math/operators.tsv cannot be read";
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') {
      continue;
    }
    std::istringstream cells(line);
    std::string content, form, axis, lspace, rspace, flags;
    std::getline(cells, content, '\t');
    std::getline(cells, form, '\t');
    std::getline(cells, axis, '\t');
    std::getline(cells, lspace, '\t');
    std::getline(cells, rspace, '\t');
    std::getline(cells, flags, '\t');
    int f = (int)(std::find(FORM_NAMES, FORM_NAMES + 3, form) - FORM_NAMES);
    EXPECT_LT(f, 3) << line;
    Entry entry = {lspace + " " + rspace + (flags == "-" ? "" : " " + flags), axis == "inline"};
    std::vector<std::string> contents;
    size_t plus = content.find('+');
    size_t dash = content.find('-');
    uint32_t first = (uint32_t)std::stoul(content, nullptr, 16);
    if (plus != std::string::npos) {
      contents.push_back(utf8(first) + utf8((uint32_t)std::stoul(content.substr(plus + 1), nullptr, 16)));
    }
    else {
      uint32_t last = dash == std::string::npos ? first : (uint32_t)std::stoul(content.substr(dash + 1), nullptr, 16);
      for (uint32_t c = first; c <= last; ++c) {
        contents.push_back(utf8(c));
      }
    }
    for (const std::string & text : contents) {
      EXPECT_TRUE(out.emplace(std::make_pair(text, f), entry).second) << "listed twice: " << line;
    }
  }
  return out;
}

const char * const DEFAULT = "5 5";

} // namespace

TEST(MathDictionary, EveryEntryOfTheTextIsFoundOnce) {
  Entries entries = read_entries();
  ASSERT_EQ(entries.size(), 1177u);
  for (const auto & [key, entry] : entries) {
    EXPECT_EQ(given(key.first, FORMS[key.second]), entry.values) << key.first << " " << FORM_NAMES[key.second];
    EXPECT_EQ(stretches_inline(key.first), entry.stretches_inline) << key.first;
  }
}

TEST(MathDictionary, NoOtherCharacterIsAnOperator) {
  Entries entries = read_entries();
  size_t listed = 0;
  std::map<int, size_t> categories;
  std::vector<std::string> wrong;
  for (uint32_t c = 0; c <= 0x10FFFF; ++c) {
    if (c >= 0xD800 && c <= 0xDFFF) {
      continue;
    }
    std::string text = utf8(c);
    for (int f = 0; f < 3; ++f) {
      GLAY_MathOperatorCategory category = glay__math_operator_category(text.data(), text.size(), FORMS[f]);
      ++categories[category];
      if (entries.count({text, f})) {
        ++listed;
      }
      else if (category != GLAY_MATH_OPERATOR_DEFAULT && wrong.size() < 10) {
        wrong.push_back(text + " " + FORM_NAMES[f]);
      }
    }
  }
  EXPECT_EQ(wrong, std::vector<std::string>());
  EXPECT_EQ(listed, 1157u) << "the 1177 entries less the 20 of two characters";
  /* The compact table's counts, less its two-character operators (B 1, C 2, D 1, E 4) and with the two of I that it
     leaves to the algorithm. */
  const std::map<int, size_t> want = {{GLAY_MATH_OPERATOR_FORCE_DEFAULT, 2}, {GLAY_MATH_OPERATOR_A, 313},
      {GLAY_MATH_OPERATOR_B, 107}, {GLAY_MATH_OPERATOR_C, 62}, {GLAY_MATH_OPERATOR_D, 51}, {GLAY_MATH_OPERATOR_E, 36},
      {GLAY_MATH_OPERATOR_F, 30}, {GLAY_MATH_OPERATOR_G, 30}, {GLAY_MATH_OPERATOR_H, 27}, {GLAY_MATH_OPERATOR_I, 24},
      {GLAY_MATH_OPERATOR_J, 22}, {GLAY_MATH_OPERATOR_K, 8}, {GLAY_MATH_OPERATOR_L, 6}, {GLAY_MATH_OPERATOR_M, 3}};
  categories.erase(GLAY_MATH_OPERATOR_DEFAULT);
  EXPECT_EQ(categories, want);
}

TEST(MathDictionary, NoOtherPairOfAsciiCharactersIsAnOperator) {
  Entries entries = read_entries();
  std::set<std::string> found;
  for (char a = 0x20; a < 0x7F; ++a) {
    for (char b = 0x20; b < 0x7F; ++b) {
      std::string text = {a, b};
      for (int f = 0; f < 3; ++f) {
        bool is = glay__math_operator_category(text.data(), 2, FORMS[f]) != GLAY_MATH_OPERATOR_DEFAULT;
        if (is) {
          found.insert(text);
          EXPECT_TRUE(entries.count({text, f})) << text << " " << FORM_NAMES[f];
        }
      }
    }
  }
  EXPECT_EQ(found, (std::set<std::string>{"!!", "&&", "**", "++", "--", "<>", "||"}));
}

TEST(MathDictionary, AnotherFormIsTriedOnlyWhenTheAuthorGaveNone) {
  /* U+0028 is prefix only: an infix one is found last. */
  EXPECT_EQ(given("(", GLAY_MATH_FORM_INFIX), DEFAULT);
  EXPECT_EQ(placed("(", GLAY_MATH_FORM_INFIX), "0 0 stretchy symmetric");
  EXPECT_EQ(placed("(", GLAY_MATH_FORM_POSTFIX), "0 0 stretchy symmetric");
  /* A sum at the end of its row. */
  EXPECT_EQ(given("\u2211", GLAY_MATH_FORM_POSTFIX), DEFAULT);
  EXPECT_EQ(placed("\u2211", GLAY_MATH_FORM_POSTFIX), "3 3 symmetric largeop movablelimits");
  /* In no form. */
  EXPECT_EQ(placed("x", GLAY_MATH_FORM_PREFIX), DEFAULT);
}

TEST(MathDictionary, TheFormsAreTriedInTheTextsOrder) {
  /* U+002B is infix and prefix: a postfix one is infix. */
  EXPECT_EQ(placed("+", GLAY_MATH_FORM_POSTFIX), "4 4");
  /* U+0025 is infix and postfix: a prefix one is infix. */
  EXPECT_EQ(placed("%", GLAY_MATH_FORM_PREFIX), "3 3");
  /* U+0021 is prefix and postfix, with the same values; the category tells them apart. Postfix comes first. */
  EXPECT_EQ(values("!", GLAY_MATH_FORM_INFIX, false).category, GLAY_MATH_OPERATOR_E);
  /* The form that the position gives comes before all of them. */
  EXPECT_EQ(values("!", GLAY_MATH_FORM_PREFIX, false).category, GLAY_MATH_OPERATOR_D);
  EXPECT_EQ(placed("+", GLAY_MATH_FORM_PREFIX), "0 0");
}

TEST(MathDictionary, AForcedDefaultStopsTheFallback) {
  /* U+007C stretches as a fence in its other forms, and not between two operands. */
  GLAY_MathOperatorValues bar = values("|", GLAY_MATH_FORM_INFIX, false);
  EXPECT_EQ(bar.category, GLAY_MATH_OPERATOR_FORCE_DEFAULT);
  EXPECT_EQ(show(bar), DEFAULT);
  EXPECT_EQ(placed("|", GLAY_MATH_FORM_PREFIX), "0 0 stretchy symmetric");
  /* U+223C is prefix and forced infix: a postfix one meets the infix first. */
  EXPECT_EQ(placed("\u223C", GLAY_MATH_FORM_POSTFIX), DEFAULT);
  EXPECT_EQ(placed("\u223C", GLAY_MATH_FORM_PREFIX), "0 0");
}

TEST(MathDictionary, ADoubleBarBetweenOperandsFallsBackToItsPostfixEntry) {
  /* The human-readable list has an infix entry with the default spacing. The normative algorithm has no category for it,
     and forces no default, so it goes on to the postfix entry. */
  EXPECT_EQ(given("||", GLAY_MATH_FORM_INFIX), DEFAULT);
  EXPECT_EQ(placed("||", GLAY_MATH_FORM_INFIX), "0 0");
}

TEST(MathDictionary, AnOverlayIsLookedUpWithoutIt) {
  for (const char * overlay : {"\u0338", "\u20D2"}) {
    std::string o = overlay;
    EXPECT_EQ(given("+" + o, GLAY_MATH_FORM_INFIX), "4 4");
    EXPECT_EQ(given("\u2192" + o, GLAY_MATH_FORM_INFIX), "5 5 stretchy");
    EXPECT_EQ(values("|" + o, GLAY_MATH_FORM_INFIX, false).category, GLAY_MATH_OPERATOR_FORCE_DEFAULT);
    /* Not a third character, and not twice. */
    EXPECT_EQ(given("&&" + o, GLAY_MATH_FORM_INFIX), DEFAULT);
    EXPECT_EQ(given("+" + o + o, GLAY_MATH_FORM_INFIX), DEFAULT);
    /* Not on its own, and not in front. */
    EXPECT_EQ(given(o, GLAY_MATH_FORM_INFIX), DEFAULT);
    EXPECT_EQ(given(o + "+", GLAY_MATH_FORM_INFIX), DEFAULT);
    /* Outside the basic plane it is a third UTF-16 code unit. */
    EXPECT_EQ(given("\U0001EEF0" + o, GLAY_MATH_FORM_POSTFIX), DEFAULT);
  }
  EXPECT_EQ(given("\U0001EEF0", GLAY_MATH_FORM_POSTFIX), "0 0 stretchy");
  /* Another combining character is none of them. */
  EXPECT_EQ(given("+\u0303", GLAY_MATH_FORM_INFIX), DEFAULT);
}

TEST(MathDictionary, TheKeysOfThePairsAreNoCharacters) {
  /* U+0322 is the key of `&&`, and as a character is in no table. With an overlay the text's algorithm goes past the
     step that refuses it, to the entry of `&&`. */
  EXPECT_EQ(given("&&", GLAY_MATH_FORM_INFIX), "4 4");
  EXPECT_EQ(given("\u0322", GLAY_MATH_FORM_INFIX), DEFAULT);
  EXPECT_EQ(given("\u0322\u0338", GLAY_MATH_FORM_INFIX), "4 4");
}

TEST(MathDictionary, TextThatIsNoOperatorHasTheDefault) {
  std::string plus = "+";
  const std::vector<std::string> texts = {
      "",
      std::string(1, '\0'),
      plus + '\0',
      " +",
      "+ ",
      "sin",
      "+++",
      std::string(1 << 20, '+'),
      /* Not valid UTF-8: a lone continuation, a lead byte alone, sequences cut short, an overlong plus and minus sign
         U+2212, a surrogate, a code point past the last, bytes that never occur, and each after and before a plus. */
      "\x80",
      "\xE2",
      "\xE2\x88",
      "\xF0\x9E\xBB",
      "\xC0\xAB",
      "\xE0\x80\xAB",
      "\xF0\x82\x88\x92",
      "\xED\xA0\x80",
      "\xF4\x90\x80\x80",
      "\xFF",
      "\xFE\xFF",
      "+\x80",
      "\x80+",
      "+\xCC",
      "+\xE2\x83",
      /* Unassigned: U+0378, U+2FE0 and U+E0080, a noncharacter, and one for private use. */
      "\u0378",
      "\u2FE0",
      "\U000E0080",
      "\uFFFF",
      "\uE000",
  };
  for (size_t i = 0; i < texts.size(); ++i) {
    for (GLAY_MathForm form : FORMS) {
      for (bool is_explicit : {false, true}) {
        GLAY_MathOperatorValues v = values(texts[i], form, is_explicit);
        EXPECT_EQ(v.category, GLAY_MATH_OPERATOR_DEFAULT) << "text " << i;
        EXPECT_EQ(show(v), DEFAULT) << "text " << i;
      }
    }
    EXPECT_FALSE(stretches_inline(texts[i])) << "text " << i;
  }
  EXPECT_EQ(show(glay__math_operator_values_of(NULL, 0, GLAY_MATH_FORM_INFIX, false)), DEFAULT);
  EXPECT_FALSE(glay__math_stretches_inline(NULL, 0));
}

TEST(MathStretchAxis, IsInlineForTheListedCharactersOnly) {
  size_t count = 0;
  for (uint32_t c = 0; c <= 0x10FFFF; ++c) {
    if (c < 0xD800 || c > 0xDFFF) {
      std::string text = utf8(c);
      count += glay__math_stretches_inline(text.data(), text.size());
    }
  }
  EXPECT_EQ(count, 246u);
  /* Listed, and in no form an operator. */
  EXPECT_TRUE(stretches_inline("\u2500"));
  EXPECT_TRUE(stretches_inline("\uFE35"));
  /* The first and the last, and beside a run's ends. */
  EXPECT_TRUE(stretches_inline("="));
  EXPECT_TRUE(stretches_inline("\U0001EEF1"));
  EXPECT_FALSE(stretches_inline("\U0001EEF2"));
  EXPECT_FALSE(stretches_inline("\u2191"));
}

TEST(MathStretchAxis, IsBlockForMoreThanOneCharacter) {
  EXPECT_TRUE(stretches_inline("\u2192"));
  EXPECT_FALSE(stretches_inline("\u2192\u0338"));
  EXPECT_FALSE(stretches_inline("=="));
}

TEST(MathCombining, EachSpacingCharacterHasTheTextsMarks) {
  size_t count = 0;
  const GLAY_MathCombining * rows = glay__math_combining_of(0x005E, GLAY_MATH_COMBINING_ABOVE, &count);
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(rows[0].combining, 0x0302);
  rows = glay__math_combining_of(0x005E, GLAY_MATH_COMBINING_BELOW, &count);
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(rows[0].combining, 0x032D);
  /* Two for one, in the text's order. */
  rows = glay__math_combining_of(0x002D, GLAY_MATH_COMBINING_BELOW, &count);
  ASSERT_EQ(count, 2u);
  EXPECT_EQ(rows[0].combining, 0x0320);
  EXPECT_EQ(rows[1].combining, 0x0332);
  /* None: in the other style only, and not at all, though its low 16 bits are listed. */
  count = 7;
  EXPECT_EQ(glay__math_combining_of(0x2190, GLAY_MATH_COMBINING_BELOW, &count), nullptr);
  EXPECT_EQ(count, 0u);
  EXPECT_EQ(glay__math_combining_of(0x1005E, GLAY_MATH_COMBINING_ABOVE, &count), nullptr);
}

TEST(MathCombining, EachMarkHasItsSpacingCharacters) {
  std::vector<uint32_t> overline;
  const GLAY_MathCombining * row = glay__math_spacing_of(0x0305, GLAY_MATH_COMBINING_ABOVE, NULL);
  for (; row != NULL; row = glay__math_spacing_of(0x0305, GLAY_MATH_COMBINING_ABOVE, row + 1)) {
    overline.push_back(row->spacing);
  }
  EXPECT_EQ(overline, (std::vector<uint32_t>{0x002D, 0x00AF, 0x203E, 0x2212}));
  EXPECT_EQ(glay__math_spacing_of(0x0305, GLAY_MATH_COMBINING_BELOW, NULL), nullptr);
  /* The table's last row, and past it. */
  row = glay__math_spacing_of(0x20EF, GLAY_MATH_COMBINING_ABOVE, glay__math_spacing_of(0x20EF, GLAY_MATH_COMBINING_ABOVE, NULL) + 1);
  ASSERT_NE(row, nullptr);
  EXPECT_EQ(row->spacing, 0x27F6);
  EXPECT_EQ(glay__math_spacing_of(0x20EF, GLAY_MATH_COMBINING_ABOVE, row + 1), nullptr);
}

TEST(MathCombining, BothDirectionsReadTheSameRows) {
  ASSERT_EQ(glay__math_combining_count, 39u);
  for (size_t i = 0; i < glay__math_combining_count; ++i) {
    const GLAY_MathCombining * want = &glay__math_combining[i];
    GLAY_MathCombiningStyle style = (GLAY_MathCombiningStyle)want->style;
    size_t count = 0;
    const GLAY_MathCombining * rows = glay__math_combining_of(want->spacing, style, &count);
    ASSERT_NE(rows, nullptr);
    EXPECT_TRUE(want >= rows && want < rows + count) << i;
    EXPECT_EQ(glay__math_spacing_of(want->combining, style, want), want);
  }
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
