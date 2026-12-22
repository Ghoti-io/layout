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
 * Tables as their files share them (design.md section 15): what box generation makes of the `display` values of a table
 * (gen_table.c) and the modes that lay the boxes out (table.c, table_wrap.c), over the arithmetic of table_grid.h,
 * table_width.h, table_height.h and table_border.h, which sees no box.
 *
 * A table is two boxes (CSS Tables 3, "Table structure"): the wrapper, which is what its parent places and holds the
 * captions, and in it the grid, whose descendants are the row groups, rows, columns and column groups. A cell is a block
 * container with an independent formatting context, a block mode's box.
 */

#ifndef GHOTI_IO_GLAY_TABLE_INTERNAL_H
#define GHOTI_IO_GLAY_TABLE_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "../core/box_table.h"
#include "flow_internal.h"
#include "table_border.h"
#include "table_grid.h"
#include "table_height.h"
#include "table_width.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The modes of a table's boxes. A layout context holds one of these. */
typedef struct GLAY_TableModes {
  GLAY_BlockModeData data; ///< What the modes point to: the properties, inline layout's data and the document's quirks.
  GLAY_BlockModeData wrapper_data;
  GLAY_Mode wrapper;       ///< The table wrapper box (table_wrap.c).
  GLAY_Mode grid;          ///< The table grid box (table.c), which lays out and places every part.
  GLAY_Mode cell;          ///< A cell: a block container with an independent formatting context, as a caption is.
  GLAY_Mode caption;
  GLAY_BlockModeData anonymous_data;
  GLAY_Mode anonymous_cell; ///< A cell no element has: none of its box properties are its style's, which is the row's around it.
  GLAY_Mode part;          ///< A row group, a row, a column group or a column, whose size and place the grid gives it.
} GLAY_TableModes;

/** Set the modes up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__table_modes_init(GLAY_TableModes * modes, const GLAY_BlockModeData * base);

/** The boxes in a table's grid, in the order they are laid out: the header group first and the footer group last. */
typedef struct GLAY_TableBoxes {
  const GLAY_Box ** columns; ///< The column boxes, and in its place each column group that holds none.
  size_t column_count;
  bool * sized;              ///< GLAY_TableColumn::sized of each: false, until the caller has read their widths.
  const GLAY_Box ** groups;  ///< The row groups, those without rows too. NULL: the rows next to each other that are in none.
  size_t group_count;
  const GLAY_Box ** rows;
  uint32_t * group_of_row;   ///< Of each row, the index of its group.
  size_t row_count;
  const GLAY_Box ** cells;   ///< Row by row.
  size_t cell_count;
} GLAY_TableBoxes;

/** List the boxes in `grid`, a box of the part ::GLAY_TABLE_BOX_GRID. ::GLAY_ERR_LIMIT for more than `max_cells`
    (GLAY_Limits::max_table_cells) cells, rows or columns. The list is good for as long as the boxes are. */
GLAY_Result glay__table_boxes(const GLAY_Allocator * allocator, const GLAY_Box * grid, uint64_t max_cells, GLAY_TableBoxes * out,
    GLAY_Error * error);
void glay__table_boxes_free(const GLAY_Allocator * allocator, GLAY_TableBoxes * boxes);

/** Their slots (glay__table_grid()): its cells, rows and column boxes are those of `boxes`, by index. */
GLAY_Result glay__table_boxes_grid(const GLAY_Allocator * allocator, const GLAY_TableBoxes * boxes, bool fixed, uint64_t max_cells,
    uint64_t max_span, GLAY_TableGrid * out, GLAY_Error * error);

/** Whether a cell holds nothing but white space that collapsed away and positioned boxes (GLAY_TableCellHeight::empty, `empty-cells`). */
bool glay__table_cell_empty(const GLAY_Box * cell);

/** The cells whose `text-align` is a string, and the axes of the columns they align in (table_character.c). Zeroed: no cell has one. */
typedef struct GLAY_TableCharacters {
  bool * asks;                 ///< By cell: whether it has a string and lies along the table's inline axis. NULL: none has.
  GLAY_CharacterSides * sides; ///< By cell, as the caller measured it.
  GLAY_CharacterSides * most;  ///< By column, from its two edges to the axis; `right` is where the axis lies.
} GLAY_TableCharacters;

/** A table's columns: its boxes, their slots and what they ask of the widths (table_columns.c). */
typedef struct GLAY_TableColumns {
  GMARK_CSS_Flow flow;            ///< The table's own, which its cells' widths are measured along.
  bool fixed;                     ///< "In fixed mode" (CSS Tables 3).
  bool percentage;                ///< The table's `width` is a percentage, or a calculation with one.
  GLAY_Unit spacing, row_spacing; ///< `border-spacing` between columns and between rows; 0 in the collapsed model.
  bool collapsed;                 ///< `border-collapse: collapse`.
  GLAY_TableCollapsed borders;    ///< In that model: the borders of its cells and its own, and the pieces to paint.
  GLAY_TableBoxes boxes;
  GLAY_TableGrid grid;
  GLAY_TableCellWidth * cells;    ///< By cell. The contents are the caller's to fill in, content box.
  GLAY_TableColumnWidth * sizes;  ///< By column box.
  GLAY_TableColumnMeasure * measures; ///< By column, as the rest.
  GLAY_Unit * widths;
  GLAY_TableTrack * tracks;
  GLAY_TableCharacters characters;
} GLAY_TableColumns;

/** List what is in the box `grid` and read all that the widths of its columns need, but the contents of the cells.
    ::GLAY_ERR_LIMIT past `max_table_cells`, `max_table_span` or `max_table_steps`. Freed with glay__table_columns_free(),
    after a failure too. */
GLAY_Result glay__table_columns_read(const GLAY_Allocator * allocator, const GLAY_FlowProps * props, const GLAY_Box * grid,
    const GMARK_CSS_Flow * flow, const GLAY_Limits * limits, GLAY_TableColumns * out, bool * clamped, GLAY_Error * error);
void glay__table_columns_free(const GLAY_Allocator * allocator, GLAY_TableColumns * columns);

/** Find the cells that align characters (GLAY_TableColumns::characters), once the table's cells and slots are known. */
GLAY_Result glay__table_characters_read(const GLAY_Allocator * allocator, const GLAY_FlowProps * props, GLAY_TableColumns * columns,
    GLAY_Error * error);
void glay__table_characters_free(const GLAY_Allocator * allocator, GLAY_TableCharacters * characters);

/** Find the axes from what the cells measured, and have the cells ask for the room that being on them takes. Twice does nothing more. */
void glay__table_characters_align(GLAY_TableColumns * columns);

/** What to give cell `cell` as GLAY_ConstraintSpace::character_axis when it is laid out. */
GLAY_CharacterAxis glay__table_character_axis(const GLAY_TableColumns * columns, size_t cell);

/** How many cells are to be measured: all, and in fixed mode, which reads no contents, none. */
size_t glay__table_columns_measured(const GLAY_TableColumns * columns);

/** The table's own intrinsic sizes, `edges` (its padding and borders) included, once its cells are measured. */
GLAY_Result glay__table_columns_intrinsic(const GLAY_Allocator * allocator, GLAY_TableColumns * columns, GLAY_Unit edges,
    GLAY_TableIntrinsic * out, GLAY_Error * error);

/** The columns' widths and places in a grid whose content box is `width` wide and begins at `start`. */
GLAY_Result glay__table_columns_place(const GLAY_Allocator * allocator, GLAY_TableColumns * columns, GLAY_Unit width,
    GLAY_Unit start, GLAY_Error * error);

/** A `width` or a `height`, or a min or max of them, of a cell, a column, a row or a group of either, as a table reads it
    (table_columns.c). A length is as it is specified, whatever `box-sizing` says. */
GLAY_Result glay__table_read_value(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, GLAY_TableHeight * out,
    bool * clamped, GLAY_Error * error);

/** Where a cell has its content: by its `align-content`, or by its `vertical-align` where that is `normal` or `last baseline`
    (both browsers; Firefox knows no other in a cell). `*safety` is GLAY_ALIGN_SAFE but where `align-content` says otherwise. */
GLAY_TableCellAlign glay__table_cell_align(const GLAY_FlowProps * props, const GLAY_Box * cell, GLAY_AlignSafety * safety);

/** Give the fragment being made for `box`, a part of a table or its wrapper, its transform and perspective, whose reference
    box is the whole of it: none of them has padding or borders. */
GLAY_Result glay__table_set_transforms(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize size, GLAY_FragmentBuilder * builder, bool * clamped, GLAY_Error * error);

/** Resolve the borders of a table in the collapsed model into `columns->borders`, once its boxes and slots are known
    (table_border_boxes.c). ::GLAY_ERR_LIMIT for more pieces than `max_table_cells`. */
GLAY_Result glay__table_borders_read(const GLAY_Allocator * allocator, const GLAY_FlowProps * props, const GLAY_Box * grid,
    const GLAY_Limits * limits, GLAY_TableColumns * columns, bool * clamped, GLAY_Error * error);

/** What to give cell `cell` as GLAY_ConstraintSpace::cell_borders, measured or laid out. */
GLAY_CellBorders glay__table_cell_borders(const GLAY_TableColumns * columns, size_t cell);

/** In the collapsed model, put the table's halves of its edges in the place of its style's borders, and no padding. */
void glay__table_take_edges(const GLAY_TableColumns * columns, GLAY_Edges * padding, GLAY_Edges * border);

/** Rows that lie one at the other in a fragment of a table: those from `from` to `to`, the first of them at `rows[0]`; where there are
    none, line `from` is at `start`. */
typedef struct GLAY_TableBand {
  uint32_t from, to;
  const GLAY_TableTrack * rows;
  GLAY_Unit start;
  bool begun, goes_on;          /**< Of its first row some is in an earlier fragment; of its last, some is for a later one: no line is there. */
  bool cut_before, cut_after;   /**< The table is broken there: only the half of the line that is on this side is drawn. */
} GLAY_TableBand;

/** The record of a table in the collapsed model for a fragment of its grid (glay__fragment_builder_set_table(), which takes it),
    once its columns are placed and its rows are in `bands`, in the grid's border box; NULL in the separated model. */
GLAY_Result glay__table_record(const GLAY_Allocator * allocator, const GLAY_TableColumns * columns, const GLAY_Box * grid,
    const GLAY_TableBand * bands, size_t band_count, GLAY_FragmentTable ** out, bool * clamped, GLAY_Error * error);

/** The wrapper's step (table_wrap.c). */
GLAY_Result glay__table_wrap_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_INTERNAL_H
