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
 * absent or declines it uses what CSS Values 4 §6.1.1 says to assume (0.5em for `ex`, and so on) with nothing in
 * the style to say so. A ::GLAY_FontMetrics answers those callbacks from a ::GLAY_Fonts table, the same table the
 * context sets text in, and records each query it declined, so that a layout can refuse a style that holds an assumed
 * value (::GLAY_ContextOptions::font_metrics).
 *
 * It answers, in the faces the table matches for the query's font (its family list, weight, width and slant):
 *
 * - `ex`: the `OS/2` table's `sxHeight` of the first face (the first available font), moved to the face's
 *   variation by `MVAR`'s `xhgt`. A face with no `OS/2`, one before version 2, or an `sxHeight` of zero is measured
 *   instead, by the heuristic CSS Values 4 gives: the top of the bounding box of its lowercase "o", less how far that
 *   glyph extends below the baseline, at the face's variation. A face that maps no "o", or whose "o" has an empty
 *   outline or one font cannot read, declines.
 * - `cap`: `sCapHeight`, by `cpht`, likewise, measured from the uppercase "O" where there is no field. Where it
 *   declines markup asks for the ascent, which is answered
 *   from the first face's line metrics (the font's own choice of table, as inline layout reads them): the
 *   specification's own value ("the font's ascent must be used"), recorded as a fallback and not as an assumption.
 * - `ch` and `ic`: the advance of U+0030 and of U+6C34 in the first face whose `cmap` maps it, at that face's
 *   variation (`hmtx`, `HVAR`). No listed face mapping it declines (the table's fallback provider is not asked). An
 *   advance in the vertical axis (`ch` set upright; `ic` in any vertical writing mode, where the query cannot tell
 *   `mixed` from `sideways`) is declined: font has no reader for `vmtx`.
 * - `lh` of `line-height: normal`: the first face's ascent, descent and line gap, as inline layout uses them.
 *
 * A query whose font matches no face, or that names no family (markup asks for a root unit while the root's own
 * style is being computed), declines every metric. A failure of the table's `match` (or memory) declines the query
 * and is kept: glay_font_metrics_status() returns it, and a context given the object fails its next layout with it.
 *
 * **The record.** A decline is recorded against the query's element (GMARK_CSS_Font_Query::element): the element
 * whose style is being computed for a local unit, and NULL for a root unit (markup asks those of the root's font
 * with no element). The record is kept for the object's life: a style that no longer uses the unit after a change is
 * still recorded until glay_font_metrics_clear(), after which the caller has the styles computed again
 * (gmark_cssom_document_environment_changed()).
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

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The callbacks' state and record (the struct is private). */
typedef struct GLAY_FontMetrics GLAY_FontMetrics;

/** @brief A font-relative unit whose metric the callbacks answer; a set of them is a mask of GLAY_FONT_METRIC_BIT(). */
typedef enum GLAY_FontMetricUnit {
  GLAY_FONT_METRIC_EX = 0, ///< `ex` (`rex`): the x-height.
  GLAY_FONT_METRIC_CH,     ///< `ch` (`rch`): the advance of "0".
  GLAY_FONT_METRIC_CAP,    ///< `cap` (`rcap`): the cap height.
  GLAY_FONT_METRIC_IC,     ///< `ic` (`ric`): the advance of U+6C34.
  GLAY_FONT_METRIC_LH,     ///< `lh` (`rlh`) of `line-height: normal`.
  GLAY_FONT_METRIC_COUNT   ///< How many; not a unit.
} GLAY_FontMetricUnit;

/** @brief The bit of a unit in a mask. */
#define GLAY_FONT_METRIC_BIT(unit) (1u << (unsigned)(unit))

/**
 * @brief Make the callbacks' state over a copy of `fonts`.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no `fonts` or `out`, a table without its size or `match`); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_font_metrics_create(const GLAY_Fonts * fonts, const GLAY_Allocator * allocator,
    GLAY_FontMetrics ** out, GLAY_Error * error);

/** @brief Free the object and its record. NULL is accepted. */
GLAY_API void glay_font_metrics_destroy(GLAY_FontMetrics * metrics);

/**
 * @brief Set an environment's `font_metric` and `normal_line_height` to the object's callbacks, and its `user` to the
 * object.
 *
 * `user` is passed to every callback of the environment, so an environment whose `user` is already another's is
 * refused rather than taken over.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no object or environment, an environment `size` too small to hold the two
 *   callbacks, or a `user` already set to something else, naming `user`).
 */
GLAY_API GLAY_Result glay_font_metrics_environment(GLAY_FontMetrics * metrics, GMARK_CSS_Environment * env, GLAY_Error * error);

/**
 * @brief The units whose metric was declined for `element`, so that markup used an assumed value: a mask of
 * GLAY_FONT_METRIC_BIT(). `element` NULL: the root units' (`rex` and the others). 0 for a NULL object.
 */
GLAY_API unsigned glay_font_metrics_assumed(const GLAY_FontMetrics * metrics, const void * element);

/**
 * @brief The units whose metric was the specification's fallback for `element` (`cap` taken from the ascent): a mask
 * of GLAY_FONT_METRIC_BIT(). Not an assumption, and not refused. `element` NULL: the root units'.
 */
GLAY_API unsigned glay_font_metrics_fell_back(const GLAY_FontMetrics * metrics, const void * element);

/** @brief Forget the record and the kept failure (the cache of the table's answers is kept). NULL is accepted. */
GLAY_API void glay_font_metrics_clear(GLAY_FontMetrics * metrics);

/**
 * @brief The first failure inside a callback since the object was made or cleared: ::GLAY_OK, or the table's
 * `match` result, ::GLAY_ERR_INVALID or ::GLAY_ERR_CORRUPT for its answer, ::GLAY_ERR_OOM; `error` (when given)
 * receives its message and field. ::GLAY_ERR_INVALID for a NULL object.
 */
GLAY_API GLAY_Result glay_font_metrics_status(const GLAY_FontMetrics * metrics, GLAY_Error * error);

/**
 * @brief The refusal's feature for a unit whose metric was assumed: `ex units without the font's metric`, or for the
 * root form (`root` true) `rex units without the font's metric`. NULL for a unit outside the enumeration. Static.
 */
GLAY_API const char * glay_font_metric_feature(GLAY_FontMetricUnit unit, bool root);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FONT_METRICS_H
