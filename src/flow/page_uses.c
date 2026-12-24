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
 * string() in the content of the document (CSS Generated Content for Paged Media 3, 1.1.2; design.md section 18). What a named string is depends
 * on the page, and the page a pseudo-element is on depends on the text in it. So each use has an answer, the empty string at first: the walk that
 * makes the boxes uses the one there is; when the page that the pseudo-element begins on is laid out the answer is found again; and where it
 * is another, the pages are to be laid out again with it (glay_context_pages_settled()). A document can be written that never settles: a use that
 * has changed so many times shows what it showed last, and the pages stay unsettled.
 */

#include "../core/box_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"
#include "page_internal.h"

#include <string.h>

/* How often the answer of one use may change before it is kept: more than one after another is needed where strings are made of others. */
#define CHANGES_MOST 8

typedef struct Use {
  struct Use * next; /* in its slot of the table */
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  GLAY_PageWhich which;
  bool met; /* it is in the boxes there are, */
  GLAY_PagePlace place; /* here */
  int changes;
  char * text;
  size_t length;
  size_t name_length;
  char name[];
} Use;

struct GLAY_PageUses {
  size_t count, slots;
  Use ** at;
  GLAY_Unit size[2]; /* of the page that the last page 1 was asked for: of another, each answer may change so often again */
  bool changed;      /* one did, since page 1 */
};

static size_t slot_of(size_t slots, GLAY_Node node, GLAY_Pseudo pseudo, GLAY_PageWhich which, const char * name, size_t length) {
  uint64_t h = ((uintptr_t)node >> 4) * 0x9E3779B97F4A7C15u + ((uint64_t)pseudo << 6) + (uint64_t)which;
  for (size_t i = 0; i < length; i++) {
    h = (h ^ (uint8_t)name[i]) * 1099511628211u;
  }
  return (size_t)(h >> 20) & (slots - 1);
}

void glay__page_uses_free(GLAY_Context * c) {
  for (size_t i = 0; c->uses && i < c->uses->slots; i++) {
    for (Use * u = c->uses->at[i], * next; u; u = next) {
      next = u->next;
      c->a->free_fn(c->a->ctx, u->text);
      c->a->free_fn(c->a->ctx, u);
    }
  }
  if (c->uses) {
    c->a->free_fn(c->a->ctx, c->uses->at);
  }
  c->a->free_fn(c->a->ctx, c->uses);
  c->uses = NULL;
}

void glay__page_uses_begin(GLAY_Context * c) {
  for (size_t i = 0; c->uses && i < c->uses->slots; i++) {
    for (Use * u = c->uses->at[i]; u; u = u->next) {
      u->met = false;
    }
  }
}

void glay__page_uses_pages(GLAY_Context * c) {
  GLAY_PageUses * all = c->uses;
  if (!all) {
    return;
  }
  if (!all->changed || glay_unit_cmp(all->size[0], c->paging->in->width) != 0 || glay_unit_cmp(all->size[1], c->paging->in->height) != 0) {
    for (size_t i = 0; i < all->slots; i++) {
      for (Use * u = all->at[i]; u; u = u->next) {
        u->changes = 0;
      }
    }
  }
  all->size[0] = c->paging->in->width;
  all->size[1] = c->paging->in->height;
  all->changed = false;
}

void glay__page_uses_restyled(GLAY_Context * c) {
  if (c->uses) {
    c->uses->changed = false; /* the count of changes begins again */
  }
}

static GLAY_Result oom(GLAY_Error * error) {
  return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the named strings that the document shows", NULL);
}

/* Room for one more. */
static GLAY_Result grow(GLAY_Context * c, GLAY_Error * error) {
  GLAY_PageUses * all = c->uses;
  size_t slots;
  Use ** at;
  if (!all && !(all = c->uses = (GLAY_PageUses *)c->a->calloc_fn(c->a->ctx, 1, sizeof *all))) {
    return oom(error);
  }
  if (all->count < all->slots) {
    return GLAY_OK;
  }
  slots = all->slots ? 2 * all->slots : 16;
  if (!(at = (Use **)c->a->calloc_fn(c->a->ctx, slots, sizeof *at))) {
    return oom(error);
  }
  for (size_t i = 0; i < all->slots; i++) {
    for (Use * u = all->at[i], * next; u; u = next) {
      const size_t to = slot_of(slots, u->node, u->pseudo, u->which, u->name, u->name_length);
      next = u->next;
      u->next = at[to];
      at[to] = u;
    }
  }
  c->a->free_fn(c->a->ctx, all->at);
  all->at = at;
  all->slots = slots;
  return GLAY_OK;
}

GLAY_Result glay__page_use(void * user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error) {
  const GLAY_PageUse * in = (const GLAY_PageUse *)user;
  GLAY_Context * c = in->c;
  const GMARK_CSS_Value * name;
  GLAY_PageWhich which;
  Use * u;
  size_t slot;
  GLAY_Result r;
  if (c->strings_in && c->running_note == GLAY_NOTE_NONE) {
    return glay__page_string(c->strings_in, function, text, length, error); /* in a running element, whose page is known */
  }
  c->running = true;
  if (!c->paging || !(name = glay__page_string_name(function, &which))) {
    return GLAY_OK; /* no page, and so no value: "If there is no value ... the empty string" */
  }
  if ((r = grow(c, error)) != GLAY_OK) {
    return r;
  }
  slot = slot_of(c->uses->slots, in->node, in->pseudo, which, name->text.data, name->text.length);
  for (u = c->uses->at[slot]; u; u = u->next) {
    if (u->node == in->node && u->pseudo == in->pseudo && u->which == which && u->name_length == name->text.length &&
        (!u->name_length || memcmp(u->name, name->text.data, u->name_length) == 0)) {
      break;
    }
  }
  if (!u) {
    if (!(u = (Use *)c->a->calloc_fn(c->a->ctx, 1, sizeof *u + name->text.length))) {
      return oom(error);
    }
    u->node = in->node;
    u->pseudo = in->pseudo;
    u->which = which;
    u->name_length = name->text.length;
    if (u->name_length) {
      memcpy(u->name, name->text.data, u->name_length);
    }
    u->next = c->uses->at[slot];
    c->uses->at[slot] = u;
    c->uses->count++;
  }
  if (!c->running_node) { /* (a footnote's is where the walk of the document met it) */
    u->met = true;
    u->place = in->place;
  }
  *text = u->text ? u->text : "";
  *length = u->length;
  return GLAY_OK;
}

size_t glay__page_uses_slots(const GLAY_Context * c) {
  return c->uses ? c->uses->slots : 0;
}

void glay__page_uses_places(GLAY_Context * c, size_t slot, void (*fn)(void * user, GLAY_PagePlace * place), void * user) {
  for (Use * u = c->uses->at[slot]; u; u = u->next) {
    if (u->met) {
      fn(user, &u->place);
    }
  }
}

GLAY_Result glay__page_uses_find(GLAY_Context * c, const GLAY_PageCounters * now, GLAY_Error * error) {
  const uint32_t number = c->paging->in->number;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; c->uses && i < c->uses->slots; i++) {
    for (Use * u = c->uses->at[i]; u; u = u->next) {
      GLAY_PageText * texts = NULL;
      const GLAY_PageStrings in = {c, now, &texts};
      const char * text = "";
      size_t length = 0;
      if (!u->met || u->place.page != number) {
        continue;
      }
      if ((r = glay__page_string_of(&in, u->name, u->name_length, u->which, &text, &length, error)) == GLAY_OK && length > c->limits.max_text_bytes) {
        r = glay__gen_fail(error, GLAY_ERR_LIMIT, "The text of a named string is longer than the limit allows", "max_text_bytes"); /* (one may show another twice) */
      }
      if (r == GLAY_OK && (length != u->length || (length && memcmp(text, u->text, length) != 0))) {
        c->refs_off = true;
        c->uses->changed = true;
        if (u->changes < CHANGES_MOST) {
          char * own = (char *)c->a->malloc_fn(c->a->ctx, length + 1);
          if (own) {
            if (length) {
              memcpy(own, text, length);
            }
            own[length] = '\0';
            c->a->free_fn(c->a->ctx, u->text);
            u->text = own;
            u->length = length;
            u->changes++;
            c->refs_told = true;
          }
          r = own ? GLAY_OK : oom(error);
        }
      }
      glay__page_texts_free(c->a, texts);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}
