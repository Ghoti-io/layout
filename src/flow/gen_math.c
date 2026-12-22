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
 * Box generation for MathML: the elements whose `display` is `block math` or `inline math`, and the ones that are a table
 * or its parts, each refused by name where its layout is not built.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"
#include "paragraph_internal.h"

#include <ghoti.io/markup/tree/tree_document.h>

const char * glay__gen_math_name(const GLAY_Context * c, GLAY_Node n) {
  const char * ns = NULL, * name;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ELEMENT_NAME) || !(name = c->tree->element_name(c->tree->user, n, &ns)) ||
      !ns || strcmp(ns, GMARK_TREE_NS_MATHML) != 0) {
    return NULL;
  }
  return name;
}

static GenMath kind_of(const GLAY_BoxMath * math) {
  return !math ? GEN_MATH_NONE : math->element == GLAY_MATH_ELEMENT_TOKEN || math->element == GLAY_MATH_ELEMENT_OPERATOR ? GEN_MATH_TOKEN : GEN_MATH_ROW;
}

GenMath glay__gen_math_of(const GLAY_Box * b) {
  return kind_of(glay__box_math(b));
}

/* Whether the layout constants of an element's font place its children. */
static bool reads_font(GLAY_MathElement element) {
  switch (element) {
  case GLAY_MATH_ELEMENT_FRACTION:
  case GLAY_MATH_ELEMENT_SQRT:
  case GLAY_MATH_ELEMENT_ROOT:
  case GLAY_MATH_ELEMENT_SUB:
  case GLAY_MATH_ELEMENT_SUP:
  case GLAY_MATH_ELEMENT_SUBSUP:
  case GLAY_MATH_ELEMENT_UNDER:
  case GLAY_MATH_ELEMENT_OVER:
  case GLAY_MATH_ELEMENT_UNDEROVER:
  case GLAY_MATH_ELEMENT_MULTISCRIPTS: return true;
  default: return false;
  }
}

/* What an element reads besides its style: a length no style sheet can say of it, and its font. False: refused. */
static GLAY_Result readable(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, GLAY_MathElement element, bool * ok,
    GLAY_Error * error) {
  static const char * const fraction[] = {"linethickness", NULL};
  static const char * const space[] = {"height", NULL};
  static const char * const padded[] = {"height", "depth", "lspace", "voffset", NULL};
  static const char * const oper[] = {"lspace", "rspace", "minsize", "maxsize", NULL};
  const char * const * names = element == GLAY_MATH_ELEMENT_FRACTION ? fraction
      : element == GLAY_MATH_ELEMENT_SPACE                           ? space
      : element == GLAY_MATH_ELEMENT_PADDED                          ? padded
      : element == GLAY_MATH_ELEMENT_OPERATOR                        ? oper
                                                                     : NULL;
  *ok = false;
  for (; names && *names && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_MATH_LENGTH); names++) {
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    GLAY_Error e;
    GLAY_Unit u;
    bool clamped = false;
    GLAY_Result r;
    memset(&e, 0, sizeof e);
    r = c->tree->math_length(c->tree->user, n, *names, style, NULL, &kind, &u, &clamped, &e);
    if (r == GLAY_ERR_UNSUPPORTED) {
      return glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, e.field ? e.field : *names, "-", error);
    }
    if (r != GLAY_OK) {
      if (error) {
        *error = e;
      }
      return r;
    }
  }
  if (reads_font(element)) {
    const GLAY_FontEntry * fe = NULL;
    GLAY_Result r = glay__inline_fonts_for(&c->inl, style, &fe, error);
    if (r != GLAY_OK || !fe) {
      return r != GLAY_OK ? r : glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, c->inl.has_fonts ? "font-family: no face matches"
                                                                                       : "a formula (no fonts given)", "-", error);
    }
    const GLAY_FontUnmeasured other = glay__text_font_unmeasured(&c->inl.t, style, fe->match.faces[0]);
    if (other.feature) {
      return glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, other.feature, other.step, error);
    }
  }
  if (element == GLAY_MATH_ELEMENT_OPERATOR && c->inl.has_fonts) {
    /* The same of one whose font may draw it as a glyph; any other is text. */
    const GLAY_FontEntry * fe = NULL;
    GLAY_Result r = glay__inline_fonts_for(&c->inl, style, &fe, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (fe && gfnt_face_has_table(fe->match.faces[0], GFNT_TAG('M', 'A', 'T', 'H'))) {
      const GLAY_FontUnmeasured other = glay__text_font_unmeasured(&c->inl.t, style, fe->match.faces[0]);
      if (other.feature) {
        return glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, other.feature, other.step, error);
      }
    }
  }
  *ok = true;
  return GLAY_OK;
}

GLAY_Result glay__gen_math(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_DisplayRead * display, Made * out, GLAY_Error * error) {
  /* An element another slice than the row's lays out. */
  static const struct {
    GLAY_MathElement element;
    const char * feature;
    const char * step;
  } later[] = {
      {GLAY_MATH_ELEMENT_TABLE, "a table of MathML", "8.12"},
  };
  const char * name = pseudo == GLAY_PSEUDO_NONE ? glay__gen_math_name(c, n) : NULL;
  if (display->table != GLAY_TABLE_ROLE_NONE) {
    /* `mtable`, `mtr` and `mtd`, or another element an author's `display` makes one. A table of CSS would lose the row in
       each cell and the math axis. */
    return glay__gen_refuse(c, n, pseudo, "a table of MathML", "8.12", error);
  }
  if (pseudo != GLAY_PSEUDO_NONE) {
    /* "If the element is not a MathML element", the display is a flow one: a pseudo-element is no MathML element. */
    display->kind = display->inline_math ? GLAY_DISPLAY_INLINE : GLAY_DISPLAY_BLOCK;
    return GLAY_OK;
  }
  if (!name) {
    /* markup gives no other element a math `display` (it is `flow` there), so the tree does not say which it is. */
    return glay__gen_refuse(c, n, pseudo, "a formula in a styled tree without element_name", "-", error);
  }
  memset(&out->math_box, 0, sizeof out->math_box);
  out->math_box.element = glay__math_element(name);
  for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
    if (later[i].element == out->math_box.element) {
      return glay__gen_refuse(c, n, pseudo, later[i].feature, later[i].step, error);
    }
  }
  {
    bool ok;
    GLAY_Result r = readable(c, n, style, out->math_box.element, &ok, error);
    if (r != GLAY_OK || !ok) {
      return r;
    }
  }
  out->math_box.kind = glay__math_box_kind(name, strlen(name));
  out->math_box.formula = strcmp(name, "math") == 0;
  out->math_box.centered = !display->inline_math && out->math_box.formula;
  out->math = kind_of(&out->math_box);
  display->kind = display->inline_math ? GLAY_DISPLAY_INLINE_BLOCK : GLAY_DISPLAY_FLOW_ROOT;
  return GLAY_OK;
}

bool glay__gen_math_empty(const Made * made) {
  return made->math && made->math_box.element == GLAY_MATH_ELEMENT_SPACE;
}

GLAY_Result glay__gen_math_anonymous_row(GLAY_Context * c, GLAY_Box * parent, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_BoxMath row;
  GLAY_Result r;
  memset(&row, 0, sizeof row);
  row.element = GLAY_MATH_ELEMENT_ROW;
  row.kind = GLAY_MATH_BOX_GROUP;
  if ((r = glay__gen_append_sharing(c, parent, NULL, GLAY_PSEUDO_NONE, &c->math.anonymous, (const GMARK_CSS_Computed_Style *)glay_box_style(parent),
           glay_box_style_version(parent), 0, out, error)) != GLAY_OK) {
    return r;
  }
  return glay__box_set_math(*out, &row, error);
}

GLAY_Result glay__gen_math_box(GLAY_Context * c, const Made * made, GLAY_Box * b, GLAY_Box ** in, GLAY_Error * error) {
  GLAY_Result r = glay__box_set_math(b, &made->math_box, error);
  *in = b;
  if (r == GLAY_OK && (made->math_box.element == GLAY_MATH_ELEMENT_SQRT || made->math_box.element == GLAY_MATH_ELEMENT_PADDED)) {
    r = glay__gen_math_anonymous_row(c, b, in, error);
  }
  return r;
}

/* ---- embellished operators and space-like boxes ---- */

static const void * tree_parent(void * user, const void * box) {
  (void)user;
  return glay_box_parent((const GLAY_Box *)box);
}

static const void * tree_first(void * user, const void * box) {
  (void)user;
  return glay_box_first_child((const GLAY_Box *)box);
}

static const void * tree_next(void * user, const void * box) {
  (void)user;
  return glay_box_next_sibling((const GLAY_Box *)box);
}

static bool tree_in_flow(void * user, const void * box) {
  (void)user;
  return glay__box_out_of_flow((const GLAY_Box *)box) == GLAY_IN_FLOW;
}

static GLAY_MathBoxKind tree_kind(void * user, const void * box) {
  const GLAY_BoxMath * math = glay__box_math((const GLAY_Box *)box);
  (void)user;
  return math ? math->kind : GLAY_MATH_BOX_OTHER;
}

/* (A box of no formula, such as a token's text, is not looked into: a `math` in one is a formula of its own.) */
static GLAY_MathEmbellishment * tree_record(void * user, const void * box) {
  GLAY_BoxMath * math = glay__box_math((const GLAY_Box *)box);
  (void)user;
  return math ? &math->embellishment : NULL;
}

void glay__gen_math_embellish(GLAY_Box * b) {
  static const GLAY_MathTree tree = {NULL, tree_parent, tree_first, tree_next, tree_in_flow, tree_kind, tree_record, NULL};
  if (glay__box_math(b) && !(glay_box_parent(b) && glay__box_math(glay_box_parent(b)))) {
    glay__math_embellish(&tree, b);
  }
}
