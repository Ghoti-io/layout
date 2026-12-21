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
 * Looking up MathML Core's operator dictionary (dict_internal.h).
 */

#include "dict_internal.h"

#include <ghoti.io/unicode/utf.h>

/* Decode `text` when it is one or two characters, and say how many; 0 for none or more. No operator is longer, so no more
   than two are read however long the text is. Bytes that are not valid UTF-8 decode as U+FFFD, which is in no table. */
static size_t decode(const char * text, size_t length, uint32_t cp[2]) {
  size_t count = 0;
  size_t at = 0;
  while (at < length) {
    if (count == 2) {
      return 0;
    }
    at += guni_utf8_decode(text + at, length - at, &cp[count], NULL);
    ++count;
  }
  return count;
}

/* The key of a two-character operator, or 0 when it is none. */
static uint32_t pair_key(uint32_t first, uint32_t second) {
  for (uint32_t i = 0; i < GLAY_MATH_OPERATOR_PAIRS; ++i) {
    if (first == (unsigned char)glay__math_operator_pairs[i][0] &&
        second == (unsigned char)glay__math_operator_pairs[i][1]) {
      return GLAY_MATH_OPERATOR_PAIR_FIRST + i;
    }
  }
  return 0;
}

GLAY_MathOperatorCategory glay__math_operator_category(const char * text, size_t length, GLAY_MathForm form) {
  uint32_t cp[2] = {0, 0};
  size_t count = decode(text, length, cp);
  uint32_t key = cp[0];
  if (count == 0) {
    return GLAY_MATH_OPERATOR_DEFAULT;
  }
  if (count == 1) {
    if (key >= GLAY_MATH_OPERATOR_PAIR_FIRST && key <= GLAY_MATH_OPERATOR_PAIR_LAST) {
      return GLAY_MATH_OPERATOR_DEFAULT;
    }
  }
  else if (cp[1] == 0x0338 || cp[1] == 0x20D2) {
    /* A long solidus or vertical line overlay: the operator without it. The text counts UTF-16 code units, and with the
       overlay a character outside the basic plane has three. The keys of the pairs are not refused here, since the text
       refuses them only of a single character. */
    if (key > 0xFFFF) {
      return GLAY_MATH_OPERATOR_DEFAULT;
    }
  }
  else {
    key = pair_key(cp[0], cp[1]);
    if (key == 0) {
      return GLAY_MATH_OPERATOR_DEFAULT;
    }
  }

  size_t lo = 0;
  size_t hi = glay__math_operator_range_count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const GLAY_MathOperatorRange * r = &glay__math_operator_ranges[mid];
    if (r->form < (unsigned)form || (r->form == (unsigned)form && r->last < key)) {
      lo = mid + 1;
    }
    else if (r->form > (unsigned)form || r->first > key) {
      hi = mid;
    }
    else {
      return (GLAY_MathOperatorCategory)r->category;
    }
  }
  return GLAY_MATH_OPERATOR_DEFAULT;
}

GLAY_MathOperatorValues glay__math_operator_values_of(
    const char * text, size_t length, GLAY_MathForm form, bool form_is_explicit) {
  static const GLAY_MathForm others[] = {GLAY_MATH_FORM_INFIX, GLAY_MATH_FORM_POSTFIX, GLAY_MATH_FORM_PREFIX};
  GLAY_MathOperatorCategory category = glay__math_operator_category(text, length, form);
  if (!form_is_explicit) {
    for (size_t i = 0; category == GLAY_MATH_OPERATOR_DEFAULT && i < sizeof(others) / sizeof(others[0]); ++i) {
      category = glay__math_operator_category(text, length, others[i]);
    }
  }
  return glay__math_operator_values[category];
}

bool glay__math_stretches_inline(const char * text, size_t length) {
  uint32_t cp[2] = {0, 0};
  if (decode(text, length, cp) != 1) {
    return false;
  }
  size_t lo = 0;
  size_t hi = glay__math_inline_axis_count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (glay__math_inline_axis[mid].last < cp[0]) {
      lo = mid + 1;
    }
    else if (glay__math_inline_axis[mid].first > cp[0]) {
      hi = mid;
    }
    else {
      return true;
    }
  }
  return false;
}

/* The table of equivalences is short, and read only for an accent. */

const GLAY_MathCombining * glay__math_combining_of(uint32_t spacing, GLAY_MathCombiningStyle style, size_t * count) {
  const GLAY_MathCombining * first = NULL;
  *count = 0;
  for (size_t i = 0; i < glay__math_combining_count; ++i) {
    const GLAY_MathCombining * row = &glay__math_combining[i];
    if (row->spacing == spacing && row->style == (unsigned)style) {
      if (first == NULL) {
        first = row;
      }
      ++*count;
    }
  }
  return first;
}

const GLAY_MathCombining * glay__math_spacing_of(
    uint32_t combining, GLAY_MathCombiningStyle style, const GLAY_MathCombining * from) {
  const GLAY_MathCombining * end = glay__math_combining + glay__math_combining_count;
  for (const GLAY_MathCombining * row = from != NULL ? from : glay__math_combining; row < end; ++row) {
    if (row->combining == combining && row->style == (unsigned)style) {
      return row;
    }
  }
  return NULL;
}
