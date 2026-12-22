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

/* The content language of elements, asked of the styled tree once for each (text_internal.h). */

#include "text_internal.h"

#include <string.h>

typedef struct GLAY_LangSlot {
  uint64_t pass; /* the layout it was asked in; any other: empty */
  GLAY_Node element;
  GLAY_Node from; /* the element it has its language from, until `known` */
  bool known;
  GLAY_Lang lang;
} GLAY_LangSlot;

static size_t slot_of(const GLAY_LangTable * t, const GLAY_LangSlot * slots, size_t cap, GLAY_Node element) {
  uint64_t h = (uint64_t)(uintptr_t)element * UINT64_C(0x9E3779B97F4A7C15);
  size_t j = (size_t)(h ^ (h >> 32)) & (cap - 1);
  while (slots[j].pass == t->pass && slots[j].element != element) {
    j = (j + 1) & (cap - 1);
  }
  return j;
}

static GLAY_LangSlot * find(GLAY_LangTable * t, GLAY_Node element) {
  GLAY_LangSlot * s = t->cap ? &t->slots[slot_of(t, t->slots, t->cap, element)] : NULL;
  return s && s->pass == t->pass ? s : NULL;
}

/* Keep what `element` was asked. Without the memory for it the layout fails (`failed`). */
static void keep(GLAY_LangTable * t, GLAY_Node element, GLAY_Node from) {
  GLAY_LangSlot * s;
  if ((t->count + 1) * 2 > t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 64;
    GLAY_LangSlot * grown = cap > t->cap ? (GLAY_LangSlot *)t->a->calloc_fn(t->a->ctx, cap, sizeof *grown) : NULL;
    if (!grown) {
      t->failed = true;
      return;
    }
    for (size_t i = 0; i < t->cap; i++) {
      if (t->slots[i].pass == t->pass) {
        grown[slot_of(t, grown, cap, t->slots[i].element)] = t->slots[i];
      }
    }
    t->a->free_fn(t->a->ctx, t->slots);
    t->slots = grown;
    t->cap = cap;
  }
  s = &t->slots[slot_of(t, t->slots, t->cap, element)];
  memset(s, 0, sizeof *s);
  s->pass = t->pass;
  s->element = element;
  s->from = from;
  t->count++;
}

void glay__lang_table_next(GLAY_LangTable * t) {
  t->pass++;
  t->count = 0;
  t->failed = false;
}

void glay__lang_table_free(GLAY_LangTable * t) {
  if (t->slots) {
    t->a->free_fn(t->a->ctx, t->slots);
  }
  t->slots = NULL;
  t->cap = t->count = 0;
}

GLAY_Lang glay__lang_of(GLAY_LangTable * t, const GLAY_StyledTree * tree, GLAY_Node element) {
  GLAY_Lang out = {NULL, 0};
  GLAY_Node n = element;
  if (!element || !tree || !glay_styled_tree_has(tree, GLAY_STYLED_CB_LANG)) {
    return out;
  }
  while (n) {
    const GLAY_LangSlot * s = find(t, n);
    GLAY_Node from = NULL;
    if (s && s->known) {
      out = s->lang;
      break;
    }
    if (s) {
      n = s->from;
      continue;
    }
    out.tag = tree->lang(tree->user, n, &out.length, &from);
    if (out.tag) {
      from = NULL;
    }
    if (!out.tag || !out.length) {
      out.tag = NULL;
      out.length = 0;
    }
    keep(t, n, from);
    n = from;
  }
  /* Every element on the way has it too. */
  for (n = element; n;) {
    GLAY_LangSlot * s = find(t, n);
    if (!s || s->known) {
      break;
    }
    s->known = true;
    s->lang = out;
    n = s->from;
  }
  return out;
}
