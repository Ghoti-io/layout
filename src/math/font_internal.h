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
 * What MathML Core takes from a font (its chapter "OpenType MATH table"): the layout constants with the fallback the
 * text gives each, the metrics of one glyph, and the glyph a character is drawn with. Every value leaves here in layout
 * units.
 *
 * Scaling. A value in font units becomes `value * font-size / unitsPerEm` in a `double`, rounded once to the nearest
 * ::GLAY_Unit, a half away from zero (glay__math_px()). Whatever is added to another scaled value afterwards is added as
 * integers, so that a size and what is painted in it are the same sum. Nothing else in src/math/ rounds a font's value.
 *
 * Signs. Lengths are as a box has them: an ascent is positive above the baseline and a descent positive below it, so that
 * ink wholly above the baseline has a negative descent, and `ascent + descent` is never negative.
 *
 * `clamped` is OR-ed into, as in unit.h, when a value was outside the range of a length.
 */

#ifndef GHOTI_IO_GLAY_MATH_FONT_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_FONT_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/font/face.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>
#include <stdint.h>

/** The first available font of an element at its font size. A plain value: copy it freely; it owns nothing. */
typedef struct GLAY_MathFont {
  const GFNT_Face * face;           ///< Borrowed.
  const GFNT_Variation * variation; ///< Borrowed; NULL for the face's default.
  const GLAY_Allocator * a;         ///< Where outlines and constructions are allocated.
  double size_px;                   ///< The size the face is set at, finite and not negative.
  double em_px;                     ///< The element's em, which `font-size-adjust` does not change: `size_px`, unless it is told.
  uint16_t units_per_em;            ///< Not zero.
  bool has_variants;                ///< The face has a `MATH` table with a `MathVariants` table.
} GLAY_MathFont;

/**
 * The layout constants (MathML Core, "Layout constants (MathConstants)"), named as the text names them and in its order.
 * Each is the font's own value, or the text's fallback where the font has no `MATH` table or the table does not hold a
 * readable value. A zero in the table is a value, except in the two script percentages, where the text calls it "null".
 *
 * A value may be negative (radical_kern_after_degree is, in most fonts); in a damaged font any of them may be, a
 * thickness included, and any may be as large as a length can be. Arithmetic on them has to saturate.
 *
 * The three last members are fractions over ::GLAY_MATH_FRACTION, to be applied with glay_unit_mul_div().
 */
typedef struct GLAY_MathConstants {
  GLAY_Unit default_rule_thickness; ///< `post.underlineThickness`, else 0: what other fallbacks are made of.
  GLAY_Unit display_operator_min_height;
  GLAY_Unit axis_height;
  GLAY_Unit accent_base_height;
  GLAY_Unit subscript_shift_down;
  GLAY_Unit subscript_top_max;
  GLAY_Unit subscript_baseline_drop_min;
  GLAY_Unit superscript_shift_up;
  GLAY_Unit superscript_shift_up_cramped;
  GLAY_Unit superscript_bottom_min;
  GLAY_Unit superscript_baseline_drop_max;
  GLAY_Unit sub_superscript_gap_min;
  GLAY_Unit superscript_bottom_max_with_subscript;
  GLAY_Unit space_after_script;
  GLAY_Unit upper_limit_gap_min;
  GLAY_Unit upper_limit_baseline_rise_min;
  GLAY_Unit lower_limit_gap_min;
  GLAY_Unit lower_limit_baseline_drop_min;
  GLAY_Unit stack_top_shift_up;
  GLAY_Unit stack_top_display_style_shift_up;
  GLAY_Unit stack_bottom_shift_down;
  GLAY_Unit stack_bottom_display_style_shift_down;
  GLAY_Unit stack_gap_min;
  GLAY_Unit stack_display_style_gap_min;
  GLAY_Unit stretch_stack_top_shift_up;
  GLAY_Unit stretch_stack_bottom_shift_down;
  GLAY_Unit stretch_stack_gap_above_min;
  GLAY_Unit stretch_stack_gap_below_min;
  GLAY_Unit fraction_numerator_shift_up;
  GLAY_Unit fraction_numerator_display_style_shift_up;
  GLAY_Unit fraction_denominator_shift_down;
  GLAY_Unit fraction_denominator_display_style_shift_down;
  GLAY_Unit fraction_numerator_gap_min;
  GLAY_Unit fraction_num_display_style_gap_min;
  GLAY_Unit fraction_rule_thickness;
  GLAY_Unit fraction_denominator_gap_min;
  GLAY_Unit fraction_denom_display_style_gap_min;
  GLAY_Unit overbar_vertical_gap;
  GLAY_Unit overbar_extra_ascender;
  GLAY_Unit underbar_vertical_gap;
  GLAY_Unit underbar_extra_descender;
  GLAY_Unit radical_vertical_gap;
  GLAY_Unit radical_display_style_vertical_gap;
  GLAY_Unit radical_rule_thickness;
  GLAY_Unit radical_extra_ascender;
  GLAY_Unit math_leading; ///< Not of Core's list, which breaks no line: MathML 4's `lineleading` is a part of it.
  GLAY_Unit radical_kern_before_degree;
  GLAY_Unit radical_kern_after_degree;
  int32_t script_percent_scale_down;
  int32_t script_script_percent_scale_down;
  int32_t radical_degree_bottom_raise_percent;
} GLAY_MathConstants;

/** The denominator of the fractions in ::GLAY_MathConstants: the text's 0.5041 is 5041. */
#define GLAY_MATH_FRACTION 10000

/** One glyph as normal shaping sets it: its advance and the bounding box of its ink, and what `MATH` says of it. */
typedef struct GLAY_MathGlyph {
  uint32_t glyph;
  GLAY_Unit advance;           ///< Its advance width.
  GLAY_Unit ascent;            ///< The top of its ink above the baseline; 0 for a glyph with no ink.
  GLAY_Unit descent;           ///< The bottom of its ink below the baseline; 0 for a glyph with no ink.
  GLAY_Unit italic_correction; ///< Its `MathItalicsCorrectionInfo` value, or 0.
  GLAY_Unit top_accent;        ///< Its `MathTopAccentAttachment` value, or half its advance.
  bool has_italic_correction;  ///< The table lists the glyph.
  bool has_top_accent;         ///< The table lists the glyph.
} GLAY_MathGlyph;

/**
 * Set `out` to `face` at `variation` and `size_px`. ::GLAY_ERR_INVALID for no face or allocator, or a size that is
 * negative, infinite or not a number; ::GLAY_ERR_CORRUPT for a face that does not say its units per em.
 */
GLAY_Result glay__math_font_init(GLAY_MathFont * out, const GFNT_Face * face, const GFNT_Variation * variation, double size_px,
    const GLAY_Allocator * a, GLAY_Error * error);

/** `px` to the nearest length, a half away from zero: the one rounding of a font's values. */
GLAY_Unit glay__math_px(double px, bool * clamped);

/** `units` font units at the font's size. */
GLAY_Unit glay__math_scale(const GLAY_MathFont * font, double units, bool * clamped);

/** The x-height of the font in px, as the `ex` unit has it (glay__font_height()): half an em where the font does not say, as CSS
    has it. ::GLAY_ERR_OOM. */
GLAY_Result glay__math_x_height(const GLAY_MathFont * font, double * out, GLAY_Error * error);

/**
 * Read every constant. Where the text's fallback is made of `OS/2.sxHeight` and the table has none, the x-height is the
 * one the `ex` unit has (glay__font_height()), and 0 when there is none either. ::GLAY_ERR_OOM.
 */
GLAY_Result glay__math_constants_read(const GLAY_MathFont * font, GLAY_MathConstants * out, bool * clamped, GLAY_Error * error);

/**
 * Read one glyph. `*found` false, with `*out` zeroed but for the glyph: the face does not have it, or cannot say its
 * advance. An outline that cannot be read is a glyph with no ink. ::GLAY_ERR_OOM.
 */
GLAY_Result glay__math_glyph_read(const GLAY_MathFont * font, uint32_t glyph, bool * found, GLAY_MathGlyph * out, bool * clamped,
    GLAY_Error * error);

/**
 * "The algorithm to get a glyph corresponding to a character c given a directionality dir". `*found` false: the text's
 * "exit with failure" (the first available font does not map `c`; no other face is asked).
 *
 * With `rtl`, the glyph is the font's `rtlm` variant of `c`'s glyph, for any character; without one, the glyph of the mirrored
 * character if `c` is Bidi_Mirrored; and `c`'s own if it is not. A Bidi_Mirrored character that no character mirrors (a sum,
 * an integral, the radical sign) is then a failure, as is one whose mirror the font does not map. The feature is looked for
 * under the script `math`, or the default ones standing in for it, and one that cannot be read is no variant.
 * ::GLAY_ERR_OOM, with `*glyph` 0.
 */
GLAY_Result glay__math_glyph_for_char(const GLAY_MathFont * font, uint32_t c, bool rtl, bool * found, uint32_t * glyph,
    GLAY_Error * error);

/** A corner of a glyph, as `MathKernInfo` has them. */
typedef enum GLAY_MathCorner {
  GLAY_MATH_CORNER_TOP_RIGHT = 0,
  GLAY_MATH_CORNER_TOP_LEFT,
  GLAY_MATH_CORNER_BOTTOM_RIGHT,
  GLAY_MATH_CORNER_BOTTOM_LEFT
} GLAY_MathCorner;

/**
 * The kerning the font has for `glyph` at `corner`, at `height` above the glyph's baseline (OpenType, "MathKern table"): of
 * the ranges its heights divide, the one that holds `height`, its lower end with it. 0 where the font has none, or none that
 * can be read.
 */
GLAY_Unit glay__math_kern_at(const GLAY_MathFont * font, uint32_t glyph, GLAY_MathCorner corner, GLAY_Unit height, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_FONT_INTERNAL_H
