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

// Which unbuilt properties a style uses (refusal.h, design.md §9).

#include "../core/error_internal.h"
#include "refusal_internal.h"
#include <ghoti.io/layout/markup_tree.h>
#include <ghoti.io/layout/refusal.h>

#include <stdint.h>
#include <string.h>

typedef struct Asked {
  const GLAY_PropertyEntry * entry;
  GMARK_CSS_Property_Id id;
} Asked;

struct GLAY_RefusalCheck {
  const GLAY_Allocator * allocator;
  GMARK_CSS_Property_Id content; // whether a ::before or ::after is generated
  size_t count;
  Asked asked[]; // in the ledger's order
};

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

// Whether the ledger has layout refuse a non-initial value of the entry.
static bool refusable(const GLAY_PropertyEntry * e) {
  return (e->role == GLAY_PROPERTY_LAYOUT || e->role == GLAY_PROPERTY_INLINE) && !e->alias_of && !e->implemented;
}

GLAY_Result glay_refusal_check_create(const GMARK_CSS_Registry * registry, const GLAY_Allocator * allocator,
    GLAY_RefusalCheck ** out, GLAY_Error * error) {
  return glay__refusal_check_create(glay_property_ledger_at(0), glay_property_ledger_count(), registry, allocator, out, error);
}

GLAY_Result glay__refusal_check_create(const GLAY_PropertyEntry * entries, size_t total, const GMARK_CSS_Registry * registry,
    const GLAY_Allocator * allocator, GLAY_RefusalCheck ** out, GLAY_Error * error) {
  if (!out) {
    return fail(error, GLAY_ERR_INVALID, "No place for the check", "out");
  }
  *out = NULL;
  if (!registry) {
    return fail(error, GLAY_ERR_INVALID, "No registry", "registry");
  }
  const GLAY_Allocator * al = allocator ? allocator : glay_allocator_default();
  size_t count = 0;
  for (size_t i = 0; i < total; i++) {
    if (refusable(&entries[i])) {
      count++;
    }
  }
  GLAY_RefusalCheck * check = (GLAY_RefusalCheck *)al->calloc_fn(al->ctx, 1, sizeof *check + count * sizeof(Asked));
  if (!check) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making the refusal check", NULL);
  }
  check->allocator = al;
  check->content = gmark_css_registry_find_property(registry, "content", 7);
  for (size_t i = 0; i < total; i++) {
    const GLAY_PropertyEntry * e = &entries[i];
    if (!refusable(e)) {
      continue;
    }
    // Every registry holds markup's generated layer, which is the pin the ledger was made from (test_ledger.cpp checks
    // the two are the same list), so the name is found; a registry that somehow lacked it would give id 0, which markup
    // refuses when the property is asked, naming it.
    check->asked[check->count].entry = e;
    check->asked[check->count].id = gmark_css_registry_find_property(registry, e->name, strlen(e->name));
    check->count++;
  }
  *out = check;
  return GLAY_OK;
}

void glay_refusal_check_destroy(GLAY_RefusalCheck * check) {
  if (check) {
    check->allocator->free_fn(check->allocator->ctx, check);
  }
}

size_t glay_refusal_check_count(const GLAY_RefusalCheck * check) {
  return check ? check->count : 0;
}

// Ask every property, stopping when `fn` says so. *stopped is set when it did.
static GLAY_Result ask(const GLAY_RefusalCheck * check, const GMARK_CSS_Computed_Style * style,
    GLAY_RefusalFn fn, void * user, size_t * refused, bool * stopped,
    GLAY_Error * error) {
  *stopped = false;
  for (size_t i = 0; i < check->count; i++) {
    bool initial = false;
    GMARK_CSS_Status status = gmark_css_computed_is_initial_status(style, check->asked[i].id, &initial);
    if (status != GMARK_CSS_OK) {
      GLAY_Result r = glay_result_from_markup_status(status);
      const char * message = "markup could not say whether a property's value is its initial value";
      if (status == GMARK_CSS_E_UNSUPPORTED) {
        // markup computes a value for every longhand of its pin, so this is markup's fault, never the style's; it is
        // not the "uses an unimplemented property" that GLAY_ERR_UNSUPPORTED means here, and is not guessed at.
        r = GLAY_ERR_INTERNAL;
        message = "markup has no value for a property layout must check";
      } else if (r == GLAY_ERR_OOM) {
        message = "Out of memory in markup comparing a value with its initial value";
      } else if (r == GLAY_ERR_INVALID) {
        message = "markup refused a property layout must check (is the style from the check's registry?)";
      }
      return fail(error, r == GLAY_OK ? GLAY_ERR_INTERNAL : r, message, check->asked[i].entry->name);
    }
    if (initial) {
      continue;
    }
    (*refused)++;
    if (fn && !fn(user, check->asked[i].entry)) {
      *stopped = true;
      return GLAY_OK;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay_refusal_check_style(const GLAY_RefusalCheck * check, const GMARK_CSS_Computed_Style * style,
    GLAY_RefusalFn fn, void * user, size_t * refused, GLAY_Error * error) {
  if (!check) {
    return fail(error, GLAY_ERR_INVALID, "No refusal check", "check");
  }
  if (!style) {
    return fail(error, GLAY_ERR_INVALID, "No style", "style");
  }
  size_t n = 0;
  bool stopped = false;
  GLAY_Result r = ask(check, style, fn, user, &n, &stopped, error);
  if (r == GLAY_OK && refused) {
    *refused = n;
  }
  return r;
}

static bool first(void * user, const GLAY_PropertyEntry * property) {
  *(const GLAY_PropertyEntry **)user = property;
  return false;
}

GLAY_Result glay_refusal_check_strict(const GLAY_RefusalCheck * check, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  const GLAY_PropertyEntry * property = NULL;
  GLAY_Result r = glay_refusal_check_style(check, style, first, &property, NULL, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (property) {
    return fail(error, GLAY_ERR_UNSUPPORTED,
        "The style gives a property layout does not implement a value other than its initial one", property->name);
  }
  return GLAY_OK;
}

// The tree walk's per-style relay: the node and pseudo-element the refusal is of, and the caller's callback.
typedef struct Relay {
  GLAY_TreeRefusalFn fn;
  void * user;
  GLAY_Node element;
  GLAY_Pseudo pseudo;
} Relay;

static bool relay(void * user, const GLAY_PropertyEntry * property) {
  Relay * r = (Relay *)user;
  return r->fn(r->user, r->element, r->pseudo, property);
}

// The pseudo-elements the walk asks: the element's own style, ::backdrop for an element of the top layer, and
// ::before and ::after when their `content` makes them; for the root also ::first-letter and ::first-line, since the
// root is a block container with its display still initial (blockified). The others are made by box generation
// (refusal.h says why that is enough here).
static const GLAY_Pseudo walked[] = {GLAY_PSEUDO_NONE, GLAY_PSEUDO_BACKDROP, GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER,
    GLAY_PSEUDO_FIRST_LETTER, GLAY_PSEUDO_FIRST_LINE};
#define WALKED_ELEMENT 4 // how many of `walked` an element that is not the root has asked
#define WALKED_ROOT 6

static bool in_top_layer(const GLAY_StyledTree * tree, GLAY_Node element) {
  GLAY_Node at;
  if (!glay_styled_tree_has(tree, GLAY_STYLED_CB_TOP_LAYER)) {
    return false;
  }
  for (size_t i = 0; (at = tree->top_layer(tree->user, i)) != NULL; i++) {
    if (at == element) {
      return true;
    }
  }
  return false;
}

// Ask one element's style and its pseudo-elements'. *stopped is set when the callback stopped the walk.
static GLAY_Result ask_element(const GLAY_RefusalCheck * check, const GLAY_StyledTree * tree, GLAY_Node element,
    bool is_root, GLAY_TreeRefusalFn fn, void * user, size_t * refused, bool * stopped, GLAY_Error * error) {
  size_t asked = is_root ? WALKED_ROOT : WALKED_ELEMENT;
  for (size_t k = 0; k < asked; k++) {
    GLAY_Pseudo p = walked[k];
    GMARK_CSS_Computed_Style * style = NULL;
    uint64_t version = 0;
    if (p == GLAY_PSEUDO_BACKDROP && !in_top_layer(tree, element)) {
      continue;
    }
    GLAY_Result r = tree->style(tree->user, element, p, &style, &version, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (!style) {
      if (p == GLAY_PSEUDO_NONE) {
        return fail(error, GLAY_ERR_INTERNAL, "The styled tree gave an element no style of its own", "style");
      }
      continue;
    }
    if (p == GLAY_PSEUDO_BEFORE || p == GLAY_PSEUDO_AFTER) {
      // CSS Generated Content 3, `content: none`: such a ::before or ::after is not generated. markup's initial
      // `content` there is none (what `normal` computes to on them).
      bool none = false;
      GMARK_CSS_Status status = gmark_css_computed_is_initial_status(style, check->content, &none);
      if (status != GMARK_CSS_OK) {
        gmark_css_computed_free(style);
        GLAY_Result failed = glay_result_from_markup_status(status);
        return fail(error, failed == GLAY_OK ? GLAY_ERR_INTERNAL : failed,
            "markup could not say whether a ::before or ::after has content", "content");
      }
      if (none) {
        gmark_css_computed_free(style);
        continue;
      }
    }
    Relay ctx = {fn, user, element, p};
    r = ask(check, style, fn ? relay : NULL, &ctx, refused, stopped, error);
    gmark_css_computed_free(style);
    if (r != GLAY_OK || *stopped) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay_refusal_check_tree(const GLAY_RefusalCheck * check, const GLAY_StyledTree * tree,
    GLAY_TreeRefusalFn fn, void * user, size_t * refused, GLAY_Error * error) {
  if (!check) {
    return fail(error, GLAY_ERR_INVALID, "No refusal check", "check");
  }
  GLAY_Result r = glay_styled_tree_check(tree, error);
  if (r != GLAY_OK) {
    return r;
  }
  size_t n = 0;
  bool stopped = false;
  GLAY_Node root = tree->root(tree->user);
  GLAY_Node node = root;
  // Tree order without a stack: down to the first child, else across to the next sibling, else up until a sibling.
  while (node) {
    GLAY_NodeKind kind = tree->kind(tree->user, node);
    if (kind == GLAY_NODE_ELEMENT) {
      r = ask_element(check, tree, node, node == root, fn, user, &n, &stopped, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (stopped) {
        break;
      }
      GLAY_Node child = tree->first_child(tree->user, node);
      if (child) {
        node = child;
        continue;
      }
    } else if (kind != GLAY_NODE_TEXT) {
      return fail(error, GLAY_ERR_INVALID, "The styled tree gave a node a kind that is not one", "kind");
    }
    while (node && node != root && !tree->next_sibling(tree->user, node)) {
      node = tree->parent(tree->user, node);
    }
    node = node && node != root ? tree->next_sibling(tree->user, node) : NULL;
  }
  if (refused) {
    *refused = n;
  }
  return GLAY_OK;
}
