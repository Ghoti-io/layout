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
  return !math || math->element == GLAY_MATH_ELEMENT_TABLE ? GEN_MATH_NONE : math->element == GLAY_MATH_ELEMENT_TOKEN || math->element == GLAY_MATH_ELEMENT_OPERATOR ? GEN_MATH_TOKEN : GEN_MATH_ROW;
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
  case GLAY_MATH_ELEMENT_ENCLOSE:
  case GLAY_MATH_ELEMENT_STACK:
  case GLAY_MATH_ELEMENT_LONG_DIVISION:
  case GLAY_MATH_ELEMENT_STACK_CARRIES:
  case GLAY_MATH_ELEMENT_SUB:
  case GLAY_MATH_ELEMENT_SUP:
  case GLAY_MATH_ELEMENT_SUBSUP:
  case GLAY_MATH_ELEMENT_UNDER:
  case GLAY_MATH_ELEMENT_OVER:
  case GLAY_MATH_ELEMENT_UNDEROVER:
  case GLAY_MATH_ELEMENT_MULTISCRIPTS:
  case GLAY_MATH_ELEMENT_TABLE: return true;
  default: return false;
  }
}

/* Whether each length of `names`, which NULL ends, is one the tree can compute. False: refused. */
static GLAY_Result lengths_readable(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * const * names, bool * ok,
    GLAY_Error * error) {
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
  *ok = true;
  return GLAY_OK;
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
  static const char * const lines[] = {"indentshift", "indentshiftfirst", "indentshiftlast", "lineleading", NULL};
  const bool broken = (c->inl.math_extensions & GLAY_MATH_EXTENSION_LINEBREAK) &&
                      (element == GLAY_MATH_ELEMENT_ROW || element == GLAY_MATH_ELEMENT_OPERATOR || element == GLAY_MATH_ELEMENT_SPACE);
  GLAY_Result r;
  if ((r = lengths_readable(c, n, style, names, ok, error)) != GLAY_OK || !*ok || (broken && ((r = lengths_readable(c, n, style, lines, ok, error)) != GLAY_OK || !*ok))) {
    return r;
  }
  *ok = false;
  if (broken && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_MATH_ATTRIBUTE)) {
    const char * value = NULL;
    size_t length = 0;
    if ((r = c->tree->math_attribute(c->tree->user, n, "linebreakmultchar", &value, &length, error)) != GLAY_OK) {
      return r;
    }
    if (value && length && !(length == 3 && !memcmp(value, "\xE2\x81\xA2", 3))) { /* (U+2062, the default, is not drawn) */
      return glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "linebreakmultchar", "8.17c", error);
    }
  }
  if (reads_font(element)) {
    const GLAY_FontEntry * fe = NULL;
    r = glay__inline_fonts_for(&c->inl, style, &fe, error);
    if (r != GLAY_OK || !fe) {
      return r != GLAY_OK ? r : glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, c->inl.has_fonts ? "font-family: no face matches"
                                                                                       : "a formula (no fonts given)", "-", error);
    }
  }
  *ok = true;
  return GLAY_OK;
}

GLAY_Result glay__gen_math(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_DisplayRead * display, Made * out, GLAY_Error * error) {
  const char * name = pseudo == GLAY_PSEUDO_NONE ? glay__gen_math_name(c, n) : NULL;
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
  out->math_box.kind = glay__math_box_kind(name, strlen(name));
  if ((c->inl.math_extensions & GLAY_MATH_EXTENSION_MENCLOSE) && strcmp(name, "menclose") == 0) {
    /* No embellished operator: MathML 4's definition does not name it, and what encloses one has room for its strokes. */
    out->math_box.element = GLAY_MATH_ELEMENT_ENCLOSE;
    out->math_box.kind = GLAY_MATH_BOX_OTHER;
  }
  if ((c->inl.math_extensions & GLAY_MATH_EXTENSION_ELEMENTARY) && strcmp(name, "mstack") == 0) {
    out->math_box.element = GLAY_MATH_ELEMENT_STACK;
    out->math_box.kind = GLAY_MATH_BOX_OTHER;
  }
  if ((c->inl.math_extensions & GLAY_MATH_EXTENSION_ELEMENTARY) && strcmp(name, "mlongdiv") == 0) {
    GLAY_Result r = glay__gen_math_division(c, n, &out->math_box, error);
    if (r != GLAY_OK) {
      return r;
    }
    out->math_box.element = GLAY_MATH_ELEMENT_LONG_DIVISION;
    out->math_box.kind = GLAY_MATH_BOX_OTHER;
  }
  if (out->math_box.element == GLAY_MATH_ELEMENT_TABLE) {
    out->math_box.element = GLAY_MATH_ELEMENT_ROW; /* an `mtable` whose `display` an author made another */
  }
  {
    bool ok;
    /* (What a stack makes of its children is known with their boxes.) */
    const bool carries = (c->inl.math_extensions & GLAY_MATH_EXTENSION_ELEMENTARY) && strcmp(name, "mscarries") == 0;
    GLAY_Result r = readable(c, n, style, carries ? GLAY_MATH_ELEMENT_STACK_CARRIES : out->math_box.element, &ok, error);
    if (r != GLAY_OK || !ok) {
      return r;
    }
  }
  out->math_box.formula = strcmp(name, "math") == 0;
  out->math_box.centered = !display->inline_math && out->math_box.formula;
  out->math = kind_of(&out->math_box);
  display->kind = display->inline_math ? GLAY_DISPLAY_INLINE_BLOCK : GLAY_DISPLAY_FLOW_ROOT;
  return GLAY_OK;
}

GLAY_Result glay__gen_math_table(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, Made * out, bool * ok,
    GLAY_Error * error) {
  const char * name = glay__gen_math_name(c, n);
  *ok = true;
  if (!name) {
    return GLAY_OK;
  }
  if (out->part == GLAY_TABLE_BOX_WRAPPER && glay__math_element(name) == GLAY_MATH_ELEMENT_TABLE) {
    out->math_table = true;
    memset(&out->math_box, 0, sizeof out->math_box);
    out->math_box.element = GLAY_MATH_ELEMENT_TABLE;
    out->math_box.kind = GLAY_MATH_BOX_OTHER;
    return readable(c, n, style, GLAY_MATH_ELEMENT_TABLE, ok, error);
  }
  out->math_cell = out->part == GLAY_TABLE_BOX_CELL && strcmp(name, "mtd") == 0;
  if (out->math_cell && gmark_css_computed_root(style, c->inl.p.text_align_all) &&
      gmark_css_computed_root(style, c->inl.p.text_align_all)->kind == GMARK_CSS_VAL_STRING) {
    return readable(c, n, style, GLAY_MATH_ELEMENT_TABLE, ok, error); /* the room of the character is of the cell's font */
  }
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
  row.decimal_point = glay__box_math(parent) ? glay__box_math(parent)->decimal_point : glay__gen_math_decimal_point_of(parent);
  if ((r = glay__gen_append_sharing(c, parent, NULL, GLAY_PSEUDO_NONE, &c->math.anonymous, (const GMARK_CSS_Computed_Style *)glay_box_style(parent),
           glay_box_style_version(parent), 0, out, error)) != GLAY_OK) {
    return r;
  }
  return glay__box_set_math(*out, &row, error);
}

GLAY_Result glay__gen_math_box(GLAY_Context * c, const Made * made, GLAY_Box * b, GLAY_Box ** in, GLAY_Error * error) {
  GLAY_BoxMath math = made->math_box;
  GLAY_Result r;
  if ((c->inl.math_extensions & GLAY_MATH_EXTENSION_ELEMENTARY) && !made->oof && glay_box_parent(b) && !made->math_cell) {
    const char * name = made->math ? glay__gen_math_name(c, glay_box_node(b)) : NULL;
    const GLAY_MathElement was = math.element;
    math.element = glay__gen_math_part(glay_box_parent(b), name, was);
    if (math.element != was) {
      math.kind = GLAY_MATH_BOX_OTHER;
    }
  }
  if ((c->inl.math_extensions & GLAY_MATH_EXTENSION_ELEMENTARY) && (made->math || made->math_table) &&
      (r = glay__gen_math_decimal_point(c, b, &math, error)) != GLAY_OK) {
    return r;
  }
  if (made->math_cell) {
    /* The cell is a box of its table's, and the formula in it is the row's. */
    return glay__gen_math_anonymous_row(c, b, in, error);
  }
  r = glay__box_set_math(b, &math, error);
  if (made->math_table) {
    return r; /* its children go into the grid */
  }
  *in = b;
  if (r == GLAY_OK && (math.element == GLAY_MATH_ELEMENT_SQRT || math.element == GLAY_MATH_ELEMENT_PADDED ||
                             math.element == GLAY_MATH_ELEMENT_ENCLOSE || math.element == GLAY_MATH_ELEMENT_STACK_CARRY)) {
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
