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
 * Framesets (frameset.c; HTML, "Frames and framesets"): a grid of frames from the attributes the tree reports
 * (::GLAY_HtmlRendering).
 */

#ifndef GHOTI_IO_GLAY_FRAMESET_INTERNAL_H
#define GHOTI_IO_GLAY_FRAMESET_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The modes of a `frameset`, of a `frame` in one, and of the anonymous block box a frameset that is in no other is in. A layout
    context holds one of these. */
typedef struct GLAY_FramesetModes {
  GLAY_BlockModeData data;
  GLAY_Mode holder;
  GLAY_Mode frameset;
  GLAY_Mode frame;
  GLAY_Mode root; /**< A frameset that is the root element: of the viewport's size, which nothing gives it. */
} GLAY_FramesetModes;

/** Set the modes up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__frameset_modes_init(GLAY_FramesetModes * modes, const GLAY_BlockModeData * base);

/** Whether `mode` is a `frame`'s in a frameset, whose box has a paint item for the document it shows. */
bool glay__frameset_frame(const GLAY_Mode * mode);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FRAMESET_INTERNAL_H
