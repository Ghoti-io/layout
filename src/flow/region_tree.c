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
 * Where a flow goes on in other boxes of the same content (region_tree.h).
 *
 * An element with `continue: fragments` has its content in boxes more than once where the styles there differ between its fragment boxes
 * (GLAY_NamedFlow::trees). What the first of them hold is laid out up to a break, and the rest of the content in the others. The break is told in
 * a token of the first's boxes; here it is found in the second's, box by box from the root down: the same child of the same parent, after the
 * same children. In lines it is a place in their text, which has to be the same text.
 */

#include "region_tree.h"

#include "../core/box_internal.h"
#include "../core/box_table.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "inline_internal.h"

#include <string.h>

typedef struct TreeMove {
  const GLAY_Context * c;
  const GLAY_Box * root;
  GLAY_TokenLost why;
} TreeMove;

/* Whether two boxes were made of the same thing in the same way. */
static bool alike(const GLAY_Box * a, const GLAY_Box * b) {
  return a && b && glay_box_node(a) == glay_box_node(b) && glay_box_pseudo(a) == glay_box_pseudo(b) && glay_box_mode(a) == glay_box_mode(b) &&
      glay_box_anonymous(a) == glay_box_anonymous(b) && glay__box_out_of_flow(a) == glay__box_out_of_flow(b) && glay__box_floats(a) == glay__box_floats(b);
}

/* The box that is in `to` where `box` is in `from`, or NULL. */
static const GLAY_Box * same_place(const GLAY_Box * box, const GLAY_Box * from, const GLAY_Box * to) {
  /* From the outermost box down, which is not known before the way up: so the boxes on it are looked for once for each level. A token names
     every box a break is in, and then this is one level, or a few of inline boxes. */
  while (box != from) {
    const GLAY_Box * at = box;
    while (at && glay_box_parent(at) != from) {
      at = glay_box_parent(at);
    }
    if (!at) {
      return NULL;
    }
    const GLAY_Box * a = glay_box_first_child(from), * b = glay_box_first_child(to);
    while (a != at && alike(a, b)) {
      a = glay_box_next_sibling(a);
      b = glay_box_next_sibling(b);
    }
    if (a != at || !alike(a, b)) {
      return NULL;
    }
    from = at;
    to = b;
  }
  return to;
}

static bool property_same(const GLAY_Box * a, const GLAY_Box * b, GMARK_CSS_Property_Id id) {
  return glay__gen_values_equal(gmark_css_computed_root(glay__block_style_of(a), id), gmark_css_computed_root(glay__block_style_of(b), id));
}

/* Whether containers `a` and `b` have the same items, or tables the same cells in the same rows: a place in the one, which its token has by
   their numbers, is then one in the other. (No rule that `::nth-fragment()` is in sets the `order` of an item or the rows it is in.) */
static bool items_same(const GLAY_Box * a, const GLAY_Box * b) {
  const GLAY_Box * x = a, * y = b;
  while (x) {
    const GLAY_TableBoxPart part = glay__box_table(x)->part;
    const bool down = x == a || part == GLAY_TABLE_BOX_ROW_GROUP || part == GLAY_TABLE_BOX_HEADER_GROUP || part == GLAY_TABLE_BOX_FOOTER_GROUP ||
        part == GLAY_TABLE_BOX_ROW;
    const GLAY_Box * u, * v;
    if (x != a && (!alike(x, y) || part != glay__box_table(y)->part)) {
      return false;
    }
    u = down ? glay_box_first_child(x) : NULL;
    v = down ? glay_box_first_child(y) : NULL;
    if (!u != !v) {
      return false;
    }
    while (!u && x != a) {
      u = glay_box_next_sibling(x);
      v = glay_box_next_sibling(y);
      if (!u != !v) {
        return false;
      }
      x = glay_box_parent(x);
      y = glay_box_parent(y);
    }
    x = u;
    y = v;
  }
  return true;
}

/* Whether the lines of block containers `a` and `b` are of the same text, so that a place in the one's is a place in the other's. */
static bool lines_same(const GLAY_Context * c, const GLAY_Box * a, const GLAY_Box * b) {
  const GMARK_CSS_Property_Id of[] = {c->inl.p.white_space_collapse, c->inl.p.text_wrap_mode, c->inl.p.unicode_bidi, c->inl.t.text_transform};
  const GLAY_Box * x = a, * y = b;
  while (x) {
    const GMARK_CSS_Flow p = gmark_css_computed_flow(glay__block_style_of(x)), q = gmark_css_computed_flow(glay__block_style_of(y));
    size_t n, m;
    const char * s = glay_box_text(x, &n), * t = glay_box_text(y, &m);
    if ((x != a && !alike(x, y)) || p.direction != q.direction || !s != !t || (s && (n != m || memcmp(s, t, n) != 0))) {
      return false;
    }
    for (size_t i = 0; i < sizeof of / sizeof of[0]; i++) {
      if (!property_same(x, y, of[i])) {
        return false;
      }
    }
    const GLAY_Box * u = glay_box_first_child(x), * v = glay_box_first_child(y);
    if (!u != !v) {
      return false;
    }
    while (!u && x != a) {
      u = glay_box_next_sibling(x);
      v = glay_box_next_sibling(y);
      if (!u != !v) {
        return false;
      }
      x = glay_box_parent(x);
      y = glay_box_parent(y);
    }
    x = u;
    y = v;
  }
  return true;
}

static const GLAY_Box * token_move(void * user, const GLAY_BreakToken * token, const GLAY_Box * was, const GLAY_Box * now, void * data) {
  TreeMove * m = (TreeMove *)user;
  const GLAY_Box * box = glay_break_token_box(token), * to = was ? same_place(box, was, now) : m->root;
  size_t size = 0;
  LinesBreakData all;
  if (glay_break_token_held(token) || glay_break_token_positioned(token)) {
    m->why = GLAY_TOKEN_KEPT;
    return NULL;
  }
  if (!to || (glay_break_token_record(token) && !items_same(box, to))) {
    m->why = GLAY_TOKEN_OTHER;
    return NULL;
  }
  if (glay_break_token_data(token, &size) && size == sizeof all) {
    memcpy(&all, data, sizeof all);
    if ((all.lines.byte || all.lines.lines) && (all.lines.fit[0] || all.lines.fit[1] || !lines_same(m->c, box, to))) {
      m->why = GLAY_TOKEN_OTHER;
      return NULL;
    }
    if (all.lines.set_size >= 0) {
      all.lines.set_size = INT32_MAX; /* no size it can have: lines that were chosen together in another font are chosen anew */
      memcpy(data, &all, sizeof all);
    }
  }
  return to;
}

GLAY_Result glay__region_token_in(const GLAY_Context * c, const GLAY_BreakToken * token, const GLAY_Box * root, GLAY_BreakToken ** out, GLAY_TokenLost * why,
    GLAY_Error * error) {
  TreeMove m = {c, root, GLAY_TOKEN_FOUND};
  const GLAY_Result r = glay__break_token_move(token, token_move, &m, out, error);
  *why = m.why;
  return r;
}
