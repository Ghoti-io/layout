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
 * @file fragment_index.h
 *
 * The fragments of a box that was divided between fragmentainers, found from each other: which of how many a fragment is, how much of
 * the box came before it, how large the whole box is, and on which sides the box goes on. That is what a painter needs for a border or a
 * background that belongs to the whole box, and a caller that asks for every rectangle of a box.
 *
 * A fragment knows of the ones before it only how much of the box they hold (glay_fragment_consumed_block_size()), and nothing of those
 * after it. The index reads a finished layout once.
 */

#ifndef GHOTI_IO_GLAY_FRAGMENT_INDEX_H
#define GHOTI_IO_GLAY_FRAGMENT_INDEX_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Where a fragment is in its box.
 *
 * The box is its fragments put together again, without the gaps between the fragmentainers (CSS Fragmentation 3, 5.4). A box that goes on
 * fills the rest of the fragmentainer it leaves (5.1), and that room is a part of it. Only fragments in the layout count: where a clamp or
 * a last region left the rest out, or it is not shown, the last one here has `end_broken`. The pages of a document are a layout each: an index
 * of one of them has only what is on that page, `before` and `whole` too, and glay_fragment_index_create_pages() makes that of them all.
 *
 * Block sizes are of border boxes, in the box's own writing mode.
 */
typedef struct GLAY_FragmentIndexEntry {
  const GLAY_Fragment * fragment;
  const GLAY_Box * box;
  /** @brief The fragment around it that is a fragmentainer, the innermost one: the column it is in, or the page (its page box's fragment).
   * NULL where none is. */
  const GLAY_Fragment * fragmentainer;
  size_t index;       ///< Which of the box's fragments it is, from 0.
  size_t count;       ///< How many the box has; those of other copies and the `past` ones are not counted.
  GLAY_Unit before;   ///< The block size of those before it.
  GLAY_Unit whole;    ///< The block size of all of them.
  bool start_broken;  ///< The box did not begin here: its block-start side is where it was divided.
  bool end_broken;    ///< The box goes on after it: its block-end side is where it was divided.
  /** @brief Which repeated place it is in (a table's header or footer in a later fragmentainer), as ::GLAY_PaintItem::copy numbers them, from
   * 1; 0 for the box itself. Each copy of a box is counted by itself: a repeated header is 0 of 1, whole, with no side broken. */
  size_t copy;
  /** @brief The box had ended before it. It is 0 high and only holds what overflows the box, and nothing of the box itself is drawn in it.
   * `index` is `count`, `before` is `whole`, and both sides are broken. */
  bool past;
} GLAY_FragmentIndexEntry;

/** @brief The divided boxes of a layout; glay_fragment_index_destroy() frees it. */
typedef struct GLAY_FragmentIndex GLAY_FragmentIndex;

/**
 * @brief Read a layout's fragments.
 *
 * Linear in the fragments. The index holds a reference to them, and the boxes it names are valid for as long as the result's are. It never
 * changes, so any number of threads may read it.
 *
 * @param allocator The allocator; NULL for the default.
 * @param result The layout: a whole one, and not a fragmentainer that is still to be laid out again.
 * @param out Receives the index, NULL on failure.
 * @param error Receives the failure; may be NULL.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a NULL argument) or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_fragment_index_create(const GLAY_Allocator * allocator, const GLAY_LayoutResult * result,
    GLAY_FragmentIndex ** out, GLAY_Error * error);

/**
 * @brief Read the pages of a document as one layout, in which its boxes are divided between the pages.
 *
 * As glay_fragment_index_create(), which it is with one result. The repeated places of all pages are numbered in one row, so `copy` is not
 * the ::GLAY_PaintItem::copy of a page's own paint list.
 *
 * @param allocator The allocator; NULL for the default.
 * @param results The results of glay_context_layout_page(), one a page, in order and without a gap; a reference is held to the fragments of each.
 * @param count How many; at least 1.
 * @param out Receives the index, NULL on failure.
 * @param error Receives the failure; may be NULL.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a NULL argument or result, or none) or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_fragment_index_create_pages(const GLAY_Allocator * allocator, const GLAY_LayoutResult * const * results, size_t count,
    GLAY_FragmentIndex ** out, GLAY_Error * error);

/**
 * @name The pages of a document, without holding them
 *
 * A box that pages divide is drawn by all of its fragments, and what is on one page may reach onto another. A caller that does not keep
 * every page at once lays the pages twice: in the first pass each page is added to a ledger and released; in the second each page is laid
 * out again, the same way, compared with the ledger, and painted with the pages that glay_page_ledger_needs() names beside it
 * (glay_context_paint_list_recorded(), glay_fragment_index_create_recorded()). The ledger keeps a record of each fragment, and a copy
 * without children of those that are the first or the last of a box that may be divided (glay_fragment_edge_copy()).
 * @{
 */

/** @brief What one pass over a document's pages found. */
typedef struct GLAY_PageLedger GLAY_PageLedger;

/** @brief An empty ledger. ::GLAY_OK, ::GLAY_ERR_INVALID (no `out`) or ::GLAY_ERR_OOM. */
GLAY_API GLAY_Result glay_page_ledger_create(const GLAY_Allocator * allocator, GLAY_PageLedger ** out, GLAY_Error * error);

/** @brief Free a ledger. NULL is allowed. */
GLAY_API void glay_page_ledger_destroy(GLAY_PageLedger * ledger);

/**
 * @brief Record the next page. The pages of a document are added in order, from its first to its last, and the ledger keeps no
 * reference to the result. Where the pages were not settled (glay_context_pages_settled()), start a new ledger for the next pass.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a NULL argument; a result that is no page) or ::GLAY_ERR_OOM, after which the ledger is good
 *   only for glay_page_ledger_destroy().
 */
GLAY_API GLAY_Result glay_page_ledger_add(GLAY_PageLedger * ledger, const GLAY_LayoutResult * result, GLAY_Error * error);

/** @brief The pages recorded; 0 for NULL. */
GLAY_API size_t glay_page_ledger_count(const GLAY_PageLedger * ledger);

/**
 * @brief Whether `result` is page `index` (from 0) as it was recorded: the same fragments of the same elements, of the same sizes, at the
 * same places, divided the same way.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (a NULL argument, an index past the end, or a page that is not as recorded).
 */
GLAY_API GLAY_Result glay_page_ledger_check(const GLAY_PageLedger * ledger, size_t index, const GLAY_LayoutResult * result, GLAY_Error * error);

/** @brief Whether page `index` cannot be painted without page `other`: its own, and each that has something on it or lends it something. */
GLAY_API bool glay_page_ledger_needs(const GLAY_PageLedger * ledger, size_t index, size_t other);

/**
 * @brief glay_fragment_index_create_pages() of all the recorded pages, of which only some are at hand.
 *
 * It answers for the fragments of the pages given. Of a box with a fragment on one of them it lists every fragment; one on a page not
 * given is the recorded copy where it is the box's first or last, and NULL where it is neither.
 *
 * @param pages As many as glay_page_ledger_count(): the result of each page at hand at its place, and NULL for the others. Each one given
 *   has passed glay_page_ledger_check(). The recorded copies are the ledger's, so the index is good only while the ledger is.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a NULL argument; a page that is not as recorded; a first or last fragment that is on a page
 *   not given and was not recorded) or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_fragment_index_create_recorded(const GLAY_Allocator * allocator, const GLAY_PageLedger * ledger,
    const GLAY_LayoutResult * const * pages, GLAY_FragmentIndex ** out, GLAY_Error * error);

/** @} */

/** @brief Free an index. NULL is allowed. */
GLAY_API void glay_fragment_index_destroy(GLAY_FragmentIndex * index);

/**
 * @brief Where `fragment`, one of the layout's, is in its box.
 *
 * Every fragment of a box has an answer: one of a box that was not divided is 0 of 1, of its own size, with no side broken and no
 * fragmentainer named. One that is at several places, as what is *in* a
 * repeated header may be, is the same in each of them, and `copy` is the first's; it is 0 for a box that is not listed.
 *
 * An inline box is divided between lines, which is not looked at: each of its fragments is found as that of a whole box.
 *
 * @return False, and `*out` zeroed, for a NULL argument or a fragment of no box (a line's).
 */
GLAY_API bool glay_fragment_index_find(const GLAY_FragmentIndex * index, const GLAY_Fragment * fragment, GLAY_FragmentIndexEntry * out);

/**
 * @brief How many fragments `box` has in the layout, those of its copies and the `past` ones with them. 0 for a box that was not divided and is not
 * repeated: it has one fragment, or none.
 */
GLAY_API size_t glay_fragment_index_count(const GLAY_FragmentIndex * index, const GLAY_Box * box);

/** @brief Fragment `at` of the glay_fragment_index_count() ones, in the order they were laid out. NULL past the end; valid while the index is. */
GLAY_API const GLAY_FragmentIndexEntry * glay_fragment_index_at(const GLAY_FragmentIndex * index, const GLAY_Box * box, size_t at);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FRAGMENT_INDEX_H
