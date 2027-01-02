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
 * The styles of what is on a first formatted line, inherited from its ::first-line (CSS Pseudo-Elements 4, 2.1;
 * design.md §12), the atomic inlines restyled for that line, and the check of what a ::first-line sets.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/run.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"

#include <stddef.h>
#include <string.h>

/* The same for a box's style on a first formatted line, checked after its own (line_check()): what its own style was
   refused for, which a property the line does not change refuses again, is not kept twice. */
static GLAY_Result line_refuse(void * user, const char * feature, const char * step, GLAY_Error * error) {
  InlineRefusal * ir = (InlineRefusal *)user;
  for (size_t i = 0; i < ir->c->refusal_count; i++) {
    const GLAY_Refusal * k = &ir->c->refusals[i];
    if (k->node == ir->node && k->pseudo == ir->pseudo && strcmp(k->feature, feature) == 0 && strcmp(k->step, step) == 0) {
      return GLAY_OK;
    }
  }
  return glay__gen_refuse(ir->c, ir->node, ir->pseudo, feature, step, error);
}

/* Box `q`'s style on a first formatted line, `line`, checked as inline layout checks a style it sets text in (its font,
   sizes and spacing, its text properties, alternates and emphasis marks: glay__inline_check_style()), where it is not
   the box's own (`node` and `pseudo` name it: the ::first-line's for the root inline box). */
static GLAY_Result line_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GLAY_Box * q,
    const GMARK_CSS_Computed_Style * line, GLAY_Error * error) {
  InlineRefusal ir;
  bool settable = false;
  if (!line || line == (const GMARK_CSS_Computed_Style *)glay_box_style(q)) {
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = node;
  ir.pseudo = pseudo;
  return glay__inline_check_style(&c->inl, line, line_refuse, &ir, &settable, error);
}

const GLAY_Box * glay__gen_next_in(const GLAY_Box * b, const GLAY_Box * top) {
  if (glay_box_first_child(b)) {
    return glay_box_first_child(b);
  }
  while (b != top && !glay_box_next_sibling(b)) {
    b = glay_box_parent(b);
  }
  return b == top ? NULL : glay_box_next_sibling(b);
}

/* The next box after `b`'s subtree in a pre-order walk of the subtree of `top`, or NULL. */
static const GLAY_Box * next_over(const GLAY_Box * b, const GLAY_Box * top) {
  while (b != top && !glay_box_next_sibling(b)) {
    b = glay_box_parent(b);
  }
  return b == top ? NULL : glay_box_next_sibling(b);
}

/* Keep `style` (a new reference) as the style `box` is set in on the first line. */
static void line_style_keep(const GLAY_Box * box, const GMARK_CSS_Computed_Style * style) {
  glay__box_set_line_style((GLAY_Box *)glay__mutable(box), gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style)));
}

/* The element a box's style is inherited from in the tree: its own, or for a box with none (anonymous, a text run's)
   the nearest box above it with one. */
static GLAY_Node style_node(const GLAY_Box * box) {
  while (box && !glay_box_node(box)) {
    box = glay_box_parent(box);
  }
  return box ? glay_box_node(box) : NULL;
}

/* The element whose ::first-line the block container `box` has: its own, or for the root of the flow that an element with fragment boxes
   has its content in that element. */
static GLAY_Node line_node(const GLAY_Box * box) {
  return glay__box_flow_root(box) ? style_node(box) : glay_box_node(box);
}

/* The parent of element `n`, or of `n`'s pseudo-element `*pseudo`, in the flat tree, as a node and pseudo-element
   (`*pseudo` updated): a child of an HTML details but its first summary is in the details' ::details-content slot (the
   HTML Standard's rendering, "The details and summary elements"), and inherits from it; the slot's parent is the
   details. NULL at the root. */
static GLAY_Node flat_parent(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo * pseudo) {
  GLAY_Node up, summary = NULL;
  if (*pseudo == GLAY_PSEUDO_DETAILS_CONTENT) {
    *pseudo = GLAY_PSEUDO_NONE;
    return n;
  }
  up = c->tree->parent(c->tree->user, n);
  *pseudo = up && glay__gen_details_of(c, up, &summary) && summary != n ? GLAY_PSEUDO_DETAILS_CONTENT : GLAY_PSEUDO_NONE;
  return up;
}

/* The style of element `node`, or of its pseudo-element `pseudo`, whose box is in the box standing for element `top` (or
   its pseudo-element `tp`), whose style is `up`: made with each element between them in the flat tree that generates
   no box (`display: contents`, a details' ::details-content among them), from the top down, `up` and each one made
   being the next's first-line parent (`first_line`: on a first line a ::first-line styles) or its parent (inside an
   atomic inline restyled for that line, line_twin()). */
static GLAY_Result style_through(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, GLAY_Node top, GLAY_Pseudo tp,
    const GMARK_CSS_Computed_Style * up, bool first_line, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * held = NULL;
  GLAY_Node done = top;
  GLAY_Pseudo donep = tp;
  GLAY_Result r;
  *out = NULL;
  while (pseudo == GLAY_PSEUDO_NONE) {
    GLAY_Node e = node, above = node;
    GLAY_Pseudo ep = GLAY_PSEUDO_NONE, ap = GLAY_PSEUDO_NONE;
    while ((above = flat_parent(c, above, &ap)) != NULL && !(above == done && ap == donep)) {
      e = above;
      ep = ap;
    }
    if ((e == node && ep == GLAY_PSEUDO_NONE) || !above) {
      break; /* none left between (or `top` is not above it, which only an element of the box itself is) */
    }
    {
      GMARK_CSS_Computed_Style * made = NULL;
      const GMARK_CSS_Computed_Style * from = held ? held : up;
      if ((r = glay__gen_parented_style(c, e, ep, first_line ? NULL : from, first_line ? from : NULL, &made, error)) != GLAY_OK) {
        gmark_css_computed_free(held);
        return r;
      }
      gmark_css_computed_free(held);
      held = made;
      done = e;
      donep = ep;
    }
  }
  {
    const GMARK_CSS_Computed_Style * from = held ? held : up;
    r = glay__gen_parented_style(c, node, pseudo, first_line ? NULL : from, first_line ? from : NULL, out, error);
  }
  gmark_css_computed_free(held);
  return r;
}

/* Floated ::first-letter `q` in its style on the first formatted line, `up` being its parent's there: CSS 2 §5.12.2, "the
   :first-letter element is inside the :first-line element. Properties set on :first-line are inherited by :first-letter".
   It is on no other line, so that style is its box's own, and its text's. */
static GLAY_Result float_letter_style(GLAY_Context * c, const GLAY_Box * q, const GMARK_CSS_Computed_Style * up, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * made = NULL;
  GLAY_Result r = glay__gen_parented_style(c, glay_box_node(q), glay_box_pseudo(q),
      (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(q)), up, &made, error);
  if (r == GLAY_OK) {
    r = line_check(c, glay_box_node(q), glay_box_pseudo(q), q, made, error);
  }
  for (const GLAY_Box * k = q; r == GLAY_OK && k; k = k == q ? glay_box_first_child(q) : NULL) {
    GLAY_Box * box = (GLAY_Box *)glay__mutable(k);
    const void * old = glay__box_base_style(k);
    glay__box_set_style(box, gmark_css_computed_retain(made), glay_box_style_version(k));
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(old));
    if (glay__gen_style_block_dependent(c, made)) {
      glay__box_mark_block_dependent(box);
    }
  }
  gmark_css_computed_free(made);
  return r;
}

/* Whether `q` is a text run whose style is that of an element, or a pseudo-element, that generates no box
   (`display: contents`): it is not its parent box's, and on a first line it is made on the way as an inline box's is. */
static bool text_of_boxless(const GLAY_Context * c, const GLAY_Box * q) {
  return glay_box_node(q) && glay__inline_text(&c->inl, q) && glay_box_style(q) != glay_box_style(glay_box_parent(q));
}

/* The styles of what is on the first formatted line of block container `b`, whose ::first-line is `fls`, that line being
   in block container `a` (`b` or a block it reaches it through), as box generation keeps them for the first line's
   paragraph (inline.c): CSS Pseudo 4, 2.4, every inherited property but `writing-mode`, `direction` and
   `text-orientation` inherited from the ::first-line, each box's own declarations winning over it. From the top down:
   `a`'s style there (its root inline box's, which the line's content inherits from) is the ::first-line, made with
   `a` as its parent. CSS Pseudo 4, 2.3: the line's inline-level contents, "including its root inline box fragment",
   are nested within the innermost ::first-line, and the ::first-lines are nested inside `a` (the fictional tag
   sequence there: `<P><DIV::first-line><P::first-line>`), so what the ::first-line does not set is inherited from `a`
   and what it sets wins over what `a` and the blocks between set (where several blocks have a ::first-line, `b` is the
   innermost of them and the others do nothing, glay__gen_first_line_check()). Then each inline-level box in `a`'s inline content is made with its parent's. An
   anonymous box and a text run share their parent's; a `display: contents` element between a box or text and the box it is in
   has its own made on the way (it generates no box, but what is in it inherits from it, style_through()); a ::first-letter is made from
   the box it is in, both ways; a marker and an atomic inline keep their own (an atomic inline's content inherits from its
   style on the line through a twin of its subtree, line_twin()). The paragraph of the first line is
   made in these styles for the whole of `a`'s content, of which it keeps the first line. Without the styled tree's
   style_with_parents (`parents` false) `a`'s is `fls` itself, which glay__gen_first_line_check() has found to be that style, and
   only a text run and an anonymous box take it from there: an element's box on the line is refused. `made_in` is the
   ::first-line made with the element `a` is of as its parent, where that is not `b` (taken). */
static GLAY_Result first_line_styles(GLAY_Context * c, const GLAY_Box * b, const GLAY_Box * a, const GMARK_CSS_Computed_Style * fls,
    bool parents, GMARK_CSS_Computed_Style * made_in, GLAY_Error * error) {
  GLAY_Result r;
  if (made_in) {
    glay__box_set_line_style((GLAY_Box *)glay__mutable(a), made_in);
  }
  else {
    line_style_keep(a, fls);
  }
  /* The text on the line is set in these styles: each is checked as the text of its box is, where the line changes it
     (the root inline box's for the ::first-line). */
  if ((r = line_check(c, line_node(b), glay__gen_line_pseudo_of(glay_box_pseudo(b)), a, (const GMARK_CSS_Computed_Style *)glay__box_line_style(a),
           error)) != GLAY_OK) {
    return r;
  }
  for (const GLAY_Box * q = glay_box_first_child(a); q;) {
    const GLAY_Box * parent = glay_box_parent(q);
    const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay__box_line_style(parent);
    GMARK_CSS_Computed_Style * made = NULL;
    if (parents && up && glay__box_floats(q) && glay__pseudo_first_letter(glay_box_pseudo(q)) &&
        (r = float_letter_style(c, q, up, error)) != GLAY_OK) {
      return r;
    }
    if (glay__inline_outside_marker(&c->inl, q) || glay__pseudo_marker(glay_box_pseudo(q)) || glay__inline_atomic(&c->inl, q) ||
        !glay__inline_level(&c->inl, q) || !up) {
      q = next_over(q, a);
      continue;
    }
    if (parents && text_of_boxless(c, q)) {
      GLAY_Pseudo pseudo = glay_box_pseudo(q);
      GLAY_Node node = glay_box_node(q);
      const GLAY_Box * sb = parent;
      while (sb && !glay_box_node(sb)) {
        sb = glay_box_parent(sb);
      }
      if (pseudo == GLAY_PSEUDO_NONE && c->tree->kind(c->tree->user, node) != GLAY_NODE_ELEMENT) {
        node = flat_parent(c, node, &pseudo);
      }
      if ((r = style_through(c, node, pseudo, style_node(parent), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE, up, true, &made, error)) !=
          GLAY_OK) {
        return r;
      }
      glay__box_set_line_style((GLAY_Box *)glay__mutable(q), made);
      if ((r = line_check(c, glay_box_node(q), glay_box_pseudo(q), q, made, error)) != GLAY_OK) {
        return r;
      }
      q = glay__gen_next_in(q, a);
      continue;
    }
    if (!glay_box_node(q) || glay__inline_text(&c->inl, q) || glay__inline_break(&c->inl, q)) {
      line_style_keep(q, up);
      q = glay__gen_next_in(q, a);
      continue;
    }
    if (!parents) {
      q = next_over(q, a); /* refused (glay__gen_first_line_check()) */
      continue;
    }
    if (glay__pseudo_first_letter(glay_box_pseudo(q))) {
      /* Made from the box it is in, on the line from that box's line style. */
      r = glay__gen_parented_style(c, glay_box_node(q), glay_box_pseudo(q), (const GMARK_CSS_Computed_Style *)glay_box_style(parent), up,
          &made, error);
    }
    else {
      const GLAY_Box * sb = parent;
      while (sb && !glay_box_node(sb)) {
        sb = glay_box_parent(sb);
      }
      r = style_through(c, glay_box_node(q), glay_box_pseudo(q), style_node(parent), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE, up,
          true, &made, error);
    }
    if (r != GLAY_OK) {
      gmark_css_computed_free(made);
      return r;
    }
    glay__box_set_line_style((GLAY_Box *)glay__mutable(q), made);
    if ((r = line_check(c, glay_box_node(q), glay_box_pseudo(q), q, made, error)) != GLAY_OK) {
      return r;
    }
    q = glay__gen_next_in(q, a);
  }
  return GLAY_OK;
}

/* ---- an atomic inline restyled for a first formatted line ---- */

/* The style in a twin of the pseudo-element whose content image `o`, a flex or grid item (gen_image_item()), is: the twin of
   the box it is in, `tp`, or, of a `display: contents` one, made from that. */
static GLAY_Result twin_content_style(GLAY_Context * c, const GLAY_Box * o, const GLAY_Box * tp, GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  const GLAY_Box * op = glay_box_parent(o);
  const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay_box_style(tp);
  if (glay__box_replaced(o)->content_style == glay_box_style(op)) {
    *out = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(up));
    return GLAY_OK;
  }
  return style_through(c, glay_box_node(o), glay_box_pseudo(o), style_node(op), glay_box_pseudo(op), up, false, out, error);
}

/* The style of box `o` in an atomic inline's twin (line_twin()), the twin of its parent being `tp`. A box that shares its
   parent's style (an anonymous box, a text run in its element's box) shares the twin's; a text run whose element
   generates no box (`display: contents`) has that element's made on the way. An element's box, or a pseudo-element's,
   is made from the twin of the box it is in (style_through()), and a ::first-letter from the box it is in (CSS Pseudo
   4, 3.1). */
static GLAY_Result twin_style(GLAY_Context * c, const GLAY_Box * o, const GLAY_Box * tp, GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  const GLAY_Box * op = glay_box_parent(o), * sb = op;
  const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay_box_style(tp);
  GLAY_Node node = glay_box_node(o);
  GLAY_Pseudo pseudo = glay_box_pseudo(o);
  *out = NULL;
  if (glay_box_style(o) == glay_box_style(op)) {
    *out = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(up));
    return GLAY_OK;
  }
  if (!node) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "An anonymous box whose style is not its parent's was generated", NULL);
  }
  if (glay__box_replaced(o) && glay__box_replaced(o)->content_style) {
    GMARK_CSS_Computed_Style * of = NULL;
    GLAY_Result r = twin_content_style(c, o, tp, &of, error);
    if (r == GLAY_OK) {
      r = c->tree->anonymous_style(c->tree->user, of, out, error);
      gmark_css_computed_free(of);
    }
    return r;
  }
  while (sb && !glay_box_node(sb)) {
    sb = glay_box_parent(sb);
  }
  if (pseudo == GLAY_PSEUDO_NONE && c->tree->kind(c->tree->user, node) != GLAY_NODE_ELEMENT) {
    node = flat_parent(c, node, &pseudo); /* a text run: its element's */
  }
  if (glay__pseudo_first_letter(pseudo)) {
    return glay__gen_parented_style(c, node, pseudo, up, NULL, out, error);
  }
  return style_through(c, node, pseudo, style_node(op), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE, up, false, out, error);
}

/* What box generation keeps of box `o` besides its style, given to its twin `t`: its text, replaced content, HTML
   rendering, skipping, the parts of a split inline box, and a block's ::first-line, made from the twin's style. */
static GLAY_Result twin_extras(GLAY_Context * c, const GLAY_Box * o, GLAY_Box * t, GLAY_Error * error) {
  size_t n = 0;
  const char * text = glay_box_text(o, &n);
  const GMARK_CSS_Computed_Style * fl = glay__inline_first_line_get(&c->inl, o);
  unsigned parts = glay__inline_part_flags(&c->inl, o);
  GLAY_Result r;
  if (text && (r = glay__box_set_text(t, text, n, error)) != GLAY_OK) {
    return r;
  }
  {
    const void * source = NULL;
    size_t at = 0;
    glay_box_text_source(o, &source, &at);
    glay__box_set_text_source(t, source, at);
  }
  if (glay__box_replaced(o)) {
    GLAY_BoxReplaced rep = *glay__box_replaced(o);
    GMARK_CSS_Computed_Style * of = NULL;
    if (rep.content_style && (r = twin_content_style(c, o, glay_box_parent(t), &of, error)) != GLAY_OK) {
      return r;
    }
    rep.content_style = of;
    if ((r = glay__box_set_replaced(t, &rep, error)) != GLAY_OK) {
      gmark_css_computed_free(of);
      return r;
    }
  }
  glay__box_set_html(t, glay__box_html(o));
  glay__box_set_skip(t, glay__box_skip(o));
  glay__box_set_out_of_flow(t, glay__box_out_of_flow(o));
  glay__box_set_table(t, *glay__box_table(o));
  if (glay__box_math(o) && (r = glay__box_set_math(t, glay__box_math(o), error)) != GLAY_OK) {
    return r;
  }
  if (parts && (r = glay__inline_part_mark(&c->inl, t, parts, error)) != GLAY_OK) {
    return r;
  }
  if (fl) {
    GMARK_CSS_Computed_Style * made = NULL;
    if ((r = glay__gen_parented_style(c, line_node(o), glay__gen_line_pseudo_of(glay_box_pseudo(o)), (const GMARK_CSS_Computed_Style *)glay_box_style(t),
             NULL, &made, error)) != GLAY_OK) {
      return r;
    }
    r = glay__inline_first_line_put(&c->inl, t, made, error);
    gmark_css_computed_free(made);
    return r;
  }
  return GLAY_OK;
}

/* `*style`, a style made for the line, with every property that is not inherited as it is in `off`, the same box's style off
   the line. Both pinned browsers leave those of an atomic inline and of what is in it as they are off the line, its lengths
   in `em` too; CSS Pseudo 4, 2.4 gives the box the line's font size, of which an `em` would be. */
static GLAY_Result keep_uninherited(const void * off, GMARK_CSS_Computed_Style ** style, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * made = NULL;
  GMARK_CSS_Status st = gmark_css_computed_with_inherited((const GMARK_CSS_Computed_Style *)off, *style, &made);
  if (st != GMARK_CSS_OK) {
    return st == GMARK_CSS_E_OOM ? glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a style for a first line", NULL)
                                 : glay__gen_fail(error, GLAY_ERR_INTERNAL, "Two styles of a box on a first line are of different contexts", NULL);
  }
  gmark_css_computed_free(*style);
  *style = made;
  return GLAY_OK;
}

/* A box made for a twin: `o`'s, in `style` (taken), under `tp`, detached when `detached` (the twin's root). */
static GLAY_Result twin_box(GLAY_Context * c, const GLAY_Box * o, GLAY_Box * tp, GMARK_CSS_Computed_Style * style, bool detached,
    GLAY_Box ** out, GLAY_Error * error) {
  GLAY_BoxInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.node = glay_box_node(o);
  init.pseudo = glay_box_pseudo(o);
  init.anonymous = glay_box_anonymous(o);
  init.mode = glay_box_mode(o);
  init.style = style;
  init.style_version = glay_box_style_version(o);
  init.content_version = glay_box_content_version(o);
  r = detached ? glay__box_tree_append_detached(c->boxes, tp, &init, out, error) : glay_box_tree_append(c->boxes, tp, &init, out, error);
  if (r != GLAY_OK) {
    gmark_css_computed_free(style);
  }
  return r;
}

/* Atomic inline `q` on the first formatted line of its block container, whose ::first-line changes what the line's
   content inherits. CSS Pseudo 4, 2.4: "the fragment of a child that occurs on the first line inherits any standard
   inherited properties ... from the ::first-line pseudo-element", and an atomic inline is one fragment, so all its
   content inherits from its style there (the portion "that does not occur on the first line always inherits from the
   non-pseudo parent"). Which line it is on is known only once its paragraph is laid out, so it gets a twin
   (glay__box_line_twin()): its subtree again, each box in its style on that line, made from the twin of the box it is
   in (twin_style()), which the first line's paragraph lays out in its place (inline.c, block_place.c); the box itself is
   kept for the other lines. Its own style there is made as an inline box's on the line is (first_line_styles()). What is
   not inherited each box keeps as it is off the line (keep_uninherited()). An
   atomic inline whose style there is its own in every property the line changes (its own declarations win) needs
   none. The twin's boxes are checked as box generation checks the others' (glay__gen_check_boxes()). */
static GLAY_Result line_twin(GLAY_Context * c, const GLAY_Box * q, GLAY_Error * error) {
  const GLAY_Box * parent = glay_box_parent(q), * sb = parent;
  const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay__box_line_style(parent);
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS];
  GMARK_CSS_Computed_Style * own = NULL;
  GLAY_Box * t = NULL, * tp;
  const GLAY_Box * o;
  GLAY_Result r;
  while (sb && !glay_box_node(sb)) {
    sb = glay_box_parent(sb);
  }
  if (!glay_box_node(q)) {
    own = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(up)); /* an anonymous inline-table's is its parent's */
  }
  else if ((r = style_through(c, glay_box_node(q), glay_box_pseudo(q), style_node(parent), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE,
                up, true, &own, error)) != GLAY_OK) {
    return r;
  }
  if (!glay__inline_first_line_props(&c->inl, own, (const GMARK_CSS_Computed_Style *)glay_box_style(q), ids)) {
    gmark_css_computed_free(own);
    return GLAY_OK;
  }
  if ((r = keep_uninherited(glay_box_style(q), &own, error)) != GLAY_OK) {
    gmark_css_computed_free(own);
    return r;
  }
  if ((r = twin_box(c, q, (GLAY_Box *)glay__mutable(parent), own, true, &t, error)) != GLAY_OK) {
    return r;
  }
  glay__box_set_line_twin((GLAY_Box *)glay__mutable(q), t); /* released with the box tree from here (free_boxes()) */
  if (glay__box_atomic_letter(q)) {
    glay__box_set_atomic_letter(t); /* the letter on the first line: placed and sized as the box it stands in for */
  }
  if ((r = twin_extras(c, q, t, error)) != GLAY_OK ||
      (r = line_check(c, glay_box_node(q), glay_box_pseudo(q), q, (const GMARK_CSS_Computed_Style *)glay_box_style(t), error)) != GLAY_OK) {
    return r;
  }
  /* Its subtree, in tree order: `tp` is the twin of `o`'s parent. */
  for (o = glay_box_first_child(q), tp = t; o;) {
    GMARK_CSS_Computed_Style * style = NULL;
    GLAY_Box * n = NULL;
    if ((r = twin_style(c, o, tp, &style, error)) == GLAY_OK && style != glay_box_style(tp) &&
        (r = keep_uninherited(glay_box_style(o), &style, error)) != GLAY_OK) {
      gmark_css_computed_free(style);
    }
    if (r != GLAY_OK || (r = twin_box(c, o, tp, style, false, &n, error)) != GLAY_OK ||
        (r = twin_extras(c, o, n, error)) != GLAY_OK ||
        (glay_box_style(n) != glay_box_style(tp) &&
            (r = line_check(c, glay_box_node(o), glay_box_pseudo(o), o, (const GMARK_CSS_Computed_Style *)glay_box_style(n), error)) !=
                GLAY_OK)) {
      return r; /* `style`, made, is the box's or released (twin_box()) */
    }
    if (glay_box_first_child(o)) {
      tp = n;
      o = glay_box_first_child(o);
      continue;
    }
    while (o && !glay_box_next_sibling(o)) {
      o = glay_box_parent(o);
      if (o == q) {
        o = NULL;
        break;
      }
      tp = glay_box_parent(tp);
    }
    o = o ? glay_box_next_sibling(o) : NULL;
  }
  return glay__gen_check_boxes(c, t, false, error);
}

GLAY_Result glay__gen_line_twins(GLAY_Context * c, const GLAY_Box * a, GLAY_Error * error) {
  /* (What is in a float, or in any box but an inline-level one, is not on the line.) */
  for (const GLAY_Box * q = glay_box_first_child(a); q;
       q = glay__inline_atomic(&c->inl, q) || glay__inline_outside_marker(&c->inl, q) || !glay__inline_level(&c->inl, q) ? next_over(q, a)
                                                                                                                      : glay__gen_next_in(q, a)) {
    GLAY_Result r;
    if (glay__inline_atomic(&c->inl, q) && !glay__inline_outside_marker(&c->inl, q) && !glay__pseudo_marker(glay_box_pseudo(q)) &&
        (r = line_twin(c, q, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether the first formatted line of block `b` is that of a block inside it too that has a ::first-line of its own. CSS
   Pseudo 4, 2.3 nests the two, the inner inheriting from the outer; both pinned browsers have the innermost alone, made as
   if it were the only one, and nothing of the others. */
static bool first_line_of_inner(GLAY_Context * c, const GLAY_Box * b) {
  for (const GLAY_Box * k = b; (k = glay__inline_first_line_child(&c->inl, k)) != NULL;) {
    if (!glay_box_anonymous(k) && glay__inline_first_line_get(&c->inl, k)) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__gen_first_line_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * fls = glay__inline_first_line_get(&c->inl, b);
  const GMARK_CSS_Computed_Style * x = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS], other[GLAY_FIRST_LINE_PROPS];
  const GLAY_Box * a = b, * k;
  bool parents = glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS);
  GMARK_CSS_Computed_Style * made = NULL; /* the ::first-line in the innermost block, where that is not `b` */
  const GLAY_Box * in;
  size_t d;
  GLAY_Result r;
  if (!fls || first_line_of_inner(c, b)) {
    return GLAY_OK;
  }
  d = glay__inline_first_line_props(&c->inl, fls, x, ids);
  if (!parents) {
    /* Only the styled tree can make a box's style on the line: without it a change of paint alone leaves the boxes their own,
       and refuses nothing. */
    size_t kept = 0;
    for (size_t i = 0; i < d; i++) {
      if (ids[i] != c->inl.p.color && ids[i] != c->inl.p.text_shadow) {
        ids[kept++] = ids[i];
      }
    }
    d = kept;
  }
  while ((k = glay__inline_first_line_child(&c->inl, a)) != NULL) {
    /* The line's style is the ::first-line made with the innermost block as its parent (first_line_styles()), with
       the styled tree's style_with_parents. Without it the ::first-line as its element has it stands, which is that
       style where the block has what the ::first-line does not change as the element has it. */
    if (!glay_box_anonymous(k) && d && !parents) {
      size_t n = glay__inline_first_line_props(&c->inl, (const GMARK_CSS_Computed_Style *)glay_box_style(k), x, other);
      bool differs = false;
      for (size_t i = 0; i < n && !differs; i++) {
        differs = true;
        for (size_t j = 0; j < d; j++) {
          differs = differs && other[i] != ids[j];
        }
      }
      if (differs && (r = glay__gen_refuse(c, glay_box_node(k), GLAY_PSEUDO_NONE,
                          "a block on a ::first-line's line whose font, line height or spacing, where the ::first-line does "
                          "not change it, is not the ::first-line element's (the styled tree has no style_with_parents to "
                          "make the line's style there)",
                          "-", error)) != GLAY_OK) {
        return r;
      }
    }
    a = k;
  }
  if (!glay__inline_owner(&c->inl, a)) {
    /* No line: the first in-flow block-level child has no first formatted line, so neither has `b` ("If no such line
       exists, it has no first formatted line", CSS Pseudo 4, 2.3), and a block after that child is not on it. */
    return GLAY_OK;
  }
  /* A block kept as it was while the content around it was generated again alone (gen_list.c) is checked again with
     that content, and has what this check kept for it: nothing under it has changed. */
  if (glay__box_line_style(a)) {
    return GLAY_OK;
  }
  /* An anonymous block inherits all it has that the ::first-line could take from the element it is in. */
  for (in = a; glay_box_anonymous(in); in = glay_box_parent(in)) {
  }
  if (parents && in != b) {
    /* What it changes is over the block the line is in, which may differ where `b` does not. */
    if ((r = glay__gen_parented_style(c, line_node(b), glay__gen_line_pseudo_of(glay_box_pseudo(b)),
             (const GMARK_CSS_Computed_Style *)glay_box_style(in), NULL, &made, error)) != GLAY_OK) {
      return r;
    }
    d = glay__inline_first_line_props(&c->inl, made, (const GMARK_CSS_Computed_Style *)glay_box_style(in), ids);
  }
  for (const GLAY_Box * q = glay_box_first_child(a); q;
       q = glay__inline_atomic(&c->inl, q) || glay__inline_outside_marker(&c->inl, q) ? next_over(q, a) : glay__gen_next_in(q, a)) {
    if (glay__inline_outside_marker(&c->inl, q) || glay__pseudo_marker(glay_box_pseudo(q))) {
      continue; /* a marker's style is its own (first_line_styles()) */
    }
    if (!d) {
      continue;
    }
    if (glay__inline_atomic(&c->inl, q)) {
      /* Its content inherits from its style on the line (line_twin()). */
      if (!parents && (r = glay__gen_refuse(c, glay_box_node(q), glay_box_pseudo(q),
                           "an atomic inline under a ::first-line that changes what its content inherits (the styled tree has "
                           "no style_with_parents to make its content's style there)",
                           "-", error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (!parents && glay_box_node(q) && (!glay__inline_text(&c->inl, q) || text_of_boxless(c, q)) && !glay__inline_break(&c->inl, q) &&
        (r = glay__gen_refuse(c, glay_box_node(q), glay_box_pseudo(q),
             "an inline box on the line of a ::first-line that changes its font, line height or spacing (the styled tree "
             "has no style_with_parents to make its style there)",
             "-", error)) != GLAY_OK) {
      return r;
    }
  }
  if (!d) {
    /* Nothing on the line is set otherwise, but the line may have a background. */
    if (made) {
      glay__box_set_line_style((GLAY_Box *)glay__mutable(a), made);
    }
    else {
      line_style_keep(a, fls);
    }
    return GLAY_OK;
  }
  if ((r = first_line_styles(c, b, a, fls, parents, made, error)) != GLAY_OK) {
    return r;
  }
  if (parents && c->twin_count == c->twin_cap) {
    size_t cap = c->twin_cap ? c->twin_cap * 2 : 8;
    const GLAY_Box ** grown = (const GLAY_Box **)c->a->realloc_fn(c->a->ctx, (void *)c->twin_blocks, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a block whose atomic inlines get line twins", NULL);
    }
    c->twin_blocks = grown;
    c->twin_cap = cap;
  }
  if (parents) {
    c->twin_blocks[c->twin_count++] = a; /* its atomic inlines' twins, once every box is checked (build()) */
  }
  return GLAY_OK;
}
