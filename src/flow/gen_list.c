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
 * The promise a caller makes about restyles (design.md §12), and the check of it.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>

#include <ghoti.io/markup/css/css_style.h>

#include "../core/box_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"

/* Whether element `n`, or one above it, is in `reported`, or `n` is no longer in the document: it has no style to compare,
   and its box goes with the edit that took it out. */
static bool excused(const GLAY_Context * c, const Seen * reported, GLAY_Node root, GLAY_Node n) {
  GLAY_Node top = n;
  for (; n; n = c->tree->parent(c->tree->user, n)) {
    if (glay__gen_seen_get(reported, n)) {
      return true;
    }
    top = n;
  }
  return top != root;
}

GLAY_Result glay__gen_restyles_check(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_Box * top = glay_box_tree_root(c->boxes);
  const GLAY_Node root = c->tree->root(c->tree->user);
  Seen reported = {0};
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < c->restyled_count; i++) {
    if (!glay__gen_seen_add(c->a, &reported, c->restyled[i], 1)) {
      r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory checking the reported restyles", NULL);
      break;
    }
  }
  for (const GLAY_Box * b = top; b && r == GLAY_OK; b = glay__gen_next_in(b, top)) {
    const GLAY_Node n = (GLAY_Node)glay_box_node(b);
    const GLAY_Pseudo pseudo = glay_box_pseudo(b);
    GMARK_CSS_Computed_Style * style = NULL;
    uint64_t version = 0;
    if (glay_box_anonymous(b) || !n || !glay_box_style_version(b) || c->tree->kind(c->tree->user, n) != GLAY_NODE_ELEMENT ||
        (pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_BEFORE && pseudo != GLAY_PSEUDO_AFTER)) {
      continue;
    }
    /* A text box shares the style of the box it is in, an element's generated text's among them. */
    if (glay_box_mode(b) == &c->inl.text_mode) {
      continue;
    }
    /* A `br` or a `wbr` may share the style of the box it is in, and so has no version of its own. */
    if (glay_box_mode(b) == &c->inl.break_mode && glay_box_style_version(b) == glay_box_style_version(glay_box_parent(b))) {
      continue;
    }
    if (excused(c, &reported, root, n)) {
      continue;
    }
    if ((r = glay__gen_style(c, n, pseudo, &style, &version, error)) != GLAY_OK) {
      break;
    }
    gmark_css_computed_free(style);
    if (version != glay_box_style_version(b)) {
      r = glay__gen_fail(error, GLAY_ERR_INVALID, "An element's style changed and it was not reported as restyled",
          "restyles_reported");
      if (error) {
        error->node = n;
      }
    }
  }
  glay__gen_seen_clear(c->a, &reported);
  return r;
}
