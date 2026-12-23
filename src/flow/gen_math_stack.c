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
 * Box generation for the elementary math of MathML 4 (gen_internal.h; design.md, section 20): which boxes in an `mstack` are parts
 * of it, and the digits of its numbers.
 */

#include <ghoti.io/layout/macros.h>

#include "../math/longdiv_internal.h"
#include "gen_internal.h"

#include <ghoti.io/unicode/break.h>

static bool white(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* What is in a row and is no cell of it. */
static GLAY_MathElement cell_part(const char * name, GLAY_MathElement element) {
  return strcmp(name, "mstyle") == 0 ? GLAY_MATH_ELEMENT_STACK_STYLE
      : strcmp(name, "mn") == 0      ? GLAY_MATH_ELEMENT_STACK_NUMBER
                                     : element;
}

GLAY_MathElement glay__gen_math_part(const GLAY_Box * parent, const char * name, GLAY_MathElement element) {
  static const struct {
    const char * name;
    GLAY_MathElement element;
  } rows[] = {{"msgroup", GLAY_MATH_ELEMENT_STACK_GROUP}, {"msrow", GLAY_MATH_ELEMENT_STACK_ROW},
      {"mscarries", GLAY_MATH_ELEMENT_STACK_CARRIES}, {"msline", GLAY_MATH_ELEMENT_STACK_LINE}};
  GLAY_BoxMath * in = glay__box_math(parent);
  if (!in || !name) {
    return element;
  }
  if (in->element == GLAY_MATH_ELEMENT_LONG_DIVISION && in->children < 2 && !(in->children++ && in->result_over)) {
    return element; /* the divisor; and the result, where it is no row */
  }
  switch (in->element) {
  case GLAY_MATH_ELEMENT_STACK:
  case GLAY_MATH_ELEMENT_LONG_DIVISION:
  case GLAY_MATH_ELEMENT_STACK_GROUP:
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
      if (strcmp(name, rows[i].name) == 0) {
        return rows[i].element;
      }
    }
    return cell_part(name, element); /* any other is "treated as if implicitly surrounded by msrow" */
  case GLAY_MATH_ELEMENT_STACK_ROW:
  case GLAY_MATH_ELEMENT_STACK_STYLE:
    return cell_part(name, element);
  case GLAY_MATH_ELEMENT_STACK_CARRIES:
    if (strcmp(name, "mscarry") == 0) {
      return GLAY_MATH_ELEMENT_STACK_CARRY;
    }
    break;
  default: break;
  }
  return element;
}

const GLAY_Box * glay__gen_math_decimal_point_of(const GLAY_Box * parent) {
  while (parent && !glay__box_math(parent) && glay__box_table(parent)) {
    parent = glay_box_parent(parent);
  }
  return parent && glay__box_math(parent) ? glay__box_math(parent)->decimal_point : NULL;
}

GLAY_Result glay__gen_math_decimal_point(GLAY_Context * c, const GLAY_Box * b, GLAY_BoxMath * math, GLAY_Error * error) {
  const char * name = glay__gen_math_name(c, glay_box_node(b)), * value = NULL;
  size_t length = 0;
  GLAY_Result r = GLAY_OK;
  math->decimal_point = math->formula ? NULL : glay__gen_math_decimal_point_of(glay_box_parent(b));
  if (name && strcmp(name, "mstyle") == 0 && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_MATH_ATTRIBUTE) &&
      (r = c->tree->math_attribute(c->tree->user, glay_box_node(b), "decimalpoint", &value, &length, error)) == GLAY_OK && value) {
    math->decimal_point = b;
  }
  return r;
}

GLAY_Result glay__gen_math_division(GLAY_Context * c, GLAY_Node n, GLAY_BoxMath * math, GLAY_Error * error) {
  const char * value = NULL;
  size_t length = 0;
  GLAY_Result r = GLAY_OK;
  if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_MATH_ATTRIBUTE)) {
    r = c->tree->math_attribute(c->tree->user, n, "longdivstyle", &value, &length, error);
  }
  math->result_over = glay__math_division_over(glay__math_division_style(value ? value : "", length));
  return r;
}

bool glay__gen_math_line(const GLAY_Box * b) {
  const GLAY_BoxMath * math = glay__box_math(b);
  return math && math->element == GLAY_MATH_ELEMENT_STACK_LINE;
}

bool glay__gen_math_number(const GLAY_Box * b) {
  const GLAY_BoxMath * math = b ? glay__box_math(b) : NULL;
  return math && math->element == GLAY_MATH_ELEMENT_STACK_NUMBER;
}

GLAY_Result glay__gen_math_digits(GLAY_Context * c, GLAY_Box * b, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  GUNI_BreakIter it;
  GLAY_BoxMath token;
  size_t at = 0, end;
  memset(&token, 0, sizeof token);
  token.element = GLAY_MATH_ELEMENT_TOKEN;
  token.kind = GLAY_MATH_BOX_OTHER;
  guni_break_iter_init(&it, NULL, s, len);
  for (; at < len && guni_break_iter_next(&it, &end); at = end) {
    GLAY_Box * digit = NULL, * text = NULL;
    GLAY_Result r;
    if (end <= at || white(s[at])) {
      continue; /* (the boundary before the text; and "\r\n", which is one cluster) */
    }
    if ((r = glay__gen_append_sharing(c, b, NULL, GLAY_PSEUDO_NONE, &c->math.anonymous, style, glay_box_style_version(b), 0, &digit, error)) !=
            GLAY_OK ||
        (r = glay__box_set_math(digit, &token, error)) != GLAY_OK ||
        (r = glay__gen_append_sharing(c, digit, n, GLAY_PSEUDO_NONE, &c->inl.text_mode, style, glay_box_style_version(b), version, &text,
             error)) != GLAY_OK ||
        (r = glay__box_set_text(text, s + at, end - at, error)) != GLAY_OK) {
      return r;
    }
    glay__gen_text_source(c, text, s + at, end - at);
  }
  return GLAY_OK;
}
