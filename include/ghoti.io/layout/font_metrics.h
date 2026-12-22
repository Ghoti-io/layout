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
 * @file font_metrics.h
 *
 * markup's font-metric callbacks answered from the caller's fonts (design.md §12, "Font-relative lengths").
 *
 * markup computes `ex`, `ch`, `cap`, `ic` and `lh` (and their root forms `rex`, `rch`, `rcap`, `ric`, `rlh`) from
 * two callbacks of its environment (GMARK_CSS_Environment::font_metric and ::normal_line_height), and when one is
 * absent or declines it uses what CSS Values 4 §6.1.1 says to assume (0.5em for `ex`, and so on) and marks every
 * value made from the assumption (gmark_css_computed_assumed()), which a context refuses. A ::GLAY_FontMetrics
 * answers those callbacks from a ::GLAY_Fonts table, the same table the context sets text in, so that only a unit of a font
 * the table has no face for is assumed and marked. A face that was matched and lacks a metric is answered with the value the
 * section gives for that case, which is a value of the font and is not marked.
 *
 * It answers, in the faces the table matches for the query's font (its family list, weight, width and slant):
 *
 * - `ex`: the `OS/2` table's `sxHeight` of the first face (the first available font: the first whose `unicode-range` has the space), moved to the face's
 *   variation by `MVAR`'s `xhgt`. A face with no `OS/2`, one before version 2, or an `sxHeight` of zero is measured
 *   instead, at the face's variation: the top of its "x", or where it maps none the heuristic CSS Values 4 gives, the top
 *   of the bounding box of its "o" less how far that glyph extends below the baseline. A face with neither letter, or
 *   whose letter has an empty outline or one font cannot read, is 0.5em.
 * - `cap`: `sCapHeight`, by `cpht`, likewise, measured from the "H" where there is no field. Where there is none
 *   either, the callback declines and markup asks for the ascent, which is answered
 *   from the first face's line metrics (the font's own choice of table, as inline layout reads them): the
 *   specification's own value ("the font's ascent must be used"), which markup does not mark.
 * - `ch` and `ic`: the advance of U+0030 and of U+6C34 in the first face whose `cmap` maps it, at that face's
 *   variation. Where no listed face maps it (the table's fallback provider is not asked), `ch` is 0.5em, or 1em where "0"
 *   would be set upright, and `ic` 1em. The advance is the horizontal one (`hmtx`, `HVAR`) unless the glyph is set upright: in `vertical-rl` and `vertical-lr`, U+6C34
 *   under `text-orientation: mixed` or `upright` and "0" under `upright`. An upright glyph's advance is the one down
 *   the line that inline layout sets it with, shaped top to bottom: `vmtx`, and for a face without it the height
 *   of the face's line.
 * - `lh` of `line-height: normal`: the first face's ascent, descent and line gap, as inline layout uses them.
 * - `font-size: math` (GMARK_CSS_Environment::math_constants): the first face's OpenType `MATH` table, its
 *   `scriptPercentScaleDown` and `scriptScriptPercentScaleDown` at the face's variation; a face without the table
 *   answers that it has none (each level then scales by 0.71, MathML Core's value, unmarked), and a table the font
 *   library cannot read declines.
 *
 * A query whose font matches no face, or that names no family (markup asks for a root unit while the root's own
 * style is being computed), declines every metric. A failure of the table's `match` (or memory) declines the query
 * and is kept: glay_font_metrics_status() returns it, and a context given the object fails its next layout with it.
 *
 * The object keeps no record of what it declined: markup's marks follow an assumed value into the styles that
 * inherit it, the custom properties that carry it and the animations made from it, where a record by element could
 * not. A condition is no part of a style and is not marked: a `@container` query's assumption is reported with the
 * element that read it, and a media query's with the rules (the styled tree's `media_assumed`); a context refuses
 * both. A media query measures the initial font, which the caller's media environment answers.
 *
 * The object is single threaded, as markup's computations are, and must outlive every compute context and CSSOM
 * document whose environment it filled.
 */

#ifndef GHOTI_IO_GLAY_FONT_METRICS_H
#define GHOTI_IO_GLAY_FONT_METRICS_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/markup/css/css_element.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The callbacks' state (the struct is private). */
typedef struct GLAY_FontMetrics GLAY_FontMetrics;

/**
 * @brief Make the callbacks' state over a copy of `fonts`.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no `fonts` or `out`, a table without its size or `match`); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_font_metrics_create(const GLAY_Fonts * fonts, const GLAY_Allocator * allocator,
    GLAY_FontMetrics ** out, GLAY_Error * error);

/** @brief Free the object. NULL is accepted. */
GLAY_API void glay_font_metrics_destroy(GLAY_FontMetrics * metrics);

/**
 * @brief Set an environment's `font_metric`, `normal_line_height` and (where its `size` reaches the field)
 * `math_constants` to the object's callbacks, and its `user` to the object.
 *
 * The ascent and the line height are of metrics on whole device pixels, as text laid out in the face has them, at the
 * environment's `device_pixel_ratio` as it is now: set it before this call, and call again when it changes.
 *
 * `user` is passed to every callback of the environment, so an environment whose `user` is already another's is
 * refused rather than taken over.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no object or environment, an environment `size` too small to hold the two
 *   callbacks, or a `user` already set to something else, naming `user`).
 */
GLAY_API GLAY_Result glay_font_metrics_environment(GLAY_FontMetrics * metrics, GMARK_CSS_Environment * env, GLAY_Error * error);

/** @brief Forget the kept failure (the cache of the table's answers is kept). NULL is accepted. */
GLAY_API void glay_font_metrics_clear(GLAY_FontMetrics * metrics);

/**
 * @brief The first failure inside a callback since the object was made or cleared: ::GLAY_OK, or the table's
 * `match` result, ::GLAY_ERR_INVALID or ::GLAY_ERR_CORRUPT for its answer, ::GLAY_ERR_OOM; `error` (when given)
 * receives its message and field. ::GLAY_ERR_INVALID for a NULL object.
 */
GLAY_API GLAY_Result glay_font_metrics_status(const GLAY_FontMetrics * metrics, GLAY_Error * error);

/**
 * @brief The refusal's feature for one bit of GMARK_CSS_Assumed_Metric (css_computed.h): `ex units without the font's
 * metric`, for a root form's bit `rex units without the font's metric`, and for GMARK_CSS_ASSUMED_MATH `font-size: math
 * without the font's MATH constants`. NULL for 0, for more than one bit and for a bit that is none. Static.
 */
GLAY_API const char * glay_font_metric_feature(uint32_t bit);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FONT_METRICS_H
