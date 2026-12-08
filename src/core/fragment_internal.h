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

#endif // GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H
