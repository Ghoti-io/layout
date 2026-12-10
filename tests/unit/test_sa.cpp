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

// Line breaks inside the scripts only a dictionary segments (Thai, Lao, Khmer, Myanmar: UAX #14's class SA; design.md
// §12, "Dictionary line breaking"): one word-list segmenter per context, made the first time a paragraph holds such
// text, given to every paragraph; the caller's callback in its place; and memory running out as a failure, never as a
// paragraph without its breaks.
//
// The test font is Ahem, which maps no Thai: the text is set in its .notdef glyph, a 1em square, so what is tested is
// where the lines break, not the glyphs. The positions are checked against the segmenter's own answer, asked here
// through unicode's line breaking with the same word lists: at a width narrower than any word, each line is one
// stretch between two break opportunities.

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <ghoti.io/unicode/break.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// "Thai is a beautiful language" and "Thailand" (ภาษาไทยเป็นภาษาที่สวยงาม, ประเทศไทย): words of the word list, no spaces.
const char * const kThai = "ภาษาไทยเป็นภาษา"
                           "ที่สวยงาม";
const char * const kThai2 = "ประเทศไทย";

const char * const kSheet = "body{font:20px/1 Ahem} div{width:1px}";

// The byte offsets where the lines of `owner` start, after the first.
std::vector<size_t> line_starts(const GLAY_Fragment * f, const void * owner, const void * here = nullptr,
    std::vector<size_t> * out = nullptr) {
  std::vector<size_t> mine;
  if (!out) {
    out = &mine;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (!b) {
      if (here == owner) {
        const GLAYINLINE_Line * l = glay__inline_fragment_line(k, nullptr, nullptr);
        if (l && l->start > 0) {
          out->push_back(l->start);
        }
      }
      continue;
    }
    line_starts(k, owner, glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE ? glay_box_node(b) : here, out);
  }
  return mine;
}

// The break opportunities unicode gives `text` with its word-list segmenter, inside the text (not at its end).
std::vector<size_t> dictionary_breaks(const std::string & text) {
  GUNI_SaDictionary * d = guni_sa_dictionary_create(nullptr);
  EXPECT_NE(d, nullptr);
  GUNI_BreakProvider p = guni_sa_dictionary_provider(d);
  GUNI_BreakOptions o{};
  o.kind = GUNI_BREAK_LINE;
  o.provider = &p;
  GUNI_BreakIter it;
  guni_break_iter_init(&it, &o, text.data(), text.size());
  std::vector<size_t> out;
  size_t at = 0;
  while (guni_break_iter_next(&it, &at)) {
    if (at < text.size()) {
      out.push_back(at);
    }
  }
  guni_sa_dictionary_free(d);
  return out;
}

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  GLAY_Result status = GLAY_OK;
  std::string message;
  ~Laid() {
    glay_layout_result_unref(result);
  }
};

void lay(GLAY_Context * c, Laid & out) {
  GLAY_Environment env = viewport();
  GLAY_Error e{};
  out.status = glay_context_layout(c, &env, &out.result, &e);
  out.message = std::string(e.message ? e.message : "") + " " + (e.field ? e.field : "");
}

GLAY_Context * make(const Page & p, const GLAY_Allocator * a = nullptr,
    bool (*cb)(void *, const GUNI_BreakText *, size_t, size_t, size_t) = nullptr, void * user = nullptr) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  o.allocator = a;
  o.sa_break_at = cb;
  o.sa_break_user = user;
  GLAY_Context * c = nullptr;
  EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  return c;
}

} // namespace

// The breaks inside a Thai run are the word list's, and the context makes its segmenter once, the first time a
// paragraph holds such text: not for a page without any, and not again for a second paragraph, a measure or a later
// layout.
TEST(Sa, ThaiBreaksAtTheWordListsBoundariesWithOneSegmenterPerContext) {
  std::vector<size_t> want = dictionary_breaks(kThai);
  ASSERT_GE(want.size(), 4u) << "the word list segments the sample";
  {
    Page p(std::string("<div id=a>") + kThai + "</div><div id=b>" + kThai2 + "</div><div id=c style='width:max-content'>" +
               kThai + "</div>",
        kSheet);
    GLAY_Context * c = make(p);
    EXPECT_EQ(glay_context_stats(c).sa_dictionaries, 0u); // lazily: nothing made before a paragraph needs it
    Laid l;
    lay(c, l);
    ASSERT_EQ(l.status, GLAY_OK);
    EXPECT_EQ(line_starts(glay_layout_result_fragment(l.result), p.el("#a")), want);
    EXPECT_EQ(line_starts(glay_layout_result_fragment(l.result), p.el("#b")), dictionary_breaks(kThai2));
    EXPECT_EQ(glay_context_stats(c).sa_dictionaries, 1u); // three paragraphs and a measure: one segmenter
    GMARK_Tree_Node * text = gmark_tree_node_first_child(p.el("#a"));
    ASSERT_EQ(gmark_tree_node_set_data(text, kThai2, std::strlen(kThai2)), GMARK_TREE_OK);
    p.sync();
    GLAY_Change ch{text, GLAY_CHANGE_TEXT};
    ASSERT_EQ(glay_context_changed(c, &ch, 1, nullptr), GLAY_OK);
    Laid again;
    lay(c, again);
    ASSERT_EQ(again.status, GLAY_OK);
    EXPECT_EQ(line_starts(glay_layout_result_fragment(again.result), p.el("#a")), dictionary_breaks(kThai2));
    EXPECT_EQ(glay_context_stats(c).sa_dictionaries, 1u);
    glay_context_destroy(c);
  }
  {
    Page p("<div id=a>XX XX</div>", kSheet);
    GLAY_Context * c = make(p);
    Laid l;
    lay(c, l);
    ASSERT_EQ(l.status, GLAY_OK);
    EXPECT_EQ(glay_context_stats(c).sa_dictionaries, 0u); // no SA text, no segmenter
    glay_context_destroy(c);
  }
}

// CSS Text 4, #word-break-property: under `manual` "lexical breaking must not be performed": SA characters are as class
// AL, so Thai breaks only where the author put a break (here U+200B after "ภาษาไทย", 21 bytes, the next line starting
// after its 3), and no segmenter is made for it.
TEST(Sa, ManualBreaksOnlyWhereTheAuthorDid) {
  Page p(std::string("<div id=a>") + kThai + "</div><div id=b>ภาษาไทย\xE2\x80\x8B" + kThai2 + "</div>",
      std::string(kSheet) + " div{word-break:manual}");
  GLAY_Context * c = make(p);
  Laid l;
  lay(c, l);
  ASSERT_EQ(l.status, GLAY_OK) << l.message;
  EXPECT_EQ(line_starts(glay_layout_result_fragment(l.result), p.el("#a")), std::vector<size_t>{});
  EXPECT_EQ(line_starts(glay_layout_result_fragment(l.result), p.el("#b")), std::vector<size_t>{24});
  EXPECT_EQ(glay_context_stats(c).sa_dictionaries, 0u);
  glay_context_destroy(c);
}

// word-break: keep-all keeps the breaks a dictionary finds (CSS Text 4, #word-break-property: "except where
// opportunities exist due to dictionary-based breaking"): Thai under it breaks where it does without it.
TEST(Sa, KeepAllKeepsTheDictionarysBreaks) {
  Page p(std::string("<div id=a>") + kThai + "</div>", std::string(kSheet) + " div{word-break:keep-all}");
  GLAY_Context * c = make(p);
  Laid l;
  lay(c, l);
  ASSERT_EQ(l.status, GLAY_OK);
  EXPECT_EQ(line_starts(glay_layout_result_fragment(l.result), p.el("#a")), dictionary_breaks(kThai));
  glay_context_destroy(c);
}

namespace {

struct Asked {
  int calls = 0;
  bool answer = false;
};

bool ask(void * user, const GUNI_BreakText *, size_t, size_t, size_t) {
  Asked * a = static_cast<Asked *>(user);
  a->calls++;
  return a->answer;
}

} // namespace

// The caller's callback stands in for the context's segmenter, with its own user data: one that answers false leaves
// the run unbroken (one line, overflowing), one that answers true breaks between every two characters it is asked
// about, and the context makes no segmenter of its own.
TEST(Sa, TheCallersBreakProviderStandsInForTheSegmenter) {
  Page p(std::string("<div id=a>") + kThai + "</div>", kSheet);
  for (bool answer : {false, true}) {
    Asked asked;
    asked.answer = answer;
    GLAY_Context * c = make(p, nullptr, &ask, &asked);
    Laid l;
    lay(c, l);
    ASSERT_EQ(l.status, GLAY_OK);
    std::vector<size_t> starts = line_starts(glay_layout_result_fragment(l.result), p.el("#a"));
    EXPECT_GT(asked.calls, 0) << answer;
    if (answer) {
      EXPECT_GT(starts.size(), dictionary_breaks(kThai).size());
    } else {
      EXPECT_TRUE(starts.empty());
    }
    EXPECT_EQ(glay_context_stats(c).sa_dictionaries, 0u);
    glay_context_destroy(c);
  }
}

namespace {

// An allocator that fails `fail_count` allocations from its `fail_at`th (counting from 0), and no other.
struct Budget {
  long count = 0;
  long fail_at = -1;
  long fail_count = 1;
  bool failed = false;
  bool take() {
    long n = count++;
    if (n >= fail_at && n < fail_at + fail_count) {
      failed = true;
      return false;
    }
    return true;
  }
};

void * b_malloc(void * ctx, size_t n) {
  return static_cast<Budget *>(ctx)->take() ? std::malloc(n ? n : 1) : nullptr;
}

void * b_calloc(void * ctx, size_t n, size_t s) {
  return static_cast<Budget *>(ctx)->take() ? std::calloc(n ? n : 1, s ? s : 1) : nullptr;
}

void * b_realloc(void * ctx, void * p, size_t n) {
  return static_cast<Budget *>(ctx)->take() ? std::realloc(p, n ? n : 1) : nullptr;
}

void b_free(void *, void * p) {
  std::free(p);
}

} // namespace

// Memory running out anywhere, the segmenter's own working memory included (unicode's answers "no break" then), fails
// the layout with GLAY_ERR_OOM; a layout that succeeds has every one of the word list's breaks. Every allocation of a
// layout is failed in turn, and then each run of 16 from it: one failure inside the segmenter costs only the answer
// for the position it was asked about (it recomputes at the next), which at the start of a word is no break anyway,
// so only a run of them takes breaks away. (This sweep found that layout-inline can return GLAYINLINE_ERR_OOM from
// glayinline_paragraph_create and glayinline_paragraph_layout_boxes without recording it in its error struct, which
// layout read as an internal error; layout now maps the call's own result.)
namespace {

// Lays the page out once for each allocation `k` where a run of `width` failures can start, until a layout no failure
// reached; every one is either the word list's breaks or GLAY_ERR_OOM. Returns how many failed.
long oom_sweep(const Page & p, const std::vector<size_t> & want, long width) {
  long ooms = 0;
  bool done = false;
  for (long k = 0; k < 100000 && !done; k++) {
    Budget budget;
    budget.fail_at = k;
    budget.fail_count = width;
    GLAY_Allocator a{&budget, b_malloc, b_calloc, b_realloc, b_free};
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.allocator = &a;
    GLAY_Context * c = nullptr;
    GLAY_Result r = glay_context_create(&o, &c, nullptr);
    if (r != GLAY_OK) {
      EXPECT_EQ(r, GLAY_ERR_OOM) << "allocation " << k << " of " << width;
      ooms++;
      continue;
    }
    Laid l;
    lay(c, l);
    if (l.status == GLAY_OK) {
      EXPECT_EQ(line_starts(glay_layout_result_fragment(l.result), p.el("#a")), want) << "allocation " << k << " of " << width;
      done = !budget.failed;
    } else {
      EXPECT_EQ(l.status, GLAY_ERR_OOM) << "allocation " << k << " of " << width << ": " << l.message;
      ooms++;
    }
    glay_context_destroy(c);
  }
  EXPECT_TRUE(done) << "a layout with no allocation failed was reached (" << width << ")";
  return ooms;
}

} // namespace

TEST(Sa, MemoryRunningOutIsAFailureNeverAMissingBreak) {
  Page p(std::string("<div id=a>") + kThai + "</div>", kSheet);
  std::vector<size_t> want = dictionary_breaks(kThai);
  EXPECT_GT(oom_sweep(p, want, 1), 0);
  EXPECT_GT(oom_sweep(p, want, 16), 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
