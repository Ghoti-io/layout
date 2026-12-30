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
 * @file page_ledger.h
 *
 * What the paint list reads of a recorded page that is not at hand (GLAY_PageLedger, fragment_index.h).
 */

#ifndef GHOTI_IO_GLAY_PAGE_LEDGER_H
#define GHOTI_IO_GLAY_PAGE_LEDGER_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/macros.h>

/* Where a page lies among the others, and what of it is elsewhere. */
typedef struct GLAY_LedgerPage {
  bool area;             /* it has a page area (a blank page has none) */
  GMARK_CSS_Flow flow;   /* with `area`: the area's */
  bool has_content;      /* the page box has a content box, which `content` is */
  GLAY_LogicalRect content;
  GLAY_PageReach reach;
  const size_t * lenders; /* the earlier pages it borrows from (read_lenders(), paint.c) */
  size_t lender_count;
} GLAY_LedgerPage;

/* Page `index`, which is less than glay_page_ledger_count(). */
const GLAY_LedgerPage * glay__page_ledger_page(const GLAY_PageLedger * ledger, size_t index);

#endif // GHOTI_IO_GLAY_PAGE_LEDGER_H
