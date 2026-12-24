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
 * same children or, of an element's box, whatever is before it. In lines it is a place in their text: the same byte of the same text node.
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

/* Whether two boxes were made of the same thing. */
static bool same_thing(const GLAY_Box * a, const GLAY_Box * b) {
  return a && b && glay_box_node(a) == glay_box_node(b) && glay_box_pseudo(a) == glay_box_pseudo(b) &&
      glay_box_anonymous(a) == glay_box_anonymous(b);
}

/* And in the same way. */
static bool alike(const GLAY_Box * a, const GLAY_Box * b) {
  return same_thing(a, b) && glay_box_mode(a) == glay_box_mode(b) && glay__box_out_of_flow(a) == glay__box_out_of_flow(b) && glay__box_floats(a) == glay__box_floats(b);
}

/* `k` or the first after it that is in flow. */
static const GLAY_Box * in_flow(const GLAY_Box * k) {
  while (k && glay__box_out_of_flow(k)) {
    k = glay_box_next_sibling(k);
  }
  return k;
}

/* The child of `to` that is what `at`, a child of `from`, is there, or NULL. What is before it is over, whatever that is now: it may float in
   one of them alone, or be white space that only one has a box for. */
static const GLAY_Box * same_child(const GLAY_Box * at, const GLAY_Box * from, const GLAY_Box * to) {
  const GLAY_Box * a, * b = glay_box_first_child(to);
  if (!glay_box_anonymous(at) && glay_box_node(at)) {
    while (b && !alike(at, b)) {
      b = glay_box_next_sibling(b);
    }
    return b;
  }
  /* A box of no element is told by those in flow before it, but for the elements that are in flow in one of them alone. */
  a = in_flow(glay_box_first_child(from));
  b = in_flow(b);
  while (a && b) {
    if (same_thing(a, b)) {
      if (a == at) {
        return alike(a, b) ? b : NULL;
      }
      a = in_flow(glay_box_next_sibling(a));
      b = in_flow(glay_box_next_sibling(b));
    }
    else if (a != at && !glay_box_anonymous(a)) {
      a = in_flow(glay_box_next_sibling(a));
    }
    else if (!glay_box_anonymous(b)) {
      b = in_flow(glay_box_next_sibling(b));
    }
    else {
      return NULL;
    }
  }
  return NULL;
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
    if (!at || !(to = same_child(at, from, to))) {
      return NULL;
    }
    from = at;
  }
  return to;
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

/* Whether block containers `a` and `b` have the same boxes with the same text, so that a place in the one's lines is one in the other's. Where
   it begins in the source is where it begins in both, whatever `text-transform` or `white-space` makes of it. `*at`, a box in `a` or NULL, is then its like in `b`. */
static bool lines_same(const GLAY_Box * a, const GLAY_Box * b, const GLAY_Box ** at) {
  const GLAY_Box * x = a, * y = b, * like = NULL;
  while (x) {
    size_t n, m;
    const char * s = glay_box_text(x, &n), * t = glay_box_text(y, &m);
    const GLAY_Box * u = glay_box_first_child(x), * v = glay_box_first_child(y);
    if ((x != a && !alike(x, y)) || !s != !t || (s && (n != m || memcmp(s, t, n) != 0)) || !u != !v) {
      return false;
    }
    like = x == *at ? y : like;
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
  *at = like;
  return true;
}

/* The next box after `k` in the text of block container `owner`, `k` that at first: a text, an object or an inline box; NULL: there is none.
   What floats or is positioned is not in the text, and is passed, with what an object holds. */
static const GLAY_Box * next_in_text(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * k) {
  do {
    const GLAY_Box * in = k == owner || (glay_box_mode(k) == &env->inline_mode && !glay__box_out_of_flow(k)) ? glay_box_first_child(k) : NULL;
    if (in) {
      k = in;
      continue;
    }
    while (k != owner && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == owner ? NULL : glay_box_next_sibling(k);
  } while (k && glay__box_out_of_flow(k));
  return k;
}

/* How many floats of the text of `owner` are before `at`, which is in it. */
static size_t floats_before(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * at) {
  size_t n = 0;
  for (const GLAY_Box * k = glay__inline_next_float(env, owner, NULL); k && glay__box_tree_order(k, at) < 0; k = glay__inline_next_float(env, owner, k)) {
    n++;
  }
  return n;
}

/* The float in the text of block container `b` that begins with `at`, which is in inline boxes in that of `a`; NULL: none does. */
static const GLAY_Box * float_begins(const GLAY_InlineEnv * env, const GLAY_Box * a, const GLAY_Box * at, const GLAY_Box * b) {
  for (const GLAY_Box * x = at; glay_box_first_child(glay_box_parent(x)) == x && glay_box_parent(x) != a;) {
    x = glay_box_parent(x);
    for (const GLAY_Box * k = glay__inline_next_float(env, b, NULL); k && glay_box_node(x) && !glay_box_anonymous(x); k = glay__inline_next_float(env, b, k)) {
      if (same_thing(x, k)) {
        return k;
      }
    }
  }
  return NULL;
}

/* The place `lines` has in the text of block container `a` as that in `b`, whose text is in other boxes: at the same byte of the same text node,
   or at the same box. False: it is in no text there. */
static bool lines_move(const GLAY_InlineEnv * env, const GLAY_Box * a, const GLAY_Box * b, GLAY_LinesData * lines) {
  const void * node, * other;
  size_t from = 0, start, length;
  const bool sourced = lines->at && glay_box_text_source(lines->at, &node, &from);
  const size_t was = lines->at ? floats_before(env, a, lines->at) : 0, late = was - (lines->met < was ? lines->met : was), waiting = lines->met - lines->floats;
  const GLAY_Box * k = lines->at && lines->byte ? next_in_text(env, b, b) : NULL;
  const GLAY_Box * begins = k && !lines->at_byte ? float_begins(env, a, lines->at, b) : NULL;
  size_t now;
  if (begins) {
    /* The text goes on after it, and it has no place yet. */
    k = next_in_text(env, b, begins);
    lines->at_byte = 0;
  }
  for (; k && !begins; k = next_in_text(env, b, k)) {
    if (!sourced) {
      if (!glay_box_anonymous(k) && glay_box_node(k) && alike(k, lines->at)) {
        break;
      }
    }
    else if (glay_box_text_source(k, &other, &start) && other == node && start <= from + lines->at_byte) {
      (void)glay_box_text(k, &length);
      if (from + lines->at_byte < start + length) {
        lines->at_byte = (uint32_t)(from + lines->at_byte - start);
        break;
      }
    }
  }
  if (!k) {
    return false;
  }
  now = floats_before(env, b, begins ? begins : k);
  if ((late || waiting || lines->met > was) && now != was) {
    return false; /* (which of them have a place is told by their number) */
  }
  if (now != was) {
    lines->floats = lines->met = (uint32_t)now;
  }
  lines->at = k;
  lines->byte = GLAY_LINES_MOVED;
  return true;
}

/* Whether `box` is an anonymous block of white space alone, which only `white-space: pre` and the like have a box for. */
static bool blank(const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  size_t n = 0;
  const char * t = k ? glay_box_text(k, &n) : NULL;
  if (!t || !glay_box_anonymous(box) || glay_box_next_sibling(k)) {
    return false;
  }
  while (n && t[n - 1] && strchr(" \t\n\r\f", t[n - 1])) {
    n--;
  }
  return !n;
}

static const GLAY_Box * token_move(void * user, const GLAY_BreakToken * token, const GLAY_Box * was, const GLAY_Box * now, void * data) {
  TreeMove * m = (TreeMove *)user;
  const GLAY_Box * box = glay_break_token_box(token), * to = was ? same_place(box, was, now) : m->root;
  size_t size = 0;
  LinesBreakData all;
  for (const GLAY_Box * next = box; !to && next && was && glay_break_token_before(token) && glay_box_parent(box) == was && blank(next);) {
    /* It begins with white space that has no box there: what comes after that is what it begins with. */
    next = glay_box_next_sibling(next);
    to = next ? same_place(next, was, now) : NULL;
  }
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
    if (all.lines.byte || all.lines.lines || all.lines.met || all.lines.clear) {
      if (all.lines.fit[0] || all.lines.fit[1] || (!lines_same(box, to, &all.lines.at) && !lines_move(&m->c->inl, box, to, &all.lines))) {
        m->why = GLAY_TOKEN_OTHER;
        return NULL;
      }
      memcpy(data, &all, sizeof all);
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
