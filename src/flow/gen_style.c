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
 * The styles that boxes are made with. What asks the styled tree for one asks here (tools/check-styles.sh), so that there is one place
 * that says which style a node has where its boxes are.
 */

#include "gen_internal.h"

#include <ghoti.io/layout/macros.h>

GLAY_Result glay__gen_style(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    GLAY_Error * error) {
  return c->tree->style(c->tree->user, node, pseudo, out, version, error);
}

GLAY_Result glay__gen_parented_style(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  uint64_t v = 0;
  GLAY_Result r;
  *out = NULL;
  if ((r = c->tree->style_with_parents(c->tree->user, node, pseudo, parent, first_line_parent, out, &v, error)) != GLAY_OK) {
    return r;
  }
  if (!*out) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The styled tree gave no style made from parents to a box it styles", "style_with_parents");
  }
  c->parented = true;
  return GLAY_OK;
}
