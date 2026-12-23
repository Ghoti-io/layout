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
 * Stretching a glyph (stretch_internal.h).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "row_internal.h"
#include "stretch_internal.h"

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/math.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/unicode/bidi.h>

#include <stdlib.h>
#include <string.h>

static GLAY_Result oom(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory stretching a math glyph", NULL);
  return GLAY_ERR_OOM;
}

/* A length for the assembly's arithmetic, which is exact in 64 bits: under 2^31 glyphs of under 2^31 units each. */
static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

/* ---- the Unicode assemblies ---- */

typedef struct UnicodeAssembly {
  uint32_t base;
  GLAY_MathAxis axis;
  uint32_t extender, first, middle, last; /* 0: the row has none */
} UnicodeAssembly;

/* MathML Core, "Unicode-based Glyph Assemblies": every row, by base character. Made by a program from
   tables/unicode-assembly.html of w3c/mathml-core at 41fc7bb115190397debcdfe00512759cf9c354b2, whose SHA-256 is
   6560994083064dd40a5a77886ffc2d232e3d2fa00675407db681b37381a056fe. */
static const UnicodeAssembly unicode_assemblies[] = {
    {0x0028, GLAY_MATH_AXIS_BLOCK, 0x239C, 0x239D, 0, 0x239B},
    {0x0029, GLAY_MATH_AXIS_BLOCK, 0x239F, 0x23A0, 0, 0x239E},
    {0x003D, GLAY_MATH_AXIS_INLINE, 0x003D, 0x003D, 0, 0},
    {0x005B, GLAY_MATH_AXIS_BLOCK, 0x23A2, 0x23A3, 0, 0x23A1},
    {0x005D, GLAY_MATH_AXIS_BLOCK, 0x23A5, 0x23A6, 0, 0x23A4},
    {0x005F, GLAY_MATH_AXIS_INLINE, 0x005F, 0x005F, 0, 0},
    {0x007B, GLAY_MATH_AXIS_BLOCK, 0x23AA, 0x23A9, 0x23A8, 0x23A7},
    {0x007C, GLAY_MATH_AXIS_BLOCK, 0x007C, 0x007C, 0, 0},
    {0x007D, GLAY_MATH_AXIS_BLOCK, 0x23AA, 0x23AD, 0x23AC, 0x23AB},
    {0x00AF, GLAY_MATH_AXIS_INLINE, 0x00AF, 0x00AF, 0, 0},
    {0x2016, GLAY_MATH_AXIS_BLOCK, 0x2016, 0x2016, 0, 0},
    {0x203E, GLAY_MATH_AXIS_INLINE, 0x203E, 0x203E, 0, 0},
    {0x2190, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x2190, 0, 0x23AF},
    {0x2191, GLAY_MATH_AXIS_BLOCK, 0x23D0, 0x23D0, 0, 0x2191},
    {0x2192, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x23AF, 0, 0x2192},
    {0x2193, GLAY_MATH_AXIS_BLOCK, 0x23D0, 0x2193, 0, 0x23D0},
    {0x2194, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x2190, 0, 0x2192},
    {0x2195, GLAY_MATH_AXIS_BLOCK, 0x23D0, 0x2193, 0, 0x2191},
    {0x21A4, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x2190, 0, 0x22A3},
    {0x21A6, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x22A2, 0, 0x2192},
    {0x21BC, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x21BC, 0, 0x23AF},
    {0x21BD, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x21BD, 0, 0x23AF},
    {0x21C0, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x23AF, 0, 0x21C0},
    {0x21C1, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x23AF, 0, 0x21C1},
    {0x2223, GLAY_MATH_AXIS_BLOCK, 0x2223, 0x2223, 0, 0},
    {0x2225, GLAY_MATH_AXIS_BLOCK, 0x2225, 0x2225, 0, 0},
    {0x2308, GLAY_MATH_AXIS_BLOCK, 0x23A2, 0x23A2, 0, 0x23A1},
    {0x2309, GLAY_MATH_AXIS_BLOCK, 0x23A5, 0x23A5, 0, 0x23A4},
    {0x230A, GLAY_MATH_AXIS_BLOCK, 0x23A2, 0x23A3, 0, 0},
    {0x230B, GLAY_MATH_AXIS_BLOCK, 0x23A5, 0x23A6, 0, 0},
    {0x23B0, GLAY_MATH_AXIS_BLOCK, 0x23AA, 0x23AD, 0, 0x23A7},
    {0x23B1, GLAY_MATH_AXIS_BLOCK, 0x23AA, 0x23A9, 0, 0x23AB},
    {0x27F5, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x2190, 0, 0x23AF},
    {0x27F6, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x23AF, 0, 0x2192},
    {0x27F7, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x2190, 0, 0x2192},
    {0x294E, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x21BC, 0, 0x21C0},
    {0x2950, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x21BD, 0, 0x21C1},
    {0x295A, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x21BC, 0, 0x22A3},
    {0x295B, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x22A2, 0, 0x21C0},
    {0x295E, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x21BD, 0, 0x22A3},
    {0x295F, GLAY_MATH_AXIS_INLINE, 0x23AF, 0x22A2, 0, 0x21C1},
};

static const UnicodeAssembly * unicode_assembly(uint32_t c, GLAY_MathAxis axis) {
  size_t lo = 0, hi = sizeof unicode_assemblies / sizeof unicode_assemblies[0];
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (unicode_assemblies[mid].base < c) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return lo < sizeof unicode_assemblies / sizeof unicode_assemblies[0] && unicode_assemblies[lo].base == c &&
          unicode_assemblies[lo].axis == axis
      ? &unicode_assemblies[lo]
      : NULL;
}

/* ---- the variants ---- */

static GLAY_Result read_variants(const GLAY_MathFont * font, GLAY_MathConstruction * out, size_t count, bool * clamped,
    GLAY_Error * error) {
  const GLAY_Allocator * a = font->a;
  const bool vertical = out->axis == GLAY_MATH_AXIS_BLOCK;
  size_t cap = 0;
  for (size_t i = 0; i < count; i++) {
    GFNT_MathVariant v;
    GFNT_Result got = gfnt_face_math_variant_at(font->face, out->base.glyph, vertical, i, &v, NULL);
    int32_t advance = 0;
    GLAY_Unit size;
    if (got == GFNT_OK) {
      got = gfnt_face_glyph_advance(font->face, v.glyph, font->variation, &advance, NULL);
      if (got != GFNT_OK && got != GFNT_ERR_OOM) {
        continue; /* a glyph the face does not have */
      }
    }
    if (got == GFNT_ERR_OOM) {
      return oom(error);
    }
    if (got != GFNT_OK) {
      break; /* the table ends before its list does */
    }
    out->has_variant = true;
    out->last_variant = v.glyph;
    if (vertical) {
      /* "ensure that S is at least the advance width of the glyph of id MathGlyphVariantRecord.variantGlyph" */
      out->preferred_inline_size = glay_unit_max_of(out->preferred_inline_size, glay__math_scale(font, advance, clamped));
    }
    size = glay__math_scale(font, v.advance, clamped);
    if (out->size_count && glay_unit_cmp(size, out->sizes[out->size_count - 1].size) <= 0) {
      continue; /* the first one "at least T" is an earlier one, for every T */
    }
    if (out->size_count == cap) {
      size_t next = cap ? cap * 2 : 8;
      GLAY_MathSize * grown = (GLAY_MathSize *)a->realloc_fn(a->ctx, out->sizes, next * sizeof *grown);
      if (!grown) {
        return oom(error);
      }
      out->sizes = grown;
      cap = next;
    }
    out->sizes[out->size_count].glyph = v.glyph;
    out->sizes[out->size_count].size = size;
    out->size_count++;
  }
  return GLAY_OK;
}

/* ---- the assembly ---- */

static int compare_glyphs(const void * a, const void * b) {
  const uint32_t x = ((const GLAY_MathGlyph *)a)->glyph, y = ((const GLAY_MathGlyph *)b)->glyph;
  return (x > y) - (x < y);
}

/* Give `out->parts` (their glyphs set) the metrics of their glyphs, and the assembly its cross-axis ones. Each distinct
   glyph is read once, so that a list of one intricate glyph repeated does not read it each time. `*valid` false: a part's
   glyph cannot be read. `ink`: the parts' advances are their glyphs' own size along the axis, there being no table. */
static GLAY_Result measure_parts(const GLAY_MathFont * font, GLAY_MathConstruction * out, bool ink, bool * valid, bool * clamped,
    GLAY_Error * error) {
  const GLAY_Allocator * a = font->a;
  GLAY_MathGlyph * glyphs = (GLAY_MathGlyph *)a->calloc_fn(a->ctx, out->part_count, sizeof *glyphs);
  size_t distinct = 0;
  GLAY_Result r = GLAY_OK;
  if (!glyphs) {
    return oom(error);
  }
  for (size_t i = 0; i < out->part_count; i++) {
    glyphs[i].glyph = out->parts[i].glyph;
  }
  if (out->part_count > 1) {
    qsort(glyphs, out->part_count, sizeof *glyphs, &compare_glyphs);
  }
  *valid = true;
  for (size_t i = 0; r == GLAY_OK && *valid && i < out->part_count; i++) {
    const uint32_t glyph = glyphs[i].glyph;
    if (!distinct || glyphs[distinct - 1].glyph != glyph) {
      GLAY_MathGlyph * g = &glyphs[distinct++];
      r = glay__math_glyph_read(font, glyph, valid, g, clamped, error);
      if (r == GLAY_OK && *valid) {
        if (distinct == 1) {
          out->assembly_ascent = g->ascent;
          out->assembly_descent = g->descent;
        }
        out->assembly_width = glay_unit_max_of(out->assembly_width, g->advance);
        out->assembly_ascent = glay_unit_max_of(out->assembly_ascent, g->ascent);
        out->assembly_descent = glay_unit_max_of(out->assembly_descent, g->descent);
      }
    }
  }
  for (size_t i = 0; r == GLAY_OK && *valid && i < out->part_count; i++) {
    GLAY_MathPart * p = &out->parts[i];
    GLAY_MathGlyph key;
    const GLAY_MathGlyph * g;
    key.glyph = p->glyph;
    g = (const GLAY_MathGlyph *)bsearch(&key, glyphs, distinct, sizeof *glyphs, &compare_glyphs);
    p->descent = g->descent;
    if (ink) {
      p->full_advance = out->axis == GLAY_MATH_AXIS_BLOCK ? glay_unit_add(g->ascent, g->descent, clamped) : g->advance;
    }
  }
  a->free_fn(a->ctx, glyphs);
  return r;
}

static void drop_assembly(GLAY_MathConstruction * out) {
  out->font.a->free_fn(out->font.a->ctx, out->parts);
  out->parts = NULL;
  out->part_count = 0;
  out->extender_count = 0;
  out->has_assembly = false;
  out->min_overlap = out->max_overlap = glay_unit_zero();
  out->assembly_width = out->assembly_ascent = out->assembly_descent = out->assembly_italic_correction = glay_unit_zero();
}

/*
 * The font's assembly, if "the following conditions are ... satisfied": it has an extender, its extenders grow it, and
 * its connectors reach the least overlap.
 *
 * Two sentences of the text cannot be taken as written, and are read by what a connector is. The last condition names
 * every part, and the greatest overlap takes `startConnectorLength` from every part but the last one and
 * `endConnectorLength` from every part but the first one. But the start of the first part and the end of the last one join
 * nothing, and fonts give them 0 there: as written, 27 of the 32 vertical assemblies of STIX Two Math would be invalid (its
 * parentheses, braces and radical), and the overlap of those left would be 0, under the least overlap that the same text
 * requires. So the two connectors left out, of the condition and of the overlap, are the start of the first part and the
 * end of the last, unless that part is an extender, which a repetition joins to itself.
 */
static GLAY_Result read_font_assembly(const GLAY_MathFont * font, GLAY_MathConstruction * out, bool * clamped, GLAY_Error * error) {
  const GLAY_Allocator * a = font->a;
  const bool vertical = out->axis == GLAY_MATH_AXIS_BLOCK;
  size_t count = 0;
  uint32_t least = 0, connector = UINT32_MAX;
  uint64_t extenders = 0; /* the text's S_Ext, in font units: at most 65,535 parts of 65,535 */
  int32_t italic = 0;
  bool valid = true;
  GFNT_Result got = gfnt_face_math_assembly_count(font->face, out->base.glyph, vertical, &count, NULL);
  GLAY_Result r;
  if (got != GFNT_OK || !count || count > out->max_glyphs ||
      gfnt_face_math_min_connector_overlap(font->face, &least, NULL) != GFNT_OK) {
    return GLAY_OK;
  }
  out->parts = (GLAY_MathPart *)a->calloc_fn(a->ctx, count, sizeof *out->parts);
  if (!out->parts) {
    return oom(error);
  }
  out->part_count = count;
  for (size_t i = 0; valid && i < count; i++) {
    GFNT_MathPart p;
    bool extender;
    if (gfnt_face_math_assembly_part_at(font->face, out->base.glyph, vertical, i, &p, NULL) != GFNT_OK) {
      valid = false;
      break;
    }
    extender = (p.flags & GFNT_MATH_PART_EXTENDER) != 0;
    if ((i || extender) && p.start_connector_length < connector) {
      connector = p.start_connector_length;
    }
    if ((i + 1 < count || extender) && p.end_connector_length < connector) {
      connector = p.end_connector_length;
    }
    if (extender) {
      out->extender_count++;
      extenders += p.full_advance;
    }
    out->parts[i].glyph = p.glyph;
    out->parts[i].extender = extender;
    out->parts[i].full_advance = glay__math_scale(font, p.full_advance, clamped);
  }
  /* "N_Ext > 0", "S_Ext,NonOverlapping > 0", and the connectors "at least o_min". */
  valid = valid && out->extender_count && extenders > (uint64_t)least * out->extender_count && connector >= least;
  if (valid) {
    got = gfnt_face_math_assembly_italics_correction(font->face, font->variation, out->base.glyph, vertical, &italic, NULL);
    if (got == GFNT_ERR_OOM) {
      return oom(error);
    }
    if (got == GFNT_OK) {
      out->assembly_italic_correction = glay__math_scale(font, italic, clamped);
    }
    out->min_overlap = glay__math_scale(font, least, clamped);
    out->max_overlap = glay__math_scale(font, connector, clamped);
    if ((r = measure_parts(font, out, false, &valid, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if (!valid) {
    drop_assembly(out);
  }
  out->has_assembly = valid;
  return GLAY_OK;
}

/* Turn `*c` into the character whose own glyph `glyph` is: itself, its mirror image where the glyph was found right to left, or
   0 for a variant that is neither's. */
static GLAY_Result assembled_character(const GLAY_MathFont * font, uint32_t * c, uint32_t glyph, GLAY_Error * error) {
  const uint32_t candidates[2] = {*c, *c ? guni_bidi_mirror(*c) : 0};
  *c = 0;
  for (size_t i = 0; i < 2 && candidates[i]; i++) {
    bool found = false;
    uint32_t own = 0;
    GLAY_Result r = glay__math_glyph_for_char(font, candidates[i], false, &found, &own, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (found && own == glyph) {
      *c = candidates[i];
      break;
    }
  }
  return GLAY_OK;
}

/* The assembly the text lists for the character, of the first available font's own glyphs: no variants, no overlap, and
   "all the glyph IDs and metrics ... deduced from Unicode code points". */
static GLAY_Result read_unicode_assembly(const GLAY_MathFont * font, uint32_t c, GLAY_MathConstruction * out, bool * clamped,
    GLAY_Error * error) {
  const GLAY_Allocator * a = font->a;
  const UnicodeAssembly * u;
  uint32_t characters[5];
  size_t count = 0;
  bool valid = true, grows = false;
  GLAY_Result r = assembled_character(font, &c, out->base.glyph, error);
  if (r != GLAY_OK) {
    return r;
  }
  u = c ? unicode_assembly(c, out->axis) : NULL;
  if (!u) {
    return GLAY_OK;
  }
  /* "A (non-extender) bottom/left character. Followed by an extender character. Optionally followed by this: Optionally, a
     (non-extender) middle character and the same extender character previously mentioned. A (non-extender) top/right
     character." */
  characters[count++] = u->first;
  characters[count++] = u->extender;
  if (u->middle) {
    characters[count++] = u->middle;
    characters[count++] = u->extender;
  }
  if (u->last) {
    characters[count++] = u->last;
  }
  if (count > out->max_glyphs) {
    return GLAY_OK;
  }
  out->parts = (GLAY_MathPart *)a->calloc_fn(a->ctx, count, sizeof *out->parts);
  if (!out->parts) {
    return oom(error);
  }
  out->part_count = count;
  for (size_t i = 0; valid && i < count; i++) {
    if ((r = glay__math_glyph_for_char(font, characters[i], false, &valid, &out->parts[i].glyph, error)) != GLAY_OK) {
      return r;
    }
    out->parts[i].extender = i == 1 || i == 3;
    out->extender_count += out->parts[i].extender;
  }
  if (valid && (r = measure_parts(font, out, true, &valid, clamped, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; valid && i < count; i++) {
    grows = grows || (out->parts[i].extender && glay_unit_cmp(out->parts[i].full_advance, glay_unit_zero()) > 0);
  }
  if (!valid || !grows) {
    drop_assembly(out);
    return GLAY_OK;
  }
  out->has_assembly = out->unicode = true;
  return GLAY_OK;
}

GLAY_Result glay__math_construction_read(const GLAY_MathFont * font, uint32_t glyph, uint32_t c, GLAY_MathAxis axis,
    uint32_t max_glyphs, GLAY_MathConstruction * out, bool * clamped, GLAY_Error * error) {
  bool found = false;
  size_t variants = 0;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  out->font = *font;
  out->axis = axis;
  out->max_glyphs = max_glyphs < INT32_MAX ? max_glyphs : INT32_MAX;
  r = glay__math_glyph_read(font, glyph, &found, &out->base, clamped, error);
  if (r == GLAY_OK && found) {
    out->has_base = true;
    out->preferred_inline_size = out->base.advance;
    if (font->has_variants) {
      if (gfnt_face_math_variant_count(font->face, glyph, axis == GLAY_MATH_AXIS_BLOCK, &variants, NULL) == GFNT_OK && variants) {
        r = read_variants(font, out, variants, clamped, error);
      }
      if (r == GLAY_OK) {
        r = read_font_assembly(font, out, clamped, error);
      }
    }
    else {
      r = read_unicode_assembly(font, c, out, clamped, error);
    }
  }
  if (r != GLAY_OK) {
    glay__math_construction_free(out);
    return r;
  }
  /* "If there is not any MathGlyphConstruction table ... for the given glyph then exit with failure". One that holds
     nothing that can be used stretches the glyph to itself, which is what laying it out as text does. */
  out->exists = out->has_variant || out->has_assembly;
  for (size_t i = 0; i < out->part_count; i++) {
    *(out->parts[i].extender ? &out->extender_size : &out->other_size) += raw(out->parts[i].full_advance);
  }
  if (out->has_assembly && axis == GLAY_MATH_AXIS_BLOCK) {
    out->preferred_inline_size = glay_unit_max_of(out->preferred_inline_size, out->assembly_width);
  }
  return GLAY_OK;
}

void glay__math_construction_free(GLAY_MathConstruction * construction) {
  if (!construction) {
    return;
  }
  if (construction->font.a) {
    const GLAY_Allocator * a = construction->font.a;
    a->free_fn(a->ctx, construction->sizes);
    a->free_fn(a->ctx, construction->parts);
  }
  memset(construction, 0, sizeof *construction);
}

/* ---- to a size ---- */

static void assemble(const GLAY_MathConstruction * c, int64_t target, GLAY_MathStretched * out, bool * clamped) {
  const int64_t extenders = (int64_t)c->extender_count, others = (int64_t)c->part_count - extenders;
  const int64_t least = raw(c->min_overlap);
  const int64_t s_ext = c->extender_size, s_non = c->other_size;
  int64_t growth, repeat = 0, most, glyphs, size, overlap = 0, deeper = 0;
  /* r_min: "the maximum between 0 and the ceiling of ((T - S_NonExt + o_min (N_NonExt - 1)) / S_Ext,NonOverlapping)". */
  growth = s_ext - least * extenders;
  if (target - s_non + least * (others - 1) > 0) {
    /* Extenders that grow in font units may not at a size where they round to nothing: one of each, then. */
    repeat = growth > 0 ? glay_unit_div_(target - s_non + least * (others - 1), growth, GLAY_ROUND_UP) : 1;
  }
  if (!repeat && !others) {
    repeat = 1; /* the formula's assembly of no glyphs, of a size o_min */
  }
  most = ((int64_t)c->max_glyphs - others) / extenders;
  if (repeat > most) {
    repeat = most;
  }
  glyphs = others + repeat * extenders;
  size = s_non + repeat * s_ext;
  if (glyphs > 1) {
    /* o_max: the overlap "splitting evenly the extra size", but no more than the connectors allow. What the split leaves of
       it, less than 1/64 px each, goes to the first glyphs, so that the size is the target. Not less than o_min, which it can
       only be when `most` cut the repetitions. */
    overlap = glay_unit_div_(size - target, glyphs - 1, GLAY_ROUND_DOWN);
    deeper = size - target - overlap * (glyphs - 1);
    if (overlap >= raw(c->max_overlap)) {
      overlap = raw(c->max_overlap);
      deeper = 0;
    }
    if (overlap < least) {
      overlap = least;
      deeper = 0;
    }
    size -= overlap * (glyphs - 1) + deeper;
  }
  out->parts = c->parts;
  out->part_count = c->part_count;
  out->repeat = (uint32_t)repeat;
  out->overlap = glay_unit_from_raw(overlap, clamped);
  out->deeper = (uint32_t)deeper;
  out->covers = size >= target;
  out->italic_correction = c->assembly_italic_correction;
  if (c->axis == GLAY_MATH_AXIS_BLOCK) {
    out->width = c->assembly_width;
    out->ascent = glay_unit_from_raw(size, clamped);
  }
  else {
    out->width = glay_unit_from_raw(size, clamped);
    out->ascent = c->assembly_ascent;
    out->descent = c->assembly_descent;
  }
}

static void one_glyph(const GLAY_MathGlyph * g, bool covers, GLAY_MathStretched * out) {
  out->glyph = g->glyph;
  out->width = g->advance;
  out->ascent = g->ascent;
  out->descent = g->descent;
  out->italic_correction = g->italic_correction;
  out->covers = covers;
}

bool glay__math_unstretched(const GLAY_MathConstruction * c, GLAY_Unit target, GLAY_MathStretched * out) {
  memset(out, 0, sizeof *out);
  if (!c->has_base) {
    return false;
  }
  out->axis = c->axis;
  one_glyph(&c->base, (c->axis == GLAY_MATH_AXIS_BLOCK ? raw(c->base.ascent) + raw(c->base.descent) : raw(c->base.advance)) >= raw(target), out);
  return true;
}

GLAY_Result glay__math_stretch(const GLAY_MathConstruction * c, GLAY_Unit target, GLAY_MathStretched * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_MathGlyph g;
  bool found = false;
  size_t lo = 0, hi;
  GLAY_Result r;
  int64_t base;
  memset(out, 0, sizeof *out);
  if (!c->exists) {
    glay__error_set(error, GLAY_ERR_INVALID, "The font has nothing to stretch this glyph with", "construction");
    return GLAY_ERR_INVALID;
  }
  out->axis = c->axis;
  target = glay_unit_max_of(target, glay_unit_zero());
  /* "If the glyph's advance width (respectively height) is at least T". */
  base = c->axis == GLAY_MATH_AXIS_BLOCK ? raw(c->base.ascent) + raw(c->base.descent) : raw(c->base.advance);
  if (base >= raw(target)) {
    one_glyph(&c->base, true, out);
    return GLAY_OK;
  }
  /* "If one MathGlyphVariantRecord.advanceMeasurement is at least T": the first, in sizes that only grow. */
  hi = c->size_count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (glay_unit_cmp(c->sizes[mid].size, target) < 0) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  if (lo == c->size_count && c->has_assembly) {
    assemble(c, raw(target), out, clamped);
    return GLAY_OK;
  }
  /* "If none of the stretch options above allowed to cover the target size T, then choose last one that was tried". */
  r = glay__math_glyph_read(&c->font, lo < c->size_count ? c->sizes[lo].glyph : c->last_variant, &found, &g, clamped, error);
  if (r == GLAY_OK) {
    one_glyph(&g, lo < c->size_count, out);
  }
  return r;
}

/* The glyph's ink as its box has it. */
static void box_of(GLAY_MathGlyph * g, bool * clamped) {
  g->ascent = glay__math_ink_px(g->ascent, clamped);
  g->descent = glay__math_ink_px(g->descent, clamped);
}

/* Take the glyph, whatever `out` held. */
static void take(const GLAY_MathConstruction * c, const GLAY_MathGlyph * g, GLAY_MathStretched * out) {
  memset(out, 0, sizeof *out);
  out->axis = c->axis;
  one_glyph(g, true, out);
}

static bool box_covers(const GLAY_MathGlyph * g, GLAY_Unit target) {
  return raw(g->ascent) + raw(g->descent) >= raw(target);
}

GLAY_Result glay__math_stretch_boxed(const GLAY_MathConstruction * c, GLAY_Unit target, GLAY_MathStretched * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_MathGlyph g = c->base;
  GLAY_Result r = glay__math_stretch(c, target, out, clamped, error);
  bool found = false, any = false;
  size_t at = c->size_count;
  if (r != GLAY_OK) {
    return r;
  }
  if (c->axis == GLAY_MATH_AXIS_BLOCK) {
    box_of(&g, clamped);
    if (box_covers(&g, target)) {
      take(c, &g, out);
      return GLAY_OK;
    }
    /* From the first variant that is long enough by its AdvanceMeasurement, which a box is within two px of: back over those
       whose boxes cover the target too, or on to one whose box does. */
    at = 0;
    for (size_t hi = c->size_count; at < hi;) {
      const size_t mid = at + (hi - at) / 2;
      if (glay_unit_cmp(c->sizes[mid].size, target) < 0) {
        at = mid + 1;
      }
      else {
        hi = mid;
      }
    }
    for (size_t i = at; i-- > 0;) {
      if ((r = glay__math_glyph_read(&c->font, c->sizes[i].glyph, &found, &g, clamped, error)) != GLAY_OK) {
        return r;
      }
      box_of(&g, clamped);
      if (!found || !box_covers(&g, target)) {
        break;
      }
      take(c, &g, out);
      any = true;
    }
    for (size_t i = at; !any && i < c->size_count; i++) {
      if ((r = glay__math_glyph_read(&c->font, c->sizes[i].glyph, &found, &g, clamped, error)) != GLAY_OK) {
        return r;
      }
      box_of(&g, clamped);
      if (found && box_covers(&g, target)) {
        take(c, &g, out);
        any = true;
      }
    }
    if (any) {
      return GLAY_OK;
    }
    if (at < c->size_count && c->has_assembly) {
      memset(out, 0, sizeof *out);
      out->axis = c->axis;
      assemble(c, raw(target), out, clamped);
      return GLAY_OK;
    }
  }
  /* Across the axis an assembly's ink is that of its glyphs; along it, a sum of advances. */
  if (!out->part_count || c->axis == GLAY_MATH_AXIS_INLINE) {
    out->ascent = glay__math_ink_px(out->ascent, clamped);
    out->descent = glay__math_ink_px(out->descent, clamped);
  }
  return GLAY_OK;
}

/* ---- the glyphs ---- */

size_t glay__math_glyph_count(const GLAY_MathStretched * s) {
  size_t count = s->part_count ? 0 : 1;
  for (size_t i = 0; i < s->part_count; i++) {
    count += s->parts[i].extender ? s->repeat : 1;
  }
  return count;
}

void glay__math_walk_init(GLAY_MathWalk * walk, const GLAY_MathStretched * s) {
  memset(walk, 0, sizeof *walk);
  walk->s = s;
  walk->deeper = s->deeper;
}

bool glay__math_walk_next(GLAY_MathWalk * walk, GLAY_MathPiece * out, bool * clamped) {
  const GLAY_MathStretched * s = walk->s;
  const GLAY_MathPart * p;
  if (!s->part_count) {
    if (walk->done) {
      return false;
    }
    walk->done = 1;
    out->glyph = s->glyph;
    out->x = out->y = glay_unit_zero();
    return true;
  }
  while (walk->part < s->part_count && walk->done >= (s->parts[walk->part].extender ? s->repeat : 1)) {
    walk->part++;
    walk->done = 0;
  }
  if (walk->part == s->part_count) {
    return false;
  }
  p = &s->parts[walk->part];
  walk->done++;
  out->glyph = p->glyph;
  if (s->axis == GLAY_MATH_AXIS_BLOCK) {
    /* "so that its (left, bottom) coordinates are at position (x, y)": the bottom of its ink, not its baseline. */
    out->x = glay_unit_zero();
    out->y = glay_unit_from_raw(-walk->at - raw(p->descent), clamped);
  }
  else {
    out->x = glay_unit_from_raw(walk->at, clamped);
    out->y = glay_unit_zero();
  }
  walk->at += raw(p->full_advance) - raw(s->overlap);
  if (walk->deeper) {
    walk->deeper--;
    walk->at--;
  }
  return true;
}
