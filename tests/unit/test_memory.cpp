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

/**
 * @file
 *
 * The default allocator.
 *
 * Copyright 2026 by Corey Pennycuff
 */

// What a long document holds is bounded by the entry: a telephone book of grid entries with leaders of dots, counted by the
// context's allocator (layout's and layout-inline's memory; markup's is its own).

#include <gtest/gtest.h>

#include "../test_helpers.h"

#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {

/** Counts what is held, by the size each block was asked for. */
struct Held {
  size_t bytes = 0;
  std::map<void *, size_t> blocks;
  GLAY_Allocator a{this, &take, &zeroed, &again, &give};
  void * keep(void * p, size_t n) {
    if (p) {
      blocks[p] = n;
      bytes += n;
    }
    return p;
  }
  void drop(void * p) {
    if (p) {
      bytes -= blocks[p];
      blocks.erase(p);
    }
  }
  static void * take(void * c, size_t n) { return static_cast<Held *>(c)->keep(std::malloc(n ? n : 1), n); }
  static void * zeroed(void * c, size_t n, size_t each) { return static_cast<Held *>(c)->keep(std::calloc(n ? n : 1, each ? each : 1), n * each); }
  static void * again(void * c, void * p, size_t n) {
    Held * h = static_cast<Held *>(c);
    h->drop(p);
    return h->keep(std::realloc(p, n ? n : 1), n);
  }
  static void give(void * c, void * p) {
    static_cast<Held *>(c)->drop(p);
    std::free(p);
  }
};

/** What is held after a book of `entries` is laid out. */
size_t held_by(int entries) {
  std::string body = "<main>";
  for (int i = 0; i < entries; i++) {
    body += "<p class=e><span class=lead></span><span class=who><span>Smith J. 12 High St, Aldmoor</span></span><span class=nr>0113 496 0123</span></p>";
  }
  body += "</main>";
  const Page p(body,
      "body{font:8px/10px Ahem}p{margin:0}main{columns:4;width:680px}.e{display:grid}.e>*{grid-area:1/1}.lead{overflow:hidden;white-space:nowrap}"
      ".lead::before{content:'. . . . . . . . . . . . . . . . . . . . . . . . . . . . . . . . '}.nr{place-self:end;white-space:nowrap}");
  Held held;
  size_t bytes = 0;
  {
    const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &held.a);
    GLAY_LayoutResult * res = nullptr;
    const GLAY_Environment env = viewport(800, 600);
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
    bytes = held.bytes;
    glay_layout_result_unref(res);
  }
  EXPECT_EQ(held.bytes, 0u);
  return bytes;
}

} // namespace

TEST(Memory, AnEntryOfALongDocumentHoldsABoundedNumberOfBytes) {
  const size_t small = held_by(100), large = held_by(200);
  ASSERT_GT(large, small);
  const size_t each = (large - small) / 100;
  printf("held an entry: %zu bytes\n", each);
  EXPECT_LT(each, 26000u);
}

namespace {

/** The block sizes of the `p`s of `body`, in order. `late`: the result is let go after the context that made it. */
std::vector<double> heights(const std::string & body, size_t count, bool late, Held & held) {
  const Page p(body, "body{font:8px/10px Ahem}p{margin:0;width:64px}.size{font-size:16px}.spaced{letter-spacing:3px}.in{text-indent:30px}"
                     ".box b{font-weight:400;padding:0 24px}.up{text-transform:uppercase;word-spacing:40px}");
  std::vector<double> out;
  GLAY_LayoutResult * res = nullptr;
  {
    const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &held.a);
    const GLAY_Environment env = viewport(800, 600);
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
    const GLAY_Fragment * main = glay_layout_result_fragment(res);
    while (main && glay_fragment_child_count(main) == 1) {
      main = glay_fragment_child(main, 0);
    }
    for (size_t i = 0; main && i < glay_fragment_child_count(main); i++) {
      out.push_back(glay_unit_to_px(glay_fragment_size(glay_fragment_child(main, i)).block_size));
    }
    if (!late) {
      glay_layout_result_unref(res);
    }
  }
  if (late) {
    glay_layout_result_unref(res);
  }
  EXPECT_EQ(held.bytes, 0u);
  EXPECT_EQ(out.size(), count);
  return out;
}

} // namespace

// Paragraphs of one text share their shaping only where everything it is shaped from is alike: each is as tall as alone.
TEST(Memory, ParagraphsAlikeShareAndOthersDoNot) {
  const char * kinds[] = {"", "class=size", "class=spaced", "class=in", "class=box", "class=up"};
  const size_t n = sizeof kinds / sizeof *kinds;
  std::vector<double> alone;
  std::string body = "<main>";
  for (size_t i = 0; i < n; i++) {
    const std::string one = std::string("<p ") + kinds[i] + ">aa <b>bb</b> cc</p>";
    Held held;
    alone.push_back(heights("<main>" + one + "<p></p></main>", 2, false, held)[0]);
    body += one + one;
  }
  body += "</main>";
  EXPECT_NE(alone[0], alone[1]);
  EXPECT_NE(alone[0], alone[4]);
  for (bool late : {false, true}) {
    Held held;
    const std::vector<double> all = heights(body, 2 * n, late, held);
    ASSERT_EQ(all.size(), 2 * n);
    for (size_t i = 0; i < all.size(); i++) {
      EXPECT_EQ(all[i], alone[i / 2]) << i << " " << kinds[i / 2];
    }
  }
}

// A paragraph is found again however many others were made since it: a second run of 40 paragraphs adds far less than one of
// 40 others does.
TEST(Memory, ParagraphsAlikeFarApartShare) {
  auto held = [](int second) {
    std::string body = "<main>";
    for (int i = 0; i < 80; i++) {
      body += "<p>" + std::to_string(i < 40 ? i + 100 : i + second) + " aa bb cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt</p>";
    }
    const Page p(body + "</main>", "body{font:8px/10px Ahem}p{margin:0;width:640px}");
    Held h;
    size_t bytes = 0;
    {
      const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &h.a);
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Environment env = viewport(800, 600);
      EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
      bytes = h.bytes;
      glay_layout_result_unref(res);
    }
    EXPECT_EQ(h.bytes, 0u);
    return bytes;
  };
  const size_t alike = held(60), others = held(200);
  printf("held with a run repeated: %zu, not repeated: %zu\n", alike, others);
  EXPECT_LT(alike + 40 * 4000, others);
}

// More paragraphs than are kept: the oldest is let go, and each is still as it would be alone.
TEST(Memory, MoreParagraphsThanAreKept) {
  std::string body = "<main>";
  for (int i = 0; i < 2600; i++) {
    const int n = i % 1300;
    body += std::string(n % 3 ? "<p>" : "<p class=size>") + std::to_string(n) + "</p>";
  }
  Held h;
  const std::vector<double> all = heights(body + "</main>", 2600, false, h);
  for (size_t i = 0; i < all.size(); i++) {
    ASSERT_EQ(all[i], (i % 1300) % 3 ? 10.0 : 10.0) << i;
  }
}

// Paragraphs alike share their laid lines only where the width is the same and nothing else is asked: at another width,
// beside a float and after either, each is as tall as alone, and the result outlives the context.
TEST(Memory, LinesAreSharedOnlyWhereTheyAreTheSame) {
  const std::string text = "aa bb cc dd ee ff";
  const char * kinds[] = {"", "", "width:200px", "", "width:40px", "", "padding-left:24px", ""};
  auto para = [&](const char * style) { return std::string("<div><p style='") + style + "'>" + text + "</p></div>"; };
  std::vector<double> alone;
  std::string body = "<main>";
  for (const char * k : kinds) {
    Held held;
    alone.push_back(heights("<main>" + para(k) + "<p></p></main>", 2, false, held)[0]);
    body += para(k);
  }
  body += "<div style='display:flow-root'><div style='float:left;width:24px;height:25px'></div><p>" + text + "</p></div>";
  body += para("") + "</main>";
  EXPECT_NE(alone[0], alone[2]);
  EXPECT_NE(alone[0], alone[4]);
  for (bool late : {false, true}) {
    Held held;
    const std::vector<double> all = heights(body, alone.size() + 2, late, held);
    ASSERT_EQ(all.size(), alone.size() + 2);
    for (size_t i = 0; i < alone.size(); i++) {
      EXPECT_EQ(all[i], alone[i]) << i << " " << kinds[i];
    }
    EXPECT_GT(all[alone.size()], 25.0) << "beside a float: the lines are narrowed, and pass its foot";
    EXPECT_EQ(all[alone.size() + 1], alone[0]) << "after the float";
  }
}

// Forty paragraphs of one text hold far less than forty of other texts of the same length.
TEST(Memory, ParagraphsAlikeShareTheirLines) {
  auto held = [](bool alike) {
    std::string body = "<main>";
    for (int i = 0; i < 40; i++) {
      body += "<p>" + std::to_string(alike ? 100 : 100 + i) + " aa bb cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt</p>";
    }
    const Page p(body + "</main>", "body{font:8px/10px Ahem}p{margin:0;width:64px}");
    Held h;
    size_t bytes = 0;
    {
      const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &h.a);
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Environment env = viewport(800, 600);
      EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
      bytes = h.bytes;
      glay_layout_result_unref(res);
    }
    EXPECT_EQ(h.bytes, 0u);
    return bytes;
  };
  const size_t alike = held(true), others = held(false);
  printf("held by 40 alike: %zu, by 40 others: %zu\n", alike, others);
  EXPECT_LT(alike * 2, others);
}

// A paragraph that takes another's shaping takes its spans, its strut and its inline boxes too, which are alike: it holds
// none of its own, only what says which of its boxes is which.
TEST(Memory, ParagraphsAlikeKeepNoStylesOfTheirOwn) {
  auto held = [](int count) {
    std::string body = "<main>";
    for (int i = 0; i < count; i++) {
      body += "<p><b>aa</b> <i>bb</i> cc</p>";
    }
    const Page p(body + "</main>", "body{font:8px/10px Ahem}p{margin:0;width:64px}b,i{padding:0 1px}");
    Held h;
    size_t bytes = 0;
    {
      const Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true), nullptr, false, 0, &h.a);
      GLAY_LayoutResult * res = nullptr;
      const GLAY_Environment env = viewport(800, 600);
      EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
      bytes = h.bytes;
      glay_layout_result_unref(res);
    }
    EXPECT_EQ(h.bytes, 0u);
    return bytes;
  };
  const size_t each = (held(80) - held(40)) / 40;
  printf("held by each further paragraph alike: %zu\n", each);
  EXPECT_LT(each, 10000u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
