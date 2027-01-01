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
 * each shaping of it is the same glyphs. While a layout runs, the holders made are kept, found again by a hash of their text
 * and spans, up to a bound past which the oldest is let go; one asked for with the same
 * text, spans, inline boxes and options takes the paragraph of one of them, holds its holder, and keeps everything else
 * of its own but the spans, the strut and the boxes, which are alike. What is shared is not changed afterwards. Nothing is shared that could differ without the comparison seeing
 * it: inline objects, annotations and a paragraph measured in another's units are left alone, and a pointer that is not
 * followed must be the same pointer. They are all let go when the layout ends, so nothing outlives what it borrows.
 *
 * The lines of a paragraph laid from the top for a width and a direction alone, with nothing to ask on the way (no floats, no
 * fragmentainer's end, no initial letter), are shared the same way: a holder that would lay them again copies the other's
 * layout and holds that holder. A layout once taken is never freed or written over before its holder is: the holder that
 * gives it up to lay again keeps it.
 */

#include <string.h>

#include <ghoti.io/layout/macros.h>

#include "inline_internal.h"
#include "paragraph_internal.h"

/* The most holders kept, the latest over the oldest, and the chains they are found by. */
#define SHAPED 1024
/* The longest a chain grows: paragraphs of one text that differ in what the hash leaves out all fall on one, and each is
   compared with all of it. Its oldest leave the chain, though they are still kept, and are not found again. */
#define CHAIN 16

typedef struct GLAY_Shaped {
  struct Shape {
    Holder * h; /* held */
    GLAYINLINE_ParagraphOptions po;
    size_t spans;
    uint64_t hash;
    Holder * lines; /* held; the holder whose lines the next of this paragraph may take, NULL: none */
    uint16_t next; /* the next of its chain, its index + 1; 0: none */
  } * at;
  size_t count, cap;
  size_t oldest;          /* the one the next takes the place of, once there are SHAPED */
  uint16_t first[SHAPED]; /* each chain's first, its index + 1; 0: none */
} Shaped;

static uint64_t mix(uint64_t x, const void * bytes, size_t length) {
  const unsigned char * b = (const unsigned char *)bytes;
  for (size_t i = 0; i < length; i++) {
    x = (x ^ b[i]) * UINT64_C(0x100000001b3); /* FNV-1a */
  }
  return x;
}

/* What a paragraph is looked for by: its text, its spans' lengths and sizes. Paragraphs that differ in anything else are in
   one chain, and are told apart by the comparison. */
static uint64_t shape_hash(const Holder * h, size_t spans) {
  uint64_t x = mix(UINT64_C(0xcbf29ce484222325), h->text, h->text_length);
  for (size_t i = 0; i < spans; i++) {
    x = mix(x, &h->spans[i].length, sizeof h->spans[i].length);
    x = mix(x, &h->spans[i].style.size, sizeof h->spans[i].style.size);
  }
  return x;
}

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
  if (!s) {
    return false;
  }
  const uint64_t hash = shape_hash(h, spans);
  for (uint16_t i = s->first[hash % SHAPED]; i; i = s->at[i - 1].next) {
    struct Shape * at = &s->at[i - 1];
    Holder * o = at->h;
    if (at->hash != hash || at->spans != spans || o->text_length != h->text_length || memcmp(o->text, h->text, h->text_length) != 0 ||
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
      h->a->free_fn(h->a->ctx, h->spans);
      h->a->free_fn(h->a->ctx, h->boxes);
      h->spans = o->spans;
      h->strut = o->strut;
      h->boxes = o->boxes;
      h->paragraph = o->paragraph;
      h->shaped_at = i;
      return true;
    }
  }
  return false;
}

/* Take the entry at `i` out of its chain. */
static void unchain(Shaped * s, size_t i) {
  uint16_t * link = &s->first[s->at[i].hash % SHAPED];
  while (*link && *link != i + 1) {
    link = &s->at[*link - 1].next;
  }
  if (*link) {
    *link = s->at[i].next;
  }
}

bool glay__inline_shaped_keep(GLAY_InlineEnv * env, Holder * h, size_t spans, const GLAYINLINE_ParagraphOptions * po) {
  Shaped * s = env->shaped;
  if (!s) {
    s = env->shaped = (Shaped *)env->a->calloc_fn(env->a->ctx, 1, sizeof *s);
    if (!s) {
      return false;
    }
  }
  size_t i = s->count;
  if (i < SHAPED) {
    if (i == s->cap) {
      const size_t cap = s->cap ? s->cap * 2 : 16;
      struct Shape * at = (struct Shape *)env->a->realloc_fn(env->a->ctx, s->at, cap * sizeof *at);
      if (!at) {
        return false;
      }
      s->at = at;
      s->cap = cap;
    }
    s->count++;
  }
  else {
    i = s->oldest;
    s->oldest = (i + 1) % SHAPED;
    unchain(s, i);
    glay__inline_holder_release(s->at[i].h);
    glay__inline_holder_release(s->at[i].lines);
  }
  struct Shape * at = &s->at[i];
  gcu_atomic_size_fetch_add(&h->refs, 1);
  at->h = h;
  at->lines = NULL;
  h->shaped_at = i + 1;
  at->spans = spans;
  at->hash = shape_hash(h, spans);
  memcpy(&at->po, po, sizeof at->po);
  at->next = s->first[at->hash % SHAPED];
  s->first[at->hash % SHAPED] = (uint16_t)(i + 1);
  struct Shape * last = at;
  for (int k = 1; k < CHAIN && last->next; k++) {
    last = &s->at[last->next - 1];
  }
  last->next = 0;
  return true;
}

/* The entry of `h`'s paragraph, NULL where it has none or its place has been taken. */
static struct Shape * entry_of(const GLAY_InlineEnv * env, const Holder * h) {
  Shaped * s = env->shaped;
  if (!s || !h->shaped_at || h->shaped_at > s->count || s->at[h->shaped_at - 1].h != (h->lender ? h->lender : h)) {
    return NULL;
  }
  return &s->at[h->shaped_at - 1];
}

void glay__inline_lines_drop(Holder * h) {
  if (h->lines_of) {
    glay__inline_holder_release(h->lines_of);
    h->lines_of = NULL;
  }
  else if (h->lent) {
    h->lent->layout = h->layout;
    h->lent->next = h->old_lines;
    h->old_lines = h->lent;
    h->lent = NULL;
  }
  else if (h->laid_out) {
    glayinline_layout_free(&h->layout);
  }
  memset(&h->layout, 0, sizeof h->layout);
  memset(&h->laid_for, 0, sizeof h->laid_for);
  h->laid_out = false;
}

bool glay__inline_lines_take(GLAY_InlineEnv * env, Holder * h, double width, bool rtl) {
  const struct Shape * at = entry_of(env, h);
  Holder * o = at ? at->lines : NULL;
  if (!o || o == h || h->laid_out || !o->laid_out || !o->laid_for.known || o->laid_for.width != width || o->laid_for.rtl != rtl ||
      o->paragraph != h->paragraph) {
    return false;
  }
  if (!o->lent && !(o->lent = (OldLines *)o->a->calloc_fn(o->a->ctx, 1, sizeof *o->lent))) {
    return false; /* (with no memory to keep it by, it is laid again instead) */
  }
  gcu_atomic_size_fetch_add(&o->refs, 1);
  h->lines_of = o;
  h->layout = o->layout;
  h->laid_out = true;
  return true;
}

void glay__inline_lines_offer(GLAY_InlineEnv * env, Holder * h, double width, bool rtl) {
  h->laid_for.known = !h->layout.stopped_by_budget;
  h->laid_for.width = width;
  h->laid_for.rtl = rtl;
  struct Shape * at = entry_of(env, h);
  if (at && at->lines != h) {
    gcu_atomic_size_fetch_add(&h->refs, 1);
    glay__inline_holder_release(at->lines);
    at->lines = h;
  }
}

void glay__inline_shaped_clear(GLAY_InlineEnv * env) {
  Shaped * s = env->shaped;
  if (!s) {
    return;
  }
  for (size_t i = 0; i < s->count; i++) {
    glay__inline_holder_release(s->at[i].h);
    glay__inline_holder_release(s->at[i].lines);
  }
  env->a->free_fn(env->a->ctx, s->at);
  env->a->free_fn(env->a->ctx, s);
  env->shaped = NULL;
}
