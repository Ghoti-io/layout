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
 * What MathML Core takes from a font (font_internal.h).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "font_internal.h"

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/math.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/outline.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/unicode/bidi.h>
#include <ghoti.io/unicode/char.h>

#include "../style/fonts_internal.h"

#include <stddef.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* Whether the face's MATH table has a MathVariants: the last of the three offsets in its header (OpenType 1.9, "MATH
   Header": two version numbers, MathConstants, MathGlyphInfo, MathVariants). An offset that leads nowhere is none. */
static bool has_variants(const GFNT_Face * face) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  uint32_t overlap = 0;
  if (!gfnt_face_has_math(face) || gfnt_face_table_data(face, GFNT_TAG('M', 'A', 'T', 'H'), &bytes, &length) != GFNT_OK ||
      length < 10 || !(bytes[8] | bytes[9])) {
    return false;
  }
  return gfnt_face_math_min_connector_overlap(face, &overlap, NULL) == GFNT_OK;
}

GLAY_Result glay__math_font_init(GLAY_MathFont * out, const GFNT_Face * face, const GFNT_Variation * variation, double size_px,
    const GLAY_Allocator * a, GLAY_Error * error) {
  memset(out, 0, sizeof *out);
  if (!face || !a) {
    return fail(error, GLAY_ERR_INVALID, "A math font needs a face and an allocator", face ? "allocator" : "face");
  }
  if (!(size_px >= 0.0) || size_px - size_px != 0.0) {
    return fail(error, GLAY_ERR_INVALID, "A math font's size must be finite and not negative", "font-size");
  }
  if (gfnt_face_units_per_em(face, &out->units_per_em, NULL) != GFNT_OK || !out->units_per_em) {
    memset(out, 0, sizeof *out);
    return fail(error, GLAY_ERR_CORRUPT, "A font does not say its units per em", "font-family");
  }
  out->face = face;
  out->variation = variation;
  out->a = a;
  out->size_px = out->em_px = size_px;
  out->has_variants = has_variants(face);
  return GLAY_OK;
}

GLAY_Unit glay__math_px(double px, bool * clamped) {
  GLAY_Unit out = glay_unit_zero();
  /* glay_unit_from_px() truncates toward zero, so half a unit away from zero first makes it the nearest. A double is not
     converted to a 64-bit integer here, for the reason unit.h gives. */
  const double half = 0.5 / GLAY_UNIT_PER_PX;
  (void)glay_unit_from_px(px < 0.0 ? px - half : px + half, &out, clamped);
  return out;
}

GLAY_Unit glay__math_scale(const GLAY_MathFont * font, double units, bool * clamped) {
  return glay__math_px(units * font->size_px / font->units_per_em, clamped);
}

/* ---- the constants ---- */

/* What a constant's fallback is a multiple of. */
typedef enum Basis {
  BASIS_NONE = 0,        /* "Default fallback constant": 0 */
  BASIS_RULE,            /* default rule thickness */
  BASIS_X_HEIGHT,        /* OS/2.sxHeight */
  BASIS_EM,
  BASIS_SUBSCRIPT,       /* OS/2.ySubscriptYOffset */
  BASIS_SUPERSCRIPT,     /* OS/2.ySuperscriptYOffset */
  BASIS_RULE_AND_X       /* default rule thickness, and num/den of OS/2.sxHeight more */
} Basis;

typedef struct Constant {
  GFNT_MathConstant which;
  size_t at;
  Basis basis;
  int num, den;
} Constant;

#define CONSTANT(which, member, basis, num, den) {GFNT_MATH_##which, offsetof(GLAY_MathConstants, member), basis, num, den}

/* MathML Core, "Layout constants (MathConstants)", in the text's order. */
static const Constant constants[] = {
    CONSTANT(DISPLAY_OPERATOR_MIN_HEIGHT, display_operator_min_height, BASIS_NONE, 0, 1),
    CONSTANT(AXIS_HEIGHT, axis_height, BASIS_X_HEIGHT, 1, 2),
    CONSTANT(ACCENT_BASE_HEIGHT, accent_base_height, BASIS_X_HEIGHT, 1, 1),
    CONSTANT(SUBSCRIPT_SHIFT_DOWN, subscript_shift_down, BASIS_SUBSCRIPT, 1, 1),
    CONSTANT(SUBSCRIPT_TOP_MAX, subscript_top_max, BASIS_X_HEIGHT, 4, 5),
    CONSTANT(SUBSCRIPT_BASELINE_DROP_MIN, subscript_baseline_drop_min, BASIS_NONE, 0, 1),
    CONSTANT(SUPERSCRIPT_SHIFT_UP, superscript_shift_up, BASIS_SUPERSCRIPT, 1, 1),
    CONSTANT(SUPERSCRIPT_SHIFT_UP_CRAMPED, superscript_shift_up_cramped, BASIS_NONE, 0, 1),
    CONSTANT(SUPERSCRIPT_BOTTOM_MIN, superscript_bottom_min, BASIS_X_HEIGHT, 1, 4),
    CONSTANT(SUPERSCRIPT_BASELINE_DROP_MAX, superscript_baseline_drop_max, BASIS_NONE, 0, 1),
    CONSTANT(SUB_SUPERSCRIPT_GAP_MIN, sub_superscript_gap_min, BASIS_RULE, 4, 1),
    CONSTANT(SUPERSCRIPT_BOTTOM_MAX_WITH_SUBSCRIPT, superscript_bottom_max_with_subscript, BASIS_X_HEIGHT, 4, 5),
    CONSTANT(SPACE_AFTER_SCRIPT, space_after_script, BASIS_EM, 1, 24),
    CONSTANT(UPPER_LIMIT_GAP_MIN, upper_limit_gap_min, BASIS_NONE, 0, 1),
    CONSTANT(UPPER_LIMIT_BASELINE_RISE_MIN, upper_limit_baseline_rise_min, BASIS_NONE, 0, 1),
    CONSTANT(LOWER_LIMIT_GAP_MIN, lower_limit_gap_min, BASIS_NONE, 0, 1),
    CONSTANT(LOWER_LIMIT_BASELINE_DROP_MIN, lower_limit_baseline_drop_min, BASIS_NONE, 0, 1),
    CONSTANT(STACK_TOP_SHIFT_UP, stack_top_shift_up, BASIS_NONE, 0, 1),
    CONSTANT(STACK_TOP_DISPLAY_STYLE_SHIFT_UP, stack_top_display_style_shift_up, BASIS_NONE, 0, 1),
    CONSTANT(STACK_BOTTOM_SHIFT_DOWN, stack_bottom_shift_down, BASIS_NONE, 0, 1),
    CONSTANT(STACK_BOTTOM_DISPLAY_STYLE_SHIFT_DOWN, stack_bottom_display_style_shift_down, BASIS_NONE, 0, 1),
    CONSTANT(STACK_GAP_MIN, stack_gap_min, BASIS_RULE, 3, 1),
    CONSTANT(STACK_DISPLAY_STYLE_GAP_MIN, stack_display_style_gap_min, BASIS_RULE, 7, 1),
    CONSTANT(STRETCH_STACK_TOP_SHIFT_UP, stretch_stack_top_shift_up, BASIS_NONE, 0, 1),
    CONSTANT(STRETCH_STACK_BOTTOM_SHIFT_DOWN, stretch_stack_bottom_shift_down, BASIS_NONE, 0, 1),
    CONSTANT(STRETCH_STACK_GAP_ABOVE_MIN, stretch_stack_gap_above_min, BASIS_NONE, 0, 1),
    CONSTANT(STRETCH_STACK_GAP_BELOW_MIN, stretch_stack_gap_below_min, BASIS_NONE, 0, 1),
    CONSTANT(FRACTION_NUMERATOR_SHIFT_UP, fraction_numerator_shift_up, BASIS_NONE, 0, 1),
    CONSTANT(FRACTION_NUMERATOR_DISPLAY_STYLE_SHIFT_UP, fraction_numerator_display_style_shift_up, BASIS_NONE, 0, 1),
    CONSTANT(FRACTION_DENOMINATOR_SHIFT_DOWN, fraction_denominator_shift_down, BASIS_NONE, 0, 1),
    CONSTANT(FRACTION_DENOMINATOR_DISPLAY_STYLE_SHIFT_DOWN, fraction_denominator_display_style_shift_down, BASIS_NONE, 0, 1),
    CONSTANT(FRACTION_NUMERATOR_GAP_MIN, fraction_numerator_gap_min, BASIS_RULE, 1, 1),
    CONSTANT(FRACTION_NUM_DISPLAY_STYLE_GAP_MIN, fraction_num_display_style_gap_min, BASIS_RULE, 3, 1),
    CONSTANT(FRACTION_RULE_THICKNESS, fraction_rule_thickness, BASIS_RULE, 1, 1),
    CONSTANT(FRACTION_DENOMINATOR_GAP_MIN, fraction_denominator_gap_min, BASIS_RULE, 1, 1),
    CONSTANT(FRACTION_DENOM_DISPLAY_STYLE_GAP_MIN, fraction_denom_display_style_gap_min, BASIS_RULE, 3, 1),
    CONSTANT(OVERBAR_VERTICAL_GAP, overbar_vertical_gap, BASIS_RULE, 3, 1),
    CONSTANT(OVERBAR_EXTRA_ASCENDER, overbar_extra_ascender, BASIS_RULE, 1, 1),
    CONSTANT(UNDERBAR_VERTICAL_GAP, underbar_vertical_gap, BASIS_RULE, 3, 1),
    CONSTANT(UNDERBAR_EXTRA_DESCENDER, underbar_extra_descender, BASIS_RULE, 1, 1),
    CONSTANT(RADICAL_VERTICAL_GAP, radical_vertical_gap, BASIS_RULE, 5, 4),
    CONSTANT(RADICAL_DISPLAY_STYLE_VERTICAL_GAP, radical_display_style_vertical_gap, BASIS_RULE_AND_X, 1, 4),
    CONSTANT(RADICAL_RULE_THICKNESS, radical_rule_thickness, BASIS_RULE, 1, 1),
    CONSTANT(RADICAL_EXTRA_ASCENDER, radical_extra_ascender, BASIS_RULE, 1, 1),
    CONSTANT(RADICAL_KERN_BEFORE_DEGREE, radical_kern_before_degree, BASIS_EM, 5, 18),
    CONSTANT(RADICAL_KERN_AFTER_DEGREE, radical_kern_after_degree, BASIS_EM, -10, 18),
    CONSTANT(MATH_LEADING, math_leading, BASIS_NONE, 0, 1), /* (not in the text) */
};

#undef CONSTANT

/* The table's value of `which`. `*has` false: "not available", for whatever reason. */
static GLAY_Result constant_value(const GLAY_MathFont * font, GFNT_MathConstant which, bool * has, int32_t * value,
    GLAY_Error * error) {
  GFNT_Result got = gfnt_face_math_constant(font->face, font->variation, which, value, NULL);
  if (got == GFNT_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a font's MATH constants", NULL);
  }
  *has = got == GFNT_OK;
  return GLAY_OK;
}

/* A font-wide metric that a variable font may move by an MVAR value of `tag`; its default where MVAR cannot be read. */
static GLAY_Result varied(const GLAY_MathFont * font, GFNT_Tag tag, int32_t base, double * out, GLAY_Error * error) {
  int32_t v = base;
  if (gfnt_face_mvar_value(font->face, tag, base, font->variation, &v, NULL) == GFNT_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a variable font's metrics", NULL);
  }
  *out = v;
  return GLAY_OK;
}

/* One percent, over GLAY_MATH_FRACTION. */
#define PER_PERCENT 100

/* A percentage constant over GLAY_MATH_FRACTION. `zero_is_null`: a 0 in the table is "null", so the fallback. */
static GLAY_Result fraction(const GLAY_MathFont * font, GFNT_MathConstant which, bool zero_is_null, int32_t fallback, int32_t * out,
    GLAY_Error * error) {
  bool has = false;
  int32_t v = 0;
  GLAY_Result r = constant_value(font, which, &has, &v, error);
  if (r == GLAY_OK) {
    *out = has && (v || !zero_is_null) ? v * PER_PERCENT : fallback; /* v is a 16-bit number */
  }
  return r;
}

/* The x-height in ems, where the font has one. */
static GLAY_Result x_height(const GLAY_MathFont * font, bool * found, double * em, GLAY_Error * error) {
  GLAY_FontEntry entry;
  memset(&entry, 0, sizeof entry);
  entry.match.faces = &font->face;
  entry.match.variations = &font->variation;
  entry.match.count = 1;
  return glay__font_height(&entry, false, font->a, found, em, error);
}

GLAY_Result glay__math_x_height(const GLAY_MathFont * font, double * out, GLAY_Error * error) {
  bool found = false;
  double em = 0;
  const GLAY_Result r = x_height(font, &found, &em, error);
  *out = found ? em * font->size_px : font->em_px / 2;
  return r;
}

GLAY_Result glay__math_constants_read(const GLAY_MathFont * font, GLAY_MathConstants * out, bool * clamped, GLAY_Error * error) {
  const GFNT_Post * post = NULL;
  const GFNT_Os2 * os2 = NULL;
  double rule = 0.0, subscript = 0.0, superscript = 0.0, x_em = 0.0; /* font units; the x-height in ems */
  bool has_x = false;
  GLAY_Result r = GLAY_OK;
  memset(out, 0, sizeof *out);
  if (gfnt_face_post(font->face, &post, NULL) == GFNT_OK && post) {
    r = varied(font, GFNT_TAG('u', 'n', 'd', 's'), post->underline_thickness, &rule, error);
    if (rule < 0.0) {
      rule = 0.0; /* no thickness at all: not available */
    }
  }
  if (r == GLAY_OK && gfnt_face_os2(font->face, &os2, NULL) == GFNT_OK && os2) {
    r = varied(font, GFNT_TAG('s', 'b', 'y', 'o'), os2->subscript_y_offset, &subscript, error);
    if (r == GLAY_OK) {
      r = varied(font, GFNT_TAG('s', 'p', 'y', 'o'), os2->superscript_y_offset, &superscript, error);
    }
  }
  if (r != GLAY_OK) {
    return r;
  }
  if ((r = x_height(font, &has_x, &x_em, error)) != GLAY_OK) {
    return r;
  }
  out->default_rule_thickness = glay__math_scale(font, rule, clamped);
  for (size_t i = 0; i < sizeof constants / sizeof constants[0]; i++) {
    const Constant * k = &constants[i];
    GLAY_Unit v = glay_unit_zero();
    bool has = false;
    int32_t units = 0;
    if ((r = constant_value(font, k->which, &has, &units, error)) != GLAY_OK) {
      return r;
    }
    if (has) {
      v = glay__math_scale(font, units, clamped);
    }
    else {
      /* Multiplied before it is divided, and rounded once. */
      const double x = has_x ? x_em * font->size_px : 0.0;
      switch (k->basis) {
      case BASIS_NONE: break;
      case BASIS_RULE: v = glay__math_scale(font, rule * k->num / k->den, clamped); break;
      case BASIS_X_HEIGHT: v = glay__math_px(x * k->num / k->den, clamped); break;
      case BASIS_EM: v = glay__math_px(font->em_px * k->num / k->den, clamped); break;
      case BASIS_SUBSCRIPT: v = glay__math_scale(font, subscript, clamped); break;
      case BASIS_SUPERSCRIPT: v = glay__math_scale(font, superscript, clamped); break;
      case BASIS_RULE_AND_X:
        v = glay__math_px(rule * font->size_px / font->units_per_em + x * k->num / k->den, clamped);
        break;
      }
    }
    memcpy((char *)out + k->at, &v, sizeof v);
  }
  if ((r = fraction(font, GFNT_MATH_SCRIPT_PERCENT_SCALE_DOWN, true, 7100, &out->script_percent_scale_down, error)) != GLAY_OK ||
      (r = fraction(font, GFNT_MATH_SCRIPT_SCRIPT_PERCENT_SCALE_DOWN, true, 5041, &out->script_script_percent_scale_down, error)) !=
          GLAY_OK) {
    return r;
  }
  return fraction(font, GFNT_MATH_RADICAL_DEGREE_BOTTOM_RAISE_PERCENT, false, 6000, &out->radical_degree_bottom_raise_percent, error);
}

/* ---- one glyph ---- */

/* A MathGlyphInfo value of a glyph, or not. */
static GLAY_Result glyph_value(const GLAY_MathFont * font, uint32_t glyph, GFNT_MathGlyphValue which, bool * has, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  int32_t v = 0;
  GFNT_Result got = gfnt_face_math_glyph_value(font->face, font->variation, glyph, which, has, &v, NULL);
  if (got == GFNT_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a glyph's MATH values", NULL);
  }
  if (got != GFNT_OK) {
    *has = false;
  }
  if (*has) {
    *out = glay__math_scale(font, v, clamped);
  }
  return GLAY_OK;
}

GLAY_Result glay__math_glyph_read(const GLAY_MathFont * font, uint32_t glyph, bool * found, GLAY_MathGlyph * out, bool * clamped,
    GLAY_Error * error) {
  GFNT_Outline * outline = NULL;
  GFNT_Box box;
  GFNT_Result got;
  GLAY_Result r;
  int32_t advance = 0;
  *found = false;
  memset(out, 0, sizeof *out);
  out->glyph = glyph;
  got = gfnt_face_glyph_advance(font->face, glyph, font->variation, &advance, NULL);
  if (got == GFNT_OK) {
    got = gfnt_face_glyph_outline(font->face, glyph, font->variation, font->a, &outline, NULL);
    if (got == GFNT_OK) {
      got = gfnt_outline_bounds(outline, &box);
      gfnt_outline_destroy(outline);
      if (got == GFNT_OK && !gfnt_box_is_empty(&box)) {
        /* 26.6 font units, upwards. */
        out->ascent = glay__math_scale(font, box.y_max / 64.0, clamped);
        out->descent = glay__math_scale(font, -(box.y_min / 64.0), clamped);
      }
    }
    if (got != GFNT_ERR_OOM) {
      got = GFNT_OK; /* an outline this build cannot read draws nothing */
    }
  }
  if (got == GFNT_ERR_OOM) {
    memset(out, 0, sizeof *out);
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a math glyph", NULL);
  }
  if (got != GFNT_OK) {
    return GLAY_OK;
  }
  out->advance = glay__math_scale(font, advance, clamped);
  out->top_accent = glay__math_scale(font, advance / 2.0, clamped);
  r = glyph_value(font, glyph, GFNT_MATH_ITALICS_CORRECTION, &out->has_italic_correction, &out->italic_correction, clamped, error);
  if (r == GLAY_OK) {
    r = glyph_value(font, glyph, GFNT_MATH_TOP_ACCENT_ATTACHMENT, &out->has_top_accent, &out->top_accent, clamped, error);
  }
  *found = r == GLAY_OK;
  return r;
}

/* The glyph the face maps `c` to, or 0. */
static GLAY_Result mapped_glyph(const GLAY_MathFont * font, uint32_t c, uint32_t * glyph, GLAY_Error * error) {
  GFNT_Result got = gfnt_face_glyph_for_codepoint(font->face, c, glyph, NULL);
  if (got == GFNT_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory mapping a character to its glyph", NULL);
  }
  if (got != GFNT_OK) {
    *glyph = 0;
  }
  return GLAY_OK;
}

GLAY_Result glay__math_glyph_for_char(const GLAY_MathFont * font, uint32_t c, bool rtl, bool * found, uint32_t * glyph,
    GLAY_Error * error) {
  GLAY_Result r;
  *found = false;
  *glyph = 0;
  r = mapped_glyph(font, c, glyph, error);
  if (r == GLAY_OK && *glyph && rtl) {
    bool present = false;
    uint32_t variant = 0;
    /* "If there exists an OpenType rtlm variant of g in the first available font, then return it". */
    GFNT_Result got = gfnt_face_rtlm_variant(font->face, *glyph, GFNT_TAG('m', 'a', 't', 'h'), 0, font->variation, &present,
        &variant, NULL);
    if (got == GFNT_ERR_OOM) {
      *glyph = 0;
      return fail(error, GLAY_ERR_OOM, "Out of memory reading a glyph's rtlm variant", NULL);
    }
    if (got == GFNT_OK && present) {
      *glyph = variant;
    }
    else if (guni_has_property(c, GUNI_PROP_BIDI_MIRRORED)) {
      /* "If c has a corresponding mirrored codepoint, c', then return the glyph corresponding to c' ... Otherwise, exit with
         failure": a sum or an integral is mirrored, and no character is its mirror image. */
      const uint32_t mirrored = guni_bidi_mirror(c);
      *glyph = 0;
      if (mirrored != c) {
        r = mapped_glyph(font, mirrored, glyph, error);
      }
    }
  }
  *found = r == GLAY_OK && *glyph != 0;
  return r;
}

GLAY_Unit glay__math_kern_at(const GLAY_MathFont * font, uint32_t glyph, GLAY_MathCorner corner, GLAY_Unit height, bool * clamped) {
  static const GFNT_MathKernCorner corners[] = {GFNT_MATH_KERN_TOP_RIGHT, GFNT_MATH_KERN_TOP_LEFT, GFNT_MATH_KERN_BOTTOM_RIGHT,
      GFNT_MATH_KERN_BOTTOM_LEFT};
  const GFNT_MathKernCorner which = corners[corner];
  size_t low = 0, high = 0;
  bool present = false;
  int32_t kern = 0;
  if (gfnt_face_math_kern_count(font->face, glyph, which, &present, &high, NULL) != GFNT_OK || !present) {
    return glay_unit_zero();
  }
  /* The heights are in increasing order: `low` becomes how many of them are not above this one. */
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    int32_t at = 0;
    if (gfnt_face_math_kern_height_at(font->face, font->variation, glyph, which, middle, &at, NULL) != GFNT_OK) {
      return glay_unit_zero();
    }
    if (glay_unit_cmp(glay__math_scale(font, at, clamped), height) <= 0) {
      low = middle + 1;
    }
    else {
      high = middle;
    }
  }
  if (gfnt_face_math_kern_value_at(font->face, font->variation, glyph, which, low, &kern, NULL) != GFNT_OK) {
    return glay_unit_zero();
  }
  return glay__math_scale(font, kern, clamped);
}
