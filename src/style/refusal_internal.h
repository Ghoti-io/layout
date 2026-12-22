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

#ifndef GHOTI_IO_GLAY_REFUSAL_INTERNAL_H
#define GHOTI_IO_GLAY_REFUSAL_INTERNAL_H

#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/refusal.h>

#ifdef __cplusplus
extern "C" {
#endif

/** glay_refusal_check_create() over `count` entries of the caller's, which outlive the check, in place of the ledger's: what
    the check does is tested with properties that stay refused, whatever is built. */
GLAY_Result glay__refusal_check_create(const GLAY_PropertyEntry * entries, size_t count, const GMARK_CSS_Registry * registry,
    const GLAY_Allocator * allocator, GLAY_RefusalCheck ** out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GLAY_REFUSAL_INTERNAL_H */
