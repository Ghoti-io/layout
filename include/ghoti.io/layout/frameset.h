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
 * What the fragment of a `frameset` records of its grid (HTML, Rendering, "Frames and framesets"), for a painter to draw
 * the borders of its frames with, in device px as every length of a fragment. The frames, and the framesets nested in it, are its children.
 */

#ifndef GHOTI_IO_GLAY_FRAMESET_H
#define GHOTI_IO_GLAY_FRAMESET_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A column or a row of a frameset's grid. */
typedef struct GLAY_FramesetSpan {
  GLAY_Unit start; ///< From the left or the top of the frameset's border box.
  GLAY_Unit size;  ///< Never negative; zero for one the list gives nothing.
} GLAY_FramesetSpan;

/**
 * @brief The grid of a frameset. Everything it points to is the fragment's.
 *
 * Child `i` of the fragment is in row `i / column_count` and column `i % column_count`, and fills that cell. There may be
 * fewer children than cells: the last cells are then empty. The space of a border lies between two columns or two rows and
 * nowhere else: there is none at the outer edges, and what a list leaves of the box after its last column or row is empty
 * too, and no border.
 */
typedef struct GLAY_FragmentFrameset {
  const GLAY_FramesetSpan * columns; ///< From left to right, whatever the writing mode.
  size_t column_count;               ///< At least 1.
  const GLAY_FramesetSpan * rows;    ///< From top to bottom.
  size_t row_count;                  ///< At least 1.
  /** The width of the space between two columns or rows; zero where the frameset has no border. */
  GLAY_Unit border_width;
} GLAY_FragmentFrameset;

/** @brief The grid of `fragment`; NULL where it is not a frameset's. Valid while the fragment is. */
GLAY_API const GLAY_FragmentFrameset * glay_fragment_frameset(const GLAY_Fragment * fragment);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FRAMESET_H
