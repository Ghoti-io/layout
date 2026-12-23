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
 * @file limits.h
 *
 * The resource limits of a layout. Trees come from the network, so every resource a tree
 * can make large has a named limit and a distinct error, never a crash, a wrapped value or
 * a silent truncation.
 */

#ifndef GHOTI_IO_GLAY_LIMITS_H
#define GHOTI_IO_GLAY_LIMITS_H

#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Limits on what one layout may use. A field of 0 is the default; a value above the
 * field's hard maximum is ::GLAY_ERR_INVALID. A caller zero-initialises the struct and sets
 * what it wants to change.
 *
 * The defaults and maxima are chosen so that a deep or wide page of the kind real documents
 * make is far inside them and a hostile one is stopped long before memory is. They have not
 * been measured against a corpus or a fuzzer, which do not exist yet, and are revised when
 * those do; the value of a limit is not part of what a caller may depend on, but the
 * existence of each is.
 */
typedef struct GLAY_Limits {
  uint64_t max_depth;        ///< Tree depth, on the explicit stack and not the call stack. Default 2^20, hard 2^26.
  uint64_t max_boxes;        ///< Boxes generated. Default 2^24, hard 2^30.
  uint64_t max_fragments;    ///< Fragments produced. Default 2^24, hard 2^30.
  uint64_t max_text_bytes;   ///< Text bytes in one paragraph. Default 2^26, hard 2^30.
  uint64_t max_flex_items;   ///< Items in one flex container. Default 2^20, hard 2^26.
  uint64_t max_grid_tracks;  ///< Tracks in one grid axis, after repeat() expansion, and columns or rows of one frameset. Default 2^16, hard 2^24.
  uint64_t max_grid_cells;   ///< Cells in one grid. Default 2^24, hard 2^30.
  uint64_t max_table_cells;  ///< Cells in one table; also its columns, and the pieces its collapsed borders are painted in. Default 2^22, hard 2^28.
  uint64_t max_table_span;   ///< A row or column span. Default 65534 (HTML's), hard 2^24.
  uint64_t max_table_steps;  ///< Rows and columns visited for the spanning cells of one table: each different range of rows or columns that a cell spans costs its length, so a small table can ask for much. Default 2^28, hard 2^31.
  uint64_t max_math_glyphs;  ///< Glyphs one stretched operator or radical sign is drawn with, and the parts of a font's assembly for it. One that would need more is drawn with this many and is shorter than asked, as one is whose font has nothing larger. Default 2^14, hard 2^24.
  uint64_t max_floats;       ///< Floats in one formatting context. Default 2^20, hard 2^26.
  uint64_t max_shape_pixels; ///< Pixels an image in `shape-outside` is drawn with for its alpha. One whose content box holds more device px is drawn with fewer, each standing for more of it, so its outline is coarser. Default 2^24, hard 2^30.
  uint64_t max_shape_steps;  ///< The work of finding where the lines of one paragraph go that do not fit beside `shape-outside`, in parts of a shape looked at: a line is tried at each device px down. Default 2^26, hard 2^31.
  uint64_t max_float_steps;  ///< Steps taken in one layout to find where formatting context roots fit beside floats: a root moved back up by a negative margin searches past the same floats again, so a small document can ask for much. Default 2^28, hard 2^31. A box that a line grid moves once more is held to it too.
  uint64_t max_columns;      ///< Columns in a multicol container. Default 2^12, hard 2^20.
  uint64_t max_fragmentainers; ///< Fragmentainers one flow is broken into: columns, those that overflow a multicol container included, and regions. Default 2^20, hard 2^28.
  uint64_t max_pages;        ///< Pages of one document. Default 2^16, hard 2^24.
  uint64_t max_moved_boxes;  ///< Boxes one fragmentation context takes out of its flow to place in another part of a fragmentainer: footnotes, page floats and running elements together. Default 2^16, hard 2^24.
  uint64_t max_restarts;     ///< Restarts of any one algorithm that restarts (flex and grid resolution, table layout, float placement, column balancing, pages whose numbers or notes move their content, container-query restyle). Default 2^10, hard 2^20.
  uint64_t max_position_options; ///< Entries of `position-try-fallbacks` tried for one box; the rest are not (CSS Anchor Positioning 1, "Applying Position Fallback", which requires at least 5 to be, so a lower value is 5). Default 64, hard 2^16.
  uint64_t max_position_layouts; ///< Boxes with position options nested in one another lay what they hold out once for each they try, which multiplies: a box inside another with options tries none of its own, and keeps its base styles, where the product along the chain (each box's options and two) passes this. A box inside none always tries its own. Default 2^12, hard 2^31.
} GLAY_Limits;

/**
 * @brief The limits to use: every 0 field replaced by its default, every other checked
 * against its hard maximum.
 *
 * @param in The caller's limits, or NULL for all defaults.
 * @param out Receives the resolved limits; it may be the same struct as `in`. Untouched on failure.
 * @param error Receives the field named when a value is above its hard maximum, or NULL.
 * @return ::GLAY_OK, or ::GLAY_ERR_INVALID naming the field.
 */
GLAY_API GLAY_Result glay_limits_resolve(const GLAY_Limits * in, GLAY_Limits * out, GLAY_Error * error);

/** @brief The number of fields of ::GLAY_Limits, for a test that every one has a default and a maximum. */
GLAY_API unsigned glay_limits_field_count(void);

/**
 * @brief The name, default and hard maximum of field `index` of ::GLAY_Limits, in declaration order.
 *
 * @return false if `index` is not below ::glay_limits_field_count().
 */
GLAY_API bool glay_limits_field_info(unsigned index, const char ** name, uint64_t * default_value, uint64_t * hard_max);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_LIMITS_H
