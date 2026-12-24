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
 * The caller's fonts, asked once per query (design.md §12, "Fonts"): a query made from a computed font (its family
 * list, weight, width and slant), and a cache of the table's answers, one per distinct query, kept until the cache
 * is freed. Inline layout and the font-metric callbacks (font_metrics.h) each keep one.
 */

#ifndef GHOTI_IO_GLAY_FONTS_INTERNAL_H
#define GHOTI_IO_GLAY_FONTS_INTERNAL_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/markup/css/css_value.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** One font query's answer, as a cache keeps it. */
typedef struct GLAY_FontEntry {
  GLAY_FontMatch match;
  size_t first;   ///< The index of its first available font (CSS Fonts 4), which the metrics are of.
  double ascent;  ///< That face's ascent (font-wide metrics), in ems of the font size: as it is used (GLAY_FontKey::size_adjust).
  double descent; ///< Its descent, positive, in ems.
  double gap;     ///< Its line gap, in ems.
  double own_ascent, own_descent, own_gap; ///< The three before `size-adjust` and `font-size-adjust`.
} GLAY_FontEntry;

/** A computed font as a query: what the table is asked, and what the cache's key is made of. */
typedef struct GLAY_FontKey {
  const GMARK_CSS_Value * family; ///< The computed `font-family`: a comma-separated list, or one family. Not NULL.
  bool has_weight;                ///< `weight` is given; else the query's default.
  double weight;
  bool has_width;                 ///< `width` (a percentage) is given; else the query's default.
  double width;
  GFNT_Slant slant;
  bool italic_not_oblique;        ///< `font-synthesis-style: oblique-only`: an oblique face is not taken for an italic one.
  bool oblique_angle_set;         ///< `oblique_angle` (degrees) is given.
  double oblique_angle;
  const GMARK_CSS_Value * size_adjust; ///< The computed `font-size-adjust`, which the entry's line metrics then have, or NULL: `none`.
} GLAY_FontKey;

/** A cache of the table's answers. Zeroed and with no table, it answers no face to every query. */
typedef struct GLAY_FontCache {
  const GLAY_Allocator * a;
  bool has_fonts;
  GLAY_Fonts fonts;
  struct GLAY_FontSlot * slots;
  size_t cap, count;
} GLAY_FontCache;

/** What `size-adjust` multiplies a face's glyphs and metrics by (CSS Fonts 5), 1 for a face without it: the font library answers
 *  in the face's units, before it. The metrics of a ::GLAY_FontEntry have it. */
double glay__face_scale(const GFNT_Face * face);

/** The ascent, descent and line gap of an entry's first face at a size, px. */
typedef struct GLAY_FontLine {
  double ascent, descent, gap;
} GLAY_FontLine;

/**
 * The line metrics of the first face of `f` at `size` px, on a display of `dpr` device pixels to the CSS pixel: each at
 * its nearest whole device pixel, as text laid out in the face has them (GLAYINLINE_TextStyle::metrics_step, whose
 * rounding this is; design.md §12, "Font metrics on device pixels").
 */
GLAY_FontLine glay__font_line(const GLAY_FontEntry * f, double size, double dpr);

/**
 * The size face `face` of `f` is set at, over the `font-size`, under the computed `font-size-adjust` `adjust` (NULL: the
 * initial value): glayinline_face_size(), so `size-adjust` is in it. `*found` false: there is no such size, one too large
 * among them.
 */
GLAY_Result glay__face_factor(const GLAY_FontEntry * f, size_t face, const GMARK_CSS_Value * adjust, bool * found, double * factor,
    GLAY_Error * error);

/** glay__font_line() of the first face at the size `used` that glay__face_factor() gives it. */
GLAY_FontLine glay__font_line_used(const GLAY_FontEntry * f, double used, double dpr);

/** Of the leading `rest` px of a line (negative where the font is taller), the part over the text: the whole device
 *  pixels at or below its half. What is under the text is the rest of it. */
double glay__leading_over(double rest, double dpr);

/** Copy `fonts`, whose `size` covers at least `provider`, into `out`: a shorter struct's later members are NULL. */
void glay__fonts_copy(GLAY_Fonts * out, const GLAY_Fonts * fonts);

/** The faces the table's `match` gives the generic family `name`, as glay__font_cache_find(). */
GLAY_Result glay__font_cache_generic(GLAY_FontCache * cache, const char * name, const GLAY_FontEntry ** out, GLAY_Error * error);

/** Check `fonts` (NULL: none) and keep a copy. ::GLAY_ERR_INVALID naming `fonts` for a table without its size or `match`. */
GLAY_Result glay__font_cache_init(GLAY_FontCache * cache, const GLAY_Fonts * fonts, const GLAY_Allocator * a, GLAY_Error * error);
void glay__font_cache_free(GLAY_FontCache * cache);

/**
 * The faces `key` matches, from the cache or the table. `*out` NULL: no face matches (or there is no table). Fails
 * with what the table's `match` returns, ::GLAY_ERR_INVALID for an answer naming a face it did not give,
 * ::GLAY_ERR_CORRUPT for a first face with no line metrics, ::GLAY_ERR_OOM.
 */
GLAY_Result glay__font_cache_find(GLAY_FontCache * cache, const GLAY_FontKey * key, const GLAY_FontEntry ** out,
    GLAY_Error * error);

/** glay_context_font_for() of a cache; `query` and `out` are not NULL. */
GLAY_Result glay__font_for(GLAY_FontCache * cache, const GFNT_FontQuery * query, uint32_t codepoint, GFNT_Tag language,
    GLAY_FontFor * out, GLAY_Error * error);

/**
 * The x-height (`cap` false) or the cap height (`cap` true) of the first face of `f`, at its variation, in ems (CSS Values
 * 4, the `ex` and `cap` units): glayinline_face_height(), so that `ex`, `vertical-align: middle` and `font-size-adjust` have
 * one number. `*found` false: neither a table nor a letter of the face says it, or they cannot be read (which is the
 * specification's "impossible or impractical"). Before `size-adjust` (::glay__face_scale()). ::GLAY_ERR_OOM when an outline could not be allocated.
 */
GLAY_Result glay__font_height(const GLAY_FontEntry * f, bool cap, const GLAY_Allocator * a, bool * found, double * em,
    GLAY_Error * error);

/**
 * The advance of `cp` in the first listed face of `f` that maps it, at its variation, in ems (CSS Values 4, the `ch` and
 * `ic` units): the horizontal one, or (`upright`) the one down a vertical line, as text set upright is shaped (`vmtx`,
 * and for a face without it the height of the face's line). `*found` false: none maps it, or the face that does cannot
 * say. `*face` is that face, at whose size (glay__face_factor()) the advance is to be taken. ::GLAY_ERR_OOM when shaping could
 * not allocate.
 */
GLAY_Result glay__font_advance(const GLAY_FontEntry * f, uint32_t cp, bool upright, const GLAY_Allocator * a, bool * found,
    double * em, size_t * face, GLAY_Error * error);

#endif // GHOTI_IO_GLAY_FONTS_INTERNAL_H
