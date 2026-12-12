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

// What threads may share and what they may not (context.h, fragment.h): a context and its document belong to one
// thread, layouts on different threads are independent, and a sealed result is read, referenced and released from any
// thread. These run under every gate; `make test-tsan` is what sees a race.

#include "test_helpers.h"

#include <ghoti.io/cutil/thread.h>

#include <vector>

namespace {

// The faces every thread sets text in, loaded before the threads start: a face is only read by a layout.
const GFNT_Face * g_faces[1];

GLAY_Result match_shared(void *, const GFNT_FontQuery *, GLAY_FontMatch * out, GLAY_Error *) {
  out->faces = g_faces;
  out->variations = nullptr;
  out->count = 1;
  return GLAY_OK;
}

GLAY_Fonts shared_fonts() {
  GLAY_Fonts f{};
  f.size = sizeof f;
  f.match = &match_shared;
  return f;
}

// Text in several shapes of box, ruby, a list, an initial letter, a transform, and Thai, which makes the context's
// own segmenter.
const char * const kBody =
    "<p>one two three four five six seven eight nine ten</p>"
    "<p><span style='border:1px solid;padding:2px'>in <ruby>base<rt>over</rt></ruby> line</span></p>"
    "<ol><li>first</li><li>second</li></ol>"
    "<p style='initial-letter:2'>Letter and more words than one line holds here</p>"
    "<div style='transform:rotate(10deg);width:100px'>turned</div>"
    "<p lang=th style='width:100px'>\xe0\xb8\xa0\xe0\xb8\xb2\xe0\xb8\xa9\xe0\xb8\xb2\xe0\xb9\x84\xe0\xb8\x97\xe0\xb8"
    "\xa2\xe0\xb8\xa0\xe0\xb8\xb2\xe0\xb8\xa9\xe0\xb8\xb2\xe0\xb9\x84\xe0\xb8\x97\xe0\xb8\xa2</p>";
const char * const kSheet = "body{font:20px/1 Ahem;width:300px}";

// Every fragment's size and its children's offsets, in order.
void boxes(const GLAY_Fragment * f, std::vector<int32_t> & out) {
  GLAY_LogicalSize size = glay_fragment_size(f);
  out.push_back(glay_unit_to_raw(size.inline_size));
  out.push_back(glay_unit_to_raw(size.block_size));
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
    out.push_back(glay_unit_to_raw(at.inline_offset));
    out.push_back(glay_unit_to_raw(at.block_offset));
    boxes(glay_fragment_child(f, i), out);
  }
}

// `cx`'s page laid out at `width`.
GLAY_LayoutResult * lay(Context & cx, double width, std::vector<int32_t> & out) {
  GLAY_Environment env = viewport(width);
  GLAY_LayoutResult * result = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
  if (result) {
    boxes(glay_layout_result_fragment(result), out);
  }
  return result;
}

struct Job {
  const GLAY_Fonts * fonts;
  double width;
  std::vector<int32_t> out;
};

GCU_THREAD_FUNC_RETURN_T GCU_THREAD_FUNC_CALLING_CONVENTION lay_on_thread(GCU_THREAD_FUNC_ARG_T arg) {
  Job * job = static_cast<Job *>(arg);
  for (int round = 0; round < 3; round++) {
    Page p(kBody, kSheet);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, job->fonts);
    std::vector<int32_t> out;
    glay_layout_result_unref(lay(cx, job->width, out));
    job->out = out;
  }
  return 0;
}

struct Reader {
  GLAY_LayoutResult * result; // the thread's own reference
  std::vector<int32_t> out;
};

GCU_THREAD_FUNC_RETURN_T GCU_THREAD_FUNC_CALLING_CONVENTION read_on_thread(GCU_THREAD_FUNC_ARG_T arg) {
  Reader * r = static_cast<Reader *>(arg);
  for (int round = 0; round < 100; round++) {
    GLAY_LayoutResult * again = glay_layout_result_ref(r->result);
    r->out.clear();
    boxes(glay_layout_result_fragment(again), r->out);
    glay_layout_result_unref(again);
  }
  glay_layout_result_unref(r->result);
  return 0;
}

struct Threads : testing::Test {
  GLAY_Fonts fonts = shared_fonts();
  void SetUp() override {
    g_faces[0] = glay_test_ahem();
    ASSERT_NE(g_faces[0], nullptr);
    ASSERT_NE(registry(), nullptr);
  }
};

TEST_F(Threads, LayoutsOfSeparateDocumentsOnSeveralThreadsAreThoseOfOne) {
  Job alone[4], together[4];
  GCU_Thread threads[4];
  for (int i = 0; i < 4; i++) {
    together[i] = Job{&fonts, 800.0 + i, {}};
  }
  for (int i = 0; i < 4; i++) {
    ASSERT_EQ(gcu_thread_create(&threads[i], &lay_on_thread, &together[i]), 0);
  }
  for (int i = 0; i < 4; i++) {
    ASSERT_EQ(gcu_thread_join(threads[i]), 0);
  }
  // The same pages one at a time, afterwards, so that whatever is made on first use is made by the threads above.
  for (int i = 0; i < 4; i++) {
    alone[i] = Job{&fonts, 800.0 + i, {}};
    lay_on_thread(&alone[i]);
    ASSERT_GT(alone[i].out.size(), 20u);
    EXPECT_EQ(together[i].out, alone[i].out) << i;
  }
}

TEST_F(Threads, AResultIsReadAndReleasedOnSeveralThreadsAtOnce) {
  Reader readers[4];
  GCU_Thread threads[4];
  std::vector<int32_t> expected;
  {
    Page p(kBody, kSheet);
    Context cx(p, true, GLAY_DOCUMENT_NO_QUIRKS, &fonts);
    GLAY_LayoutResult * result = lay(cx, 800, expected);
    ASSERT_NE(result, nullptr);
    for (int i = 0; i < 4; i++) {
      readers[i].result = glay_layout_result_ref(result);
      ASSERT_EQ(gcu_thread_create(&threads[i], &read_on_thread, &readers[i]), 0);
    }
    // The creator's reference goes while the threads read, and the context and the document with it.
    glay_layout_result_unref(result);
  }
  for (int i = 0; i < 4; i++) {
    ASSERT_EQ(gcu_thread_join(threads[i]), 0);
    EXPECT_EQ(readers[i].out, expected) << i;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
