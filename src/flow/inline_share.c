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
 * Paragraphs that are alike are shaped once. A long document has the same paragraph many times (a row of dots, a label), and
 * each shaping of it is the same glyphs. While a layout runs, the holders last made are kept; one asked for with the same
 * text, spans, inline boxes and options takes the paragraph of one of them, holds its holder, and keeps everything else
 * of its own. What is shared is not changed afterwards. Nothing is shared that could differ without the comparison seeing
 * it: inline objects, annotations and a paragraph measured in another's units are left alone, and a pointer that is not
 * followed must be the same pointer. They are all let go when the layout ends, so nothing outlives what it borrows.
 */

#include <string.h>

#include <ghoti.io/layout/macros.h>

#include "inline_internal.h"
#include "paragraph_internal.h"

/* The holders kept, the latest over the oldest: a repeated paragraph repeats within a few of its neighbors. */
#define SHAPED 16

typedef struct GLAY_Shaped {
  struct Shape {
    Holder * h; /* held; NULL: none */
    GLAYINLINE_ParagraphOptions po;
    size_t spans;
  } at[SHAPED];
  size_t next;
} Shaped;

static bool same_list(const void * a, const void * b, size_t count, size_t each) {
  return a == b || (a && b && (!count || memcmp(a, b, count * each) == 0));
}

/* Whether two styles set text alike: what they point to compared by content, and every other member by its bytes (bytes
   that differ only in padding are taken to differ). */
static bool same_style(const GLAYINLINE_TextStyle * a, const GLAYINLINE_TextStyle * b) {
  GLAYINLINE_TextStyle x, y;
  memcpy(&x, a, sizeof x);
  memcpy(&y, b, sizeof y);
  if (x.inline_object || y.inline_object || x.face_count != y.face_count || x.feature_count != y.feature_count ||
      !same_list(x.faces, y.faces, x.face_count, sizeof *x.faces) || !same_list(x.features, y.features, x.feature_count, sizeof *x.features) ||
      !x.face_features != !y.face_features || !x.face_feature_counts != !y.face_feature_counts ||
      !x.hyphenate_character != !y.hyphenate_character || (x.hyphenate_character && strcmp(x.hyphenate_character, y.hyphenate_character) != 0)) {
    return false;
  }
  for (size_t i = 0; x.face_features && x.face_feature_counts && i < x.face_count; i++) {
    if (x.face_feature_counts[i] != y.face_feature_counts[i] ||
        !same_list(x.face_features[i], y.face_features[i], x.face_feature_counts[i], sizeof *x.face_features[i])) {
      return false;
    }
  }
  x.faces = y.faces = NULL;
  x.features = y.features = NULL;
  x.face_features = y.face_features = NULL;
  x.face_feature_counts = y.face_feature_counts = NULL;
  x.hyphenate_character = y.hyphenate_character = NULL;
  return memcmp(&x, &y, sizeof x) == 0;
}

static bool same_box(const GLAYINLINE_InlineBox * a, const GLAYINLINE_InlineBox * b) {
  GLAYINLINE_InlineBox x, y;
  if (!same_style(&a->style, &b->style)) {
    return false;
  }
  memcpy(&x, a, sizeof x);
  memcpy(&y, b, sizeof y);
  memset(&x.style, 0, sizeof x.style);
  memset(&y.style, 0, sizeof y.style);
  return memcmp(&x, &y, sizeof x) == 0;
}

static bool same_options(const GLAYINLINE_ParagraphOptions * a, const GLAYINLINE_ParagraphOptions * b) {
  GLAYINLINE_ParagraphOptions x, y;
  memcpy(&x, a, sizeof x);
  memcpy(&y, b, sizeof y);
  if (x.unit_of || y.unit_of || x.annotation_count || y.annotation_count || x.box_count != y.box_count || !x.strut_style != !y.strut_style ||
      (x.strut_style && !same_style(x.strut_style, y.strut_style))) {
    return false;
  }
  for (size_t i = 0; i < x.box_count; i++) {
    if (!same_box(&x.boxes[i], &y.boxes[i])) {
      return false;
    }
  }
  x.boxes = y.boxes = NULL;
  x.strut_style = y.strut_style = NULL;
  x.annotations = y.annotations = NULL;
  return memcmp(&x, &y, sizeof x) == 0;
}

bool glay__inline_shaped_take(GLAY_InlineEnv * env, Holder * h, size_t spans, const GLAYINLINE_ParagraphOptions * po) {
  Shaped * s = env->shaped;
  for (size_t i = 0; s && i < SHAPED; i++) {
    struct Shape * at = &s->at[i];
    Holder * o = at->h;
    if (!o || at->spans != spans || o->text_length != h->text_length || memcmp(o->text, h->text, h->text_length) != 0 ||
        !same_options(&at->po, po)) {
      continue;
    }
    size_t k = 0;
    while (k < spans && o->spans[k].length == h->spans[k].length && same_style(&o->spans[k].style, &h->spans[k].style)) {
      k++;
    }
    if (k == spans) {
      gcu_atomic_size_fetch_add(&o->refs, 1);
      h->lender = o;
      h->paragraph = o->paragraph;
      return true;
    }
  }
  return false;
}

bool glay__inline_shaped_keep(GLAY_InlineEnv * env, Holder * h, size_t spans, const GLAYINLINE_ParagraphOptions * po) {
  Shaped * s = env->shaped;
  if (!s) {
    s = env->shaped = (Shaped *)env->a->calloc_fn(env->a->ctx, 1, sizeof *s);
    if (!s) {
      return false;
    }
  }
  struct Shape * at = &s->at[s->next];
  s->next = (s->next + 1) % SHAPED;
  glay__inline_holder_release(at->h);
  gcu_atomic_size_fetch_add(&h->refs, 1);
  at->h = h;
  at->spans = spans;
  memcpy(&at->po, po, sizeof at->po);
  return true;
}

void glay__inline_shaped_clear(GLAY_InlineEnv * env) {
  Shaped * s = env->shaped;
  if (!s) {
    return;
  }
  for (size_t i = 0; i < SHAPED; i++) {
    glay__inline_holder_release(s->at[i].h);
  }
  env->a->free_fn(env->a->ctx, s);
  env->shaped = NULL;
}
