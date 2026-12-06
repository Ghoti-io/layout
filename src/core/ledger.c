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

#include <ghoti.io/layout/ledger.h>

#include <string.h>

static const GLAY_PropertyEntry entries[] = {
#include "property_ledger.inc"
};

#define ENTRY_COUNT (sizeof(entries) / sizeof(entries[0]))

size_t glay_property_ledger_count(void) {
  return ENTRY_COUNT;
}

const GLAY_PropertyEntry * glay_property_ledger_at(size_t index) {
  return index < ENTRY_COUNT ? &entries[index] : NULL;
}

/* Byte order, as the generator sorts: a shorter name that is a prefix of a longer one comes first. */
static int compare(const char * name, size_t length, const char * entry) {
  size_t entry_length = strlen(entry);
  int c = memcmp(name, entry, length < entry_length ? length : entry_length);
  if (c != 0) {
    return c;
  }
  return length < entry_length ? -1 : length > entry_length ? 1 : 0;
}

const GLAY_PropertyEntry * glay_property_ledger_find(const char * name, size_t length) {
  if (!name) {
    return NULL;
  }
  size_t lo = 0;
  size_t hi = ENTRY_COUNT;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = compare(name, length, entries[mid].name);
    if (c == 0) {
      return &entries[mid];
    }
    if (c < 0) {
      hi = mid;
    } else {
      lo = mid + 1;
    }
  }
  return NULL;
}
