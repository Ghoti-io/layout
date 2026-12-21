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
 * MathML Core's operator dictionary ("Operator Dictionary"): what an operator's text and form give it where its element
 * has no attribute, the axis it stretches along, and the spacing and combining spellings of one accent.
 *
 * Every function takes text as UTF-8 and answers for any bytes: a text that is not valid UTF-8 is in no table, so its
 * category is Default and its axis the block axis. The text is looked up as it stands, white space and all.
 * None of them allocates or fails.
 *
 * The tables are generated (dict_table.c, tools/math/gen_operators.py).
 */

#ifndef GHOTI_IO_GLAY_MATH_DICT_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_DICT_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** An operator's `form`. */
typedef enum GLAY_MathForm {
  GLAY_MATH_FORM_INFIX,
  GLAY_MATH_FORM_PREFIX,
  GLAY_MATH_FORM_POSTFIX,
} GLAY_MathForm;

/** The categories of the text's table "Operators values for each category". */
typedef enum GLAY_MathOperatorCategory {
  GLAY_MATH_OPERATOR_DEFAULT,       ///< In no table with this form: other forms may be tried.
  GLAY_MATH_OPERATOR_FORCE_DEFAULT, ///< Default's values, and no other form is tried.
  GLAY_MATH_OPERATOR_A,
  GLAY_MATH_OPERATOR_B,
  GLAY_MATH_OPERATOR_C,
  GLAY_MATH_OPERATOR_D,
  GLAY_MATH_OPERATOR_E,
  GLAY_MATH_OPERATOR_F,
  GLAY_MATH_OPERATOR_G,
  GLAY_MATH_OPERATOR_H,
  GLAY_MATH_OPERATOR_I,
  GLAY_MATH_OPERATOR_J,
  GLAY_MATH_OPERATOR_K,
  GLAY_MATH_OPERATOR_L,
  GLAY_MATH_OPERATOR_M,
  GLAY_MATH_OPERATOR_CATEGORIES ///< How many there are.
} GLAY_MathOperatorCategory;

/** What `lspace` and `rspace` below are counted in: this many to an em. */
#define GLAY_MATH_SPACE_PER_EM 18

/** What a category gives an operator. Its `minsize` is 100% and its `maxsize` infinite in every category. */
typedef struct GLAY_MathOperatorValues {
  uint8_t category; ///< A ::GLAY_MathOperatorCategory.
  uint8_t lspace;   ///< Leading space, in ::GLAY_MATH_SPACE_PER_EM parts of an em: 0, 3, 4 or 5.
  uint8_t rspace;   ///< Trailing space, the same.
  bool stretchy;
  bool symmetric;
  bool largeop;
  bool movablelimits;
} GLAY_MathOperatorValues;

/**
 * The text's "algorithm to determine the category of an operator", for one form.
 *
 * @param text The operator's text content; may be NULL when `length` is 0.
 * @param length Its bytes.
 * @param form The form to look up.
 */
GLAY_MathOperatorCategory glay__math_operator_category(const char * text, size_t length, GLAY_MathForm form);

/**
 * The dictionary's steps of the "algorithm for determining the properties of an embellished operator": the values of
 * the category of (text, form) and, where that is Default and the form was not given by the author, of the first of
 * infix, postfix and prefix that has one. An operator whose content is not only text has category Default: ask with a
 * `length` of 0.
 *
 * @param form The operator's form: its `form` attribute, or what its position gives it.
 * @param form_is_explicit The form is the author's `form` attribute. No other form is tried then.
 */
GLAY_MathOperatorValues glay__math_operator_values_of(
    const char * text, size_t length, GLAY_MathForm form, bool form_is_explicit);

/** Whether an embellished operator whose core operator has this text stretches along the inline axis: only where the
 * text is one character, and that character does. Every other operator's stretch axis is the block axis. */
bool glay__math_stretches_inline(const char * text, size_t length);

/** Where an accent is placed, in the table "Combining Character Equivalences". */
typedef enum GLAY_MathCombiningStyle {
  GLAY_MATH_COMBINING_ABOVE,
  GLAY_MATH_COMBINING_BELOW,
} GLAY_MathCombiningStyle;

/** One row of that table. */
typedef struct GLAY_MathCombining {
  uint16_t spacing;
  uint16_t combining;
  uint8_t style; ///< A ::GLAY_MathCombiningStyle.
} GLAY_MathCombining;

/** The combining characters equivalent to a spacing character in one style: the first of `*count` consecutive rows, in
 * the text's order, or NULL with a `*count` of 0. */
const GLAY_MathCombining * glay__math_combining_of(uint32_t spacing, GLAY_MathCombiningStyle style, size_t * count);

/** The row of the first spacing character equivalent to a combining one in one style at or after `from`, or NULL.
 * Several may be: start with `from` NULL, then pass the row after the one returned. */
const GLAY_MathCombining * glay__math_spacing_of(
    uint32_t combining, GLAY_MathCombiningStyle style, const GLAY_MathCombining * from);

/* The generated tables. */

#define GLAY_MATH_OPERATOR_PAIRS 18

/* The two-character operators have no code point of their own. The text gives the one at index i of its list the key
   U+0320 + i, and says that no single character of U+0320 to U+03FF is an operator, so that the keys are free. */
#define GLAY_MATH_OPERATOR_PAIR_FIRST 0x0320u
#define GLAY_MATH_OPERATOR_PAIR_LAST 0x03FFu

typedef struct GLAY_MathOperatorRange {
  uint32_t first;
  uint32_t last;
  uint8_t form;     ///< A ::GLAY_MathForm.
  uint8_t category; ///< A ::GLAY_MathOperatorCategory.
} GLAY_MathOperatorRange;

typedef struct GLAY_MathCharRange {
  uint32_t first;
  uint32_t last;
} GLAY_MathCharRange;

extern const GLAY_MathOperatorValues glay__math_operator_values[GLAY_MATH_OPERATOR_CATEGORIES];
extern const char glay__math_operator_pairs[GLAY_MATH_OPERATOR_PAIRS][2];
extern const GLAY_MathOperatorRange glay__math_operator_ranges[];
extern const size_t glay__math_operator_range_count;
extern const GLAY_MathCharRange glay__math_inline_axis[];
extern const size_t glay__math_inline_axis_count;
extern const GLAY_MathCombining glay__math_combining[];
extern const size_t glay__math_combining_count;

#endif
