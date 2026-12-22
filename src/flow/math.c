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
 * The modes of a formula's boxes, and the row (math_internal.h). The row is not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "math_internal.h"

static GLAY_Result row_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a row of a formula", "8.7");
}

void glay__math_modes_init(GLAY_MathModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->row = (GLAY_Mode){.name = "math row", .step = row_step, .ctx = &modes->data};
  modes->token = (GLAY_Mode){.name = "math token", .step = glay__math_token_step, .ctx = &modes->data};
  modes->op = (GLAY_Mode){.name = "math operator", .step = glay__math_operator_step, .ctx = &modes->data};
  modes->space = (GLAY_Mode){.name = "math space", .step = glay__math_space_step, .ctx = &modes->data};
  modes->fraction = (GLAY_Mode){.name = "math fraction", .step = glay__math_fraction_step, .ctx = &modes->data};
  modes->radical = (GLAY_Mode){.name = "math radical", .step = glay__math_radical_step, .ctx = &modes->data};
  modes->scripts = (GLAY_Mode){.name = "math scripts", .step = glay__math_scripts_step, .ctx = &modes->data};
  modes->table = (GLAY_Mode){.name = "math table", .step = glay__math_table_step, .ctx = &modes->data};
}

GLAY_MathElement glay__math_element(const char * name) {
  static const struct {
    const char * name;
    GLAY_MathElement element;
  } elements[] = {
      {"mi", GLAY_MATH_ELEMENT_TOKEN},
      {"mn", GLAY_MATH_ELEMENT_TOKEN},
      {"ms", GLAY_MATH_ELEMENT_TOKEN},
      {"mtext", GLAY_MATH_ELEMENT_TOKEN},
      {"mo", GLAY_MATH_ELEMENT_OPERATOR},
      {"mspace", GLAY_MATH_ELEMENT_SPACE},
      {"mpadded", GLAY_MATH_ELEMENT_PADDED},
      {"mfrac", GLAY_MATH_ELEMENT_FRACTION},
      {"msqrt", GLAY_MATH_ELEMENT_SQRT},
      {"mroot", GLAY_MATH_ELEMENT_ROOT},
      {"msub", GLAY_MATH_ELEMENT_SUB},
      {"msup", GLAY_MATH_ELEMENT_SUP},
      {"msubsup", GLAY_MATH_ELEMENT_SUBSUP},
      {"munder", GLAY_MATH_ELEMENT_UNDER},
      {"mover", GLAY_MATH_ELEMENT_OVER},
      {"munderover", GLAY_MATH_ELEMENT_UNDEROVER},
      {"mmultiscripts", GLAY_MATH_ELEMENT_MULTISCRIPTS},
      {"mtable", GLAY_MATH_ELEMENT_TABLE},
  };
  for (size_t i = 0; i < sizeof elements / sizeof elements[0]; i++) {
    if (!strcmp(elements[i].name, name)) {
      return elements[i].element;
    }
  }
  return GLAY_MATH_ELEMENT_ROW;
}

bool glay__math_style_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->math_style), "compact");
}

bool glay__math_shift_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->math_shift), "compact");
}
