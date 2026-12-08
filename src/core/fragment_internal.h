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
 * What a mode keeps reachable from a fragment it made, and nobody outside reads: inline layout's line fragments hold
 * the laid-out paragraph whose glyphs they place (design.md §12). Not public, so the fragment's interface does not
 * promise it.
 */

#ifndef GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H
#define GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

/* Give the fragment being built `attachment`, which `release` is called on once, when the fragment is freed (or the
   builder discarded). One reference moves to the builder. A second call releases the first. */
void glay__fragment_builder_attach(GLAY_FragmentBuilder * builder, void * attachment, void (*release)(void * attachment));

/* The fragment's attachment, or NULL. */
const void * glay__fragment_attachment(const GLAY_Fragment * fragment);

/* What a child fragment placed at `at` in a parent of logical size `parent` laid out in `flow` adds to the parent's
   scrollable overflow (CSS Overflow 3, 2.2), in the parent's logical axes: a scroll container's border box (what
   overflows it is inside its scrolling area), any other fragment's own overflow rectangle (its border box and what its
   content adds, cut at its overflow clip edge where it clips). */
GLAY_LogicalRect glay__fragment_contribution(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize parent, bool * clamped);

/* `acc` grown to hold `r`. */
void glay__logical_rect_union(GLAY_LogicalRect * acc, const GLAY_LogicalRect * r, bool * clamped);

/* The children added so far, for a mode that reads what it placed. */
size_t glay__fragment_builder_child_count(const GLAY_FragmentBuilder * builder);
const GLAY_Fragment * glay__fragment_builder_child(const GLAY_FragmentBuilder * builder, size_t index, GLAY_LogicalOffset * offset);

/* `acc` grown by the contribution of every child added to `builder` so far, at the builder's size (set it first). */
void glay__fragment_builder_children_overflow(const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * acc, bool * clamped);

#endif // GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H
