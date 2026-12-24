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
 * What is in a fragment box whose contents have other styles there than their elements have (gen_style.c; CSS Overflow 5, "Styling inside
 * fragments"; design.md section 21).
 */

#ifndef GHOTI_IO_GLAY_GEN_WITHIN_H
#define GHOTI_IO_GLAY_GEN_WITHIN_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

struct GLAY_Context;

/** One fragment box as what styles are asked for in: GLAY_Context::within while the boxes in it are made. The context's regions hold all. */
typedef struct GLAY_GenWithin GLAY_GenWithin;

/** Box `number` of `element`, whose style is `box`, inside what the context is within now; 0: `box` is the element's own style, and no rule
    for what is in a box of it applies. */
GLAY_Result glay__gen_within_make(struct GLAY_Context * c, GLAY_Node element, uint64_t number, const GMARK_CSS_Computed_Style * box, GLAY_GenWithin ** out,
    GLAY_Error * error);
uint64_t glay__gen_within_number(const GLAY_GenWithin * within);
const GMARK_CSS_Computed_Style * glay__gen_within_box(const GLAY_GenWithin * within);
/** All from `within` on. */
void glay__gen_within_free(const GLAY_Allocator * allocator, GLAY_GenWithin * within);

/** Whether what is directly in box `a` of an element, its text included, has the styles it has in box `b`. With the same rules for what is in
    both, what is in that again then has them too. */
GLAY_Result glay__gen_within_same(struct GLAY_Context * c, GLAY_GenWithin * a, GLAY_GenWithin * b, bool * same, GLAY_Error * error);

/** What the content of the flow that `box` is in is within; NULL where its nodes have their own styles. The boxes are made. */
GLAY_GenWithin * glay__gen_within_of(const struct GLAY_Context * c, const GLAY_Box * box);

/** The style of fragment box `number` of `element`, where the element is, and whether some rule is for what is in it (`fragment_style`). */
GLAY_Result glay__gen_fragment_style(struct GLAY_Context * c, GLAY_Node element, uint64_t number, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    bool * inside, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GEN_WITHIN_H
