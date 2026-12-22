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

// The test fonts (test_helpers.h).

#include "test_helpers.h"

#include <cstdio>
#include <cstdlib>
#include <strings.h>

namespace {

uint64_t g_blocks;

} // namespace

// What -fsanitize-coverage=trace-pc calls at every basic block of the code compiled with it.
extern "C" void __sanitizer_cov_trace_pc() {
  g_blocks++;
}

Work glay_test_work(const Context & cx, const GLAY_Environment & env, bool paint) {
  Work w;
  GLAY_LayoutResult * res = nullptr;
  GLAY_PaintList * list = nullptr;
  GLAY_Error e{};
  const GLAY_ContextStats before = glay_context_stats(cx.c);
  const uint64_t blocks = g_blocks;
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << (e.field ? e.field : "");
  if (paint && res) {
    EXPECT_EQ(glay_context_paint_list(cx.c, res, &list, &e), GLAY_OK) << (e.message ? e.message : "");
  }
  w.blocks = g_blocks - blocks;
  w.layouts = glay_context_stats(cx.c).layouts - before.layouts;
  w.measures = glay_context_stats(cx.c).measures - before.measures;
  glay_paint_list_destroy(list);
  glay_layout_result_unref(res);
  EXPECT_GT(w.layouts, 0u);
  return w;
}

void glay_test_expect_linear(const Work & small, const Work & large, unsigned times, const std::string & what, double most) {
  EXPECT_LE(large.layouts, times * small.layouts) << what;
  EXPECT_LE(large.measures, times * small.measures) << what;
  EXPECT_LE(static_cast<double>(large.blocks), (most > 0 ? most : 1.05 * times) * static_cast<double>(small.blocks)) << what;
  // `make check-work` asks for the count, so there it may not be missing.
  if (std::getenv("GLAY_TEST_WORK")) {
    EXPECT_GT(small.blocks, 0u) << what << ": the library does not count its blocks";
    std::printf("work: %s: %llu blocks, then %llu: %.3f times\n", what.c_str(), static_cast<unsigned long long>(small.blocks),
        static_cast<unsigned long long>(large.blocks), static_cast<double>(large.blocks) / static_cast<double>(small.blocks));
  }
}

namespace {

struct Ahem {
  GFNT_Blob * blob = nullptr;
  GFNT_Face * face = nullptr;
  bool tried = false;
  ~Ahem() {
    gfnt_face_free(face);
    gfnt_blob_destroy(blob);
  }
};

Ahem g_ahem;

GLAY_Result match(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error *) {
  static const GFNT_Face * faces[1];
  bool any = user != nullptr;
  faces[0] = glay_test_ahem();
  out->faces = faces;
  out->variations = nullptr;
  out->count = 0;
  if (!faces[0]) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < query->family_count; i++) {
    if (any || strcasecmp(query->families[i], "Ahem") == 0) {
      out->count = 1;
    }
  }
  return GLAY_OK;
}

} // namespace

const GFNT_Face * glay_test_ahem() {
  if (!g_ahem.tried) {
    const char * path = std::getenv("GLAY_AHEM");
    g_ahem.tried = true;
    if (!path || !*path) {
      path = "third_party/fonts/Ahem.ttf";
    }
    if (gfnt_blob_create_file(path, nullptr, nullptr, &g_ahem.blob, nullptr) != GFNT_OK ||
        gfnt_face_load(g_ahem.blob, 0, nullptr, nullptr, &g_ahem.face, nullptr) != GFNT_OK) {
      ADD_FAILURE() << "The test font " << path << " cannot be loaded: run tools/fonts/fetch.sh";
      g_ahem.face = nullptr;
    }
    else if (gfnt_blob_size(g_ahem.blob) != 21768) {
      ADD_FAILURE() << "The test font " << path << " is not the pinned Ahem: run tools/fonts/fetch.sh";
    }
  }
  return g_ahem.face;
}

const GLAY_Fonts * glay_test_fonts(bool any_family) {
  static int any_tag;
  static GLAY_Fonts tables[2];
  GLAY_Fonts * t = &tables[any_family ? 1 : 0];
  t->size = sizeof *t;
  t->match = &match;
  t->user = any_family ? &any_tag : nullptr;
  return t;
}
