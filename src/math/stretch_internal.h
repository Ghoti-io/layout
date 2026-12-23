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
 * Stretching a glyph (MathML Core, "Size variants for operators (MathVariants)" and "Unicode-based Glyph Assemblies").
 *
 * In two halves, because an operator is stretched more often than its font changes:
 *
 *   1. glay__math_construction_read() reads all that a font can do with one glyph along one axis: the glyph itself, its
 *      larger variants, its assembly. It costs one step for each variant and part the font lists, and an outline for the
 *      glyph and for each distinct part. The caller owns the result, and may keep it as long as the font and size hold.
 *   2. glay__math_stretch() is "the algorithm to shape a stretchy glyph" to a target size: a binary search and a
 *      division, whatever the target.
 *
 * A stretched glyph is one glyph, or an assembly: a run of parts and one repeat count, never a list of the glyphs, since
 * a target size is whatever `minsize` asks for. glay__math_walk_next() gives the glyphs one at a time.
 *
 *     GLAY_MathConstruction c;
 *     r = glay__math_construction_read(&font, glyph, ch, GLAY_MATH_AXIS_BLOCK, GLAY_MATH_MAX_GLYPHS, &c, &clamped, error);
 *     if (r == GLAY_OK && !c.exists) ... "exit with failure": lay the operator out as text
 *     r = glay__math_stretch(&c, target, &s, &clamped, error);
 *     ... s.width, s.ascent, s.descent, s.italic_correction ...
 *     glay__math_construction_free(&c);
 */

#ifndef GHOTI_IO_GLAY_MATH_STRETCH_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_STRETCH_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "font_internal.h"

#include <stddef.h>

/** The axis a glyph is stretched along. */
typedef enum GLAY_MathAxis {
  GLAY_MATH_AXIS_BLOCK = 0, ///< Taller: `vertGlyphConstructionOffsets`.
  GLAY_MATH_AXIS_INLINE     ///< Wider: `horizGlyphConstructionOffsets`.
} GLAY_MathAxis;

/**
 * The most glyphs one assembly is drawn with, for a caller that has no limit of its own: the default of
 * GLAY_Limits::max_math_glyphs, which a layout mode gives. A target that would need more
 * gets as many as this allows, and ::GLAY_MathStretched::covers is false. At the size of a real font's extender (about an
 * em) this is some 16,000 em.
 */
#define GLAY_MATH_MAX_GLYPHS 16384

/** One part of an assembly, in order: from the bottom up (block axis) or left to right (inline axis). */
typedef struct GLAY_MathPart {
  uint32_t glyph;
  GLAY_Unit full_advance; ///< Its size along the axis.
  GLAY_Unit descent;      ///< The bottom of its ink below its own baseline, which places it on the block axis.
  bool extender;          ///< Drawn ::GLAY_MathStretched::repeat times in a row; any other part once.
} GLAY_MathPart;

/** A larger form of the glyph. */
typedef struct GLAY_MathSize {
  uint32_t glyph;
  GLAY_Unit size; ///< `advanceMeasurement`: its size along the axis.
} GLAY_MathSize;

/** What a font can do with one glyph along one axis. Zeroed, it is a construction that does not exist. */
typedef struct GLAY_MathConstruction {
  GLAY_MathFont font;
  GLAY_MathAxis axis;
  bool exists;         ///< False: "exit with failure", there is nothing to stretch the glyph with.
  bool unicode;        ///< Its assembly is made of characters, the font having no `MathVariants` table.
  bool has_base;       ///< The face can read the glyph itself.
  GLAY_MathGlyph base; ///< That glyph, also when `exists` is false (zeroed if the face cannot read it).
  /** "The preferred inline size of a glyph stretched along the block axis"; the glyph's own advance on the inline axis. */
  GLAY_Unit preferred_inline_size;

  GLAY_MathSize * sizes; ///< The variants that are larger than every one before them: no other is ever the first to fit.
  size_t size_count;
  bool has_variant;      ///< The font lists a variant it can read.
  uint32_t last_variant; ///< The last of them, which is taken when none fits and there is no assembly.

  bool has_assembly; ///< A valid one of at most `max_glyphs` parts.
  GLAY_MathPart * parts;
  size_t part_count;
  size_t extender_count;             ///< The text's N_Ext, at least 1.
  int64_t extender_size;             ///< The text's S_Ext, in 1/64 px.
  int64_t other_size;                ///< The text's S_NonExt, in 1/64 px.
  uint32_t max_glyphs;               ///< As given, at most INT32_MAX.
  GLAY_Unit min_overlap;             ///< The text's o_min.
  GLAY_Unit max_overlap;             ///< The least connector length of two parts that join.
  GLAY_Unit assembly_width;          ///< Block axis: the widest part.
  GLAY_Unit assembly_ascent;         ///< Inline axis: the highest part.
  GLAY_Unit assembly_descent;        ///< Inline axis: the deepest part.
  GLAY_Unit assembly_italic_correction;
} GLAY_MathConstruction;

/** A glyph stretched to a target size. */
typedef struct GLAY_MathStretched {
  GLAY_MathAxis axis;
  GLAY_Unit width;             ///< Its inline size.
  GLAY_Unit ascent;            ///< The top of its ink above its baseline.
  GLAY_Unit descent;           ///< The bottom of its ink below its baseline; 0 for an assembly on the block axis.
  GLAY_Unit italic_correction;
  /** Its size along the axis reaches the target. False is not a failure: it is the largest form the font has. */
  bool covers;

  uint32_t glyph;              ///< The one glyph it is, when `part_count` is 0.
  const GLAY_MathPart * parts; ///< The construction's: valid until that is freed. A fragment has to copy them.
  size_t part_count;           ///< 0: not an assembly.
  uint32_t repeat;             ///< How many times each extender is drawn; may be 0.
  GLAY_Unit overlap;           ///< How far each glyph of an assembly reaches into the one before it.
  uint32_t deeper;             ///< So many glyphs, from the second on, reach 1/64 px further: what an even split leaves over.
} GLAY_MathStretched;

/** Where one glyph of a stretched glyph is drawn: its origin, from the left end of the whole's baseline, `y` downwards. */
typedef struct GLAY_MathPiece {
  uint32_t glyph;
  GLAY_Unit x;
  GLAY_Unit y;
} GLAY_MathPiece;

/** A walk over the glyphs of a stretched glyph, in the order the text draws them. */
typedef struct GLAY_MathWalk {
  const GLAY_MathStretched * s;
  size_t part;
  uint32_t done; ///< Repetitions of `part` given.
  uint32_t deeper; ///< GLAY_MathStretched::deeper, less those given.
  int64_t at;    ///< The start of the next glyph along the axis, in 1/64 px.
} GLAY_MathWalk;

/**
 * Read what the font can do with `glyph` along `axis`. `c` is the character `glyph` was found for, by which the Unicode
 * assemblies are listed (0: none); they are used only in a font without a `MathVariants` table. It is the document's
 * character, also where `glyph` was found right to left: a glyph that is the mirrored character's takes that one's assembly,
 * and an `rtlm` variant that is neither character's has none, since the listed parts would face the other way.
 *
 * `max_glyphs` bounds the glyphs of an assembly, and so its parts: an assembly of more parts is not used. It bounds the
 * memory kept for parts; the variants are at most 65,535, by the format.
 *
 * What the font lists and cannot be read is not there: a variant of a missing glyph is passed over, and an assembly with
 * such a part is not valid. Fails with ::GLAY_ERR_OOM only, leaving `*out` zeroed; `*out` is not read.
 */
GLAY_Result glay__math_construction_read(const GLAY_MathFont * font, uint32_t glyph, uint32_t c, GLAY_MathAxis axis,
    uint32_t max_glyphs, GLAY_MathConstruction * out, bool * clamped, GLAY_Error * error);

/** Free what `construction` owns and zero it. NULL and a zeroed one are allowed. */
void glay__math_construction_free(GLAY_MathConstruction * construction);

/**
 * "The algorithm to shape a stretchy glyph" to `target` (a negative one is 0). The construction must exist, else
 * ::GLAY_ERR_INVALID. May read an outline, so ::GLAY_ERR_OOM.
 */
GLAY_Result glay__math_stretch(const GLAY_MathConstruction * construction, GLAY_Unit target, GLAY_MathStretched * out,
    bool * clamped, GLAY_Error * error);

/**
 * The same for an operator, whose box is its ink out to whole device px (glay__math_ink_px()): `*out` has the ink so where it
 * is one glyph, or an assembly on the inline axis, and on the block axis a glyph is as tall as that box when it is compared with
 * the target. An assembly is not rounded along its axis.
 */
GLAY_Result glay__math_stretch_boxed(const GLAY_MathConstruction * construction, GLAY_Unit target, GLAY_MathStretched * out,
    bool * clamped, GLAY_Error * error);

/** The glyph as it is, for what draws it also where the construction does not exist (a radical sign). False: the face cannot
    read it, and `*out` is zeroed. */
bool glay__math_unstretched(const GLAY_MathConstruction * construction, GLAY_Unit target, GLAY_MathStretched * out);

/** How many glyphs a stretched glyph is drawn with: 1, or at most the construction's `max_glyphs`. */
size_t glay__math_glyph_count(const GLAY_MathStretched * s);

/** Begin a walk over `s`, which must outlive it. */
void glay__math_walk_init(GLAY_MathWalk * walk, const GLAY_MathStretched * s);

/** The next glyph. False: there are no more, and `*out` is untouched. */
bool glay__math_walk_next(GLAY_MathWalk * walk, GLAY_MathPiece * out, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_STRETCH_INTERNAL_H
