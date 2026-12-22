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
 * or its parts. Not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"

#include <ghoti.io/markup/tree/tree_document.h>

const char * glay__gen_math_name(const GLAY_Context * c, GLAY_Node n) {
  const char * ns = NULL, * name;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ELEMENT_NAME) || !(name = c->tree->element_name(c->tree->user, n, &ns)) ||
      !ns || strcmp(ns, GMARK_TREE_NS_MATHML) != 0) {
    return NULL;
  }
  return name;
}

GLAY_Result glay__gen_math(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GLAY_DisplayRead * display,
    GLAY_Error * error) {
  /* An element another slice than the row's lays out. */
  static const struct {
    GLAY_MathElement element;
    const char * feature;
    const char * step;
  } later[] = {
      {GLAY_MATH_ELEMENT_OPERATOR, "MathML mo", "8.8"},
      {GLAY_MATH_ELEMENT_SPACE, "MathML mspace", "8.9"},
      {GLAY_MATH_ELEMENT_PADDED, "MathML mpadded", "8.9"},
      {GLAY_MATH_ELEMENT_FRACTION, "MathML mfrac", "8.9"},
      {GLAY_MATH_ELEMENT_SQRT, "MathML msqrt", "8.9"},
      {GLAY_MATH_ELEMENT_ROOT, "MathML mroot", "8.9"},
      {GLAY_MATH_ELEMENT_SUB, "MathML msub", "8.10"},
      {GLAY_MATH_ELEMENT_SUP, "MathML msup", "8.10"},
      {GLAY_MATH_ELEMENT_SUBSUP, "MathML msubsup", "8.10"},
      {GLAY_MATH_ELEMENT_UNDER, "MathML munder", "8.10"},
      {GLAY_MATH_ELEMENT_OVER, "MathML mover", "8.10"},
      {GLAY_MATH_ELEMENT_UNDEROVER, "MathML munderover", "8.10"},
      {GLAY_MATH_ELEMENT_MULTISCRIPTS, "MathML mmultiscripts", "8.10"},
      {GLAY_MATH_ELEMENT_TABLE, "a table of MathML", "8.12"},
  };
  const char * name = pseudo == GLAY_PSEUDO_NONE ? glay__gen_math_name(c, n) : NULL;
  if (display->table != GLAY_TABLE_ROLE_NONE) {
    /* `mtable`, `mtr` and `mtd`, or another element an author's `display` makes one. A table of CSS would lose the row in
       each cell and the math axis. */
    return glay__gen_refuse(c, n, pseudo, "a table of MathML", "8.12", error);
  }
  if (name) {
    GLAY_MathElement element = glay__math_element(name);
    for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
      if (later[i].element == element) {
        return glay__gen_refuse(c, n, pseudo, later[i].feature, later[i].step, error);
      }
    }
  }
  return glay__gen_refuse(c, n, pseudo, display->feature, display->step, error);
}
