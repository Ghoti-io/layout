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

#include <cstdlib>
#include <strings.h>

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
