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
 * What the box tree keeps for the run and the layout context, and no caller sees: each box's last
 * layout result and its last measure results (design.md §4), and the counts a context reports.
 *
 * A tree caches only when the context that owns it says so. The run answers a layout request from a
 * box's cached result when that result admits the request's space, and stores every layout a mode
 * computes; a measure request likewise, from the box's measure results. The context drops a box's
 * results, and its ancestors', when the caller reports a change that reaches the box. A tree made through box.h alone never caches, so a test that steps modes by
 * hand sees every step.
 */

#ifndef GHOTI_IO_GLAY_BOX_INTERNAL_H
#define GHOTI_IO_GLAY_BOX_INTERNAL_H

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stdint.h>

/** What a caching tree's run did. */
typedef struct GLAY_BoxCounts {
  uint64_t layouts;      /* layouts a mode computed */
  uint64_t hits;         /* layouts answered from the cache */
  uint64_t measures;     /* measures a mode computed */
  uint64_t measure_hits; /* measures answered from the cache */
} GLAY_BoxCounts;

/* How many measure results a box keeps. */
#define GLAY_MEASURE_SLOTS 2

void glay__box_tree_set_caching(GLAY_BoxTree * tree, bool caching);
/* The box's cached layout result, or NULL (always NULL when the tree does not cache). Borrowed. */
GLAY_LayoutResult * glay__box_cached(const GLAY_Box * box);
/* Keep `result` (a reference is taken) as the box's cached result, when the tree caches. */
void glay__box_cache_store(const GLAY_Box * box, GLAY_LayoutResult * result);
/* A measure result of the box's that admits `space`, or NULL (always NULL when the tree does not cache). Borrowed. */
GLAY_MeasureResult * glay__box_measure_cached(const GLAY_Box * box, const GLAY_ConstraintSpace * space);
/* Keep `result` (a reference is taken) among the box's measure results, when the tree caches. */
void glay__box_measure_store(const GLAY_Box * box, GLAY_MeasureResult * result);
/* Drop the cached layout and measure results of `box` and of every ancestor. */
void glay__box_cache_drop_up(GLAY_Box * box);
/* Replace a box's style in place (a style change that generates the same boxes). */
void glay__box_set_style(GLAY_Box * box, const void * style, uint64_t style_version);
/* Set a box's generated text (box.h, glay_box_text()) to a copy of `length` bytes. ::GLAY_ERR_OOM leaves it as it was. */
GLAY_Result glay__box_set_text(GLAY_Box * box, const char * utf8, size_t length, GLAY_Error * error);
GLAY_BoxCounts * glay__box_tree_counts(const GLAY_BoxTree * tree);
GLAY_BoxTree * glay__box_tree(const GLAY_Box * box);

#endif // GHOTI_IO_GLAY_BOX_INTERNAL_H
