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
 * Footnotes at the foot of a column (`float-reference: column`; page_notes.c, design.md section 18): what a multi-column container asks of
 * the page being laid out, and what it gets for one of its columns.
 */

#ifndef GHOTI_IO_GLAY_COLUMN_NOTES_H
#define GHOTI_IO_GLAY_COLUMN_NOTES_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The boxes of the footnotes of some column, kept while the document's boxes are. */
struct GLAY_ColumnGroup;

/** A layout context's, which its multi-column containers ask. */
typedef struct GLAY_ColumnNoteHook {
  GLAY_Context * c;
  const GLAY_Environment * env;                /**< NULL while no page area is being laid out, */
  const GMARK_CSS_Computed_Style * page;       /**< the page's style then, */
  GLAY_Unit page_width, page_height;           /**< and the size of its page area. */
  bool used;                                   /**< A column of it has a footnote. */
  struct GLAY_ColumnGroup * groups;
  size_t group_count, group_cap;
  struct GLAY_ColumnOut * outs;                /**< What columns left for the next page. */
  size_t out_count, out_cap;
  GLAY_BoxTree ** areas;                       /**< The boxes of footnote areas, the last of them that of page `area_page`. */
  size_t area_count, area_cap;
  uint32_t area_page;
} GLAY_ColumnNoteHook;

/** What footnotes are not at their end, or have not begun (page_notes.c): they go on at the foot of the next column, and from the last one at the next page's. */
typedef struct GLAY_ColumnRest {
  GLAY_Context * c;
  struct GLAY_NoteRest * parts;
  size_t count;
} GLAY_ColumnRest;

/** The footnotes of one column. */
typedef struct GLAY_ColumnNotes {
  size_t * names;                  /**< Which, in the context's `page_names`. */
  size_t count;
  GLAY_ColumnRest rest;            /**< What of them and of those before goes on. */
  GLAY_Fragment * area;            /**< The footnote area, */
  GLAY_LogicalOffset at;           /**< its place from where the column begins, */
  GLAY_Unit extent;                /**< what its margin box takes of the column's height, */
  bool top;                        /**< and whether it is at the column's top, the column being under it. */
  GLAY_Unit needs;                 /**< Where a footnote has no room in the column: how high that would have to be; else 0. */
  GLAY_LayoutRefusal * refusals;   /**< What was refused in them. */
  size_t refusal_count, refusal_cap;
} GLAY_ColumnNotes;

/**
 * The footnotes of `column`, a fragment of the column flow `flow` laid out in `room` of the column's `height` (`limited`: it has one), but those of
 * `taken`. `*next` below `room`: they do not fit, and the column is to be laid out in that; else `*out` has them. `left` (NULL: nothing) is what the
 * column before left, which is first in the area. `divides`: what has no room in the column is divided, and `out->rest` has what goes on; without it
 * `out->needs` says what the column lacks, for a height that is being tried. `column` NULL: a column that holds footnotes alone.
 */
GLAY_Result glay__column_notes(GLAY_ColumnNoteHook * hook, const GLAY_Box * flow, const GLAY_Fragment * column, GLAY_Unit width, GLAY_Unit height, bool limited,
    bool divides, const GLAY_ColumnRest * left, GLAY_Unit room, const size_t * taken, size_t taken_count, GLAY_ColumnNotes * out, GLAY_Unit * next, bool * clamped,
    GLAY_Error * error);
void glay__column_rest_clear(GLAY_ColumnRest * rest);
/** What `from` has, moved to `to`, which is cleared first. */
void glay__column_rest_move(GLAY_ColumnRest * to, GLAY_ColumnRest * from);
/** The columns are done with: `rest`, which is emptied, goes on at the next page; `in` is the last column's fragment of the flow. */
GLAY_Result glay__column_rest_out(GLAY_ColumnNoteHook * hook, const GLAY_Fragment * in, GLAY_ColumnRest * rest, GLAY_Error * error);
void glay__column_notes_clear(const GLAY_Allocator * a, GLAY_ColumnNotes * notes);
/** Let go of the boxes the hook keeps: the document's are made again. */
void glay__column_notes_free(GLAY_ColumnNoteHook * hook);

#ifdef __cplusplus
}
#endif

#endif
