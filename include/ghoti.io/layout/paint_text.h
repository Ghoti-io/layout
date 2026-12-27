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
 * @file paint_text.h
 *
 * What a painter needs to draw the text of a line, and nothing it would have to work out again: the glyph runs layout
 * set, where `position: relative` and its kin moved each one, the box and the style each is of, the bytes of the box's
 * own text each stands for, the decorations that cross it, the `text-overflow` marks, the block overflow ellipsis, the
 * leaders and the ruby and emphasis annotations of the line, and the styles of the highlight pseudo-elements
 * (`::selection`, `::highlight()` and the others) that no box is made for.
 *
 * A line is the fragment ::GLAY_PAINT_TEXT items name (glay_paint_item::fragment): a child of a block container's
 * fragment with no box. Everything here is read from that fragment, without copying, and is valid as long as the
 * fragment (the layout result) is. Coordinates are the fragment's own, in physical device px with y down and the origin at the
 * line's top left, which is where the glyphs of ::GLAYINLINE_PlacedGlyph are not (they are in the paragraph's):
 * ::GLAY_TextRun::origin_x and ::GLAY_TextRun::origin_y are what to subtract. Every length here is unscaled: the
 * element's effective zoom (::GLAY_TextRun::zoom) multiplies them as it does any computed length.
 *
 * A run is moved by the `position: relative` of every inline box it is in (CSS Positioned Layout 3, 3.3), which moves
 * its text with the box; `text-overflow` moves nothing, and what `position: sticky` does to a box is the paint chain's.
 * ::GLAY_TextRun::dx and ::GLAY_TextRun::dy are that movement, already in the rectangle but not in the glyphs, so a
 * painter that draws the glyphs adds them and one that draws the rectangle does not.
 */

#ifndef GHOTI_IO_GLAY_PAINT_TEXT_H
#define GHOTI_IO_GLAY_PAINT_TEXT_H

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/styled.h>
#include <ghoti.io/layout-inline/layout.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What a run of a line is. */
typedef enum GLAY_TextRunKind {
  GLAY_TEXT_RUN_TEXT = 0,        ///< The text of a text run's box (or of a `::first-letter`, `::before` and the like: a box).
  GLAY_TEXT_RUN_MARKER,          ///< A marker's content (`::marker`); the box is the marker.
  GLAY_TEXT_RUN_ATOMIC,          ///< An atomic inline (a replaced element, an inline block); the box is its. It has no glyphs.
  GLAY_TEXT_RUN_LEADER,          ///< The copies of a `leader()`; the box is the one that generated it (glay_text_leader()).
  GLAY_TEXT_RUN_BLOCK_ELLIPSIS,  ///< The block overflow ellipsis (CSS Overflow 4, `block-ellipsis`): no box of any element's.
  GLAY_TEXT_RUN_INITIAL_LETTER,  ///< The object an initial letter is in its line: the letter itself is drawn from its own fragment.
  GLAY_TEXT_RUN_OTHER,           ///< Any other object (an empty ruby base, a forced break).
  GLAY_TEXT_RUN_HYPHEN,          ///< The hyphen a line that broke inside a word ends with: it stands for no text.
  GLAY_TEXT_RUN_TRUNCATION       ///< The mark layout-inline set where text was cut: it stands for no text.
} GLAY_TextRunKind;

/** @brief A box whose `text-decoration-line` decorates a run (CSS Text Decoration 4, 2.1): the box, or its `::first-line`. */
typedef struct GLAY_TextDecoration {
  const GLAY_Box * box;  ///< The box that decorates.
  const void * style;    ///< The computed style that decorates (a `GMARK_CSS_Computed_Style`): the box's, or with `first_line` its `::first-line`'s.
  bool first_line;       ///< The decoration is the `::first-line` of `box`, drawn just inside the element, over the first formatted line.
  /** In a column, `text-underline-position` with neither `left` nor `right` puts the underline on the right: `box` is in
   * Japanese, Korean or Mongolian (CSS Text Decoration 4, the default style sheet's rules by language). */
  bool underline_right;
  /** The box whose font the lines have their thickness, their place and their percentages of (glay_box_style()); NULL with `first_line`, whose
   * style has it. It is `box` where that is an inline box of the text's block container, and else the block container, whose own anonymous
   * inline box the decoration is propagated to (CSS Text Decoration 4, 2.1). */
  const GLAY_Box * font_box;
} GLAY_TextDecoration;

/** @brief One edge's `text-overflow` mark on a line (CSS Overflow 4), as ::GLAY_TextOverflow has it. */
typedef struct GLAY_TextOverflowMark {
  bool marked;           ///< The line's content overflows this edge and the edge's value puts a mark there.
  double pos;            ///< Where the mark begins along the line, in the line's glyph coordinates: the smaller coordinate, beside what is left of the content. Part of it may lie past the edge, where it is clipped.
  const GLAYINLINE_Line * line; ///< The mark laid out as a paragraph of its own in the block's style: one line, from 0.
  const char * text;     ///< Its text, which `line`'s byte offsets are into.
  size_t length;         ///< Its length in bytes.
} GLAY_TextOverflowMark;

/**
 * @brief What `text-overflow` does on a line (CSS Overflow 4): its marks, at the edge with the smaller coordinate along
 * the line (`low`) and at the other (`high`), and the clusters they hide.
 *
 * A painter leaves out the hidden glyphs, an atomic inline whose run is hidden and an annotation or decoration over hidden
 * bytes, draws each mark at its place, and clips to the line box. Nothing moves.
 */
typedef struct GLAY_TextOverflow {
  GLAY_TextOverflowMark low, high;
  const GLAYINLINE_HiddenCluster * hidden; ///< The clusters the marks hide: runs and glyphs of the line, and the bytes of its text they stand for.
  size_t hidden_count;
} GLAY_TextOverflow;

/** @brief One line of text, as a painter takes it. */
typedef struct GLAY_LineText {
  const GLAYINLINE_Line * line; ///< The line as layout-inline laid it out (runs, glyphs, annotations, box pieces), in the paragraph's coordinates.
  const char * text;     ///< The paragraph's text, which the line's byte offsets, and its clusters', are into.
  size_t length;         ///< Its length in bytes.
  size_t run_count;      ///< How many runs the line has: glay_text_run() takes an index below it.
  size_t annotation_count; ///< How many ruby and emphasis tracks it has: glay_text_annotation() takes one below it.
  /** The paragraph is the block's first formatted line's and was set in the block's `::first-line`: the styles of the runs it holds are the ones that apply (::GLAY_TextRun::style). */
  bool first_line;
  bool suppressed;       ///< The line is visually suppressed (after a line clamp's point, or a block ellipsis's): it is laid out and takes room, but nothing of it is drawn.
  bool phantom;          ///< The line holds nothing but collapsible white space (CSS 2, 9.4.2): it is zero tall and has nothing to draw.
  bool block_ellipsis;   ///< The line holds the block overflow ellipsis, a run of kind ::GLAY_TEXT_RUN_BLOCK_ELLIPSIS.
  size_t ellipsis_start; ///< With `block_ellipsis`, its bytes in `text`.
  size_t ellipsis_end;
  bool text_overflow;    ///< The line has a `text-overflow` mark: glay_text_overflow() gives it.
} GLAY_LineText;

/**
 * @brief The line `fragment` is, or, for an initial letter's fragment (glay_text_letter()), the letter's own line.
 *
 * With an initial letter's, every function here that takes a line's fragment takes it too: its runs, their styles and
 * decorations, its emphasis marks and the nodes its text is of are those of its own paragraph, and its coordinates are its box's.
 *
 * @param fragment A fragment of a layout result.
 * @param out Receives the line; zeroed when the fragment is neither.
 * @return Whether it is one. A line that a line clamp clamped away yields `suppressed`, and a painter that draws
 *   nothing of it skips it; the paint list does not hold it at all.
 */
GLAY_API bool glay_fragment_line_text(const GLAY_Fragment * fragment, GLAY_LineText * out);

/** @brief The shape a list marker is drawn as instead of its glyph (CSS Counter Styles 3, 6.3, lets `disc`, `circle` and `square` be drawn). */
typedef enum GLAY_MarkerSymbol {
  GLAY_MARKER_SYMBOL_NONE = 0, ///< The run is drawn as its glyphs.
  GLAY_MARKER_SYMBOL_DISC,     ///< A filled ellipse.
  GLAY_MARKER_SYMBOL_CIRCLE,   ///< An ellipse outlined 1px wide, the line centered on the square's edge.
  GLAY_MARKER_SYMBOL_SQUARE    ///< A filled square.
} GLAY_MarkerSymbol;

/** @brief A run of a line: its glyphs, where they are drawn, and what they are of. */
typedef struct GLAY_TextRun {
  size_t index;              ///< Its index in the line's runs, as GLAY_LineText::line->runs.
  const GLAYINLINE_LineRun * run; ///< The run: face, glyphs (with their clusters), orientation, advance, leader copies.
  GLAY_TextRunKind kind;
  /**
   * The box it is of: the text run's box (whose parent is the inline box it is in, or an anonymous one), the marker, the
   * atomic inline or the leader's. NULL for the block ellipsis, a hyphen, a truncation and any object without one.
   */
  const GLAY_Box * box;
  /**
   * The style its text is drawn in (a `GMARK_CSS_Computed_Style`): the box's, or on a first-line paragraph (::GLAY_LineText::first_line)
   * its style there, which inherits from the `::first-line`. A hyphen's is that of the text its hyphenation point is in.
   * NULL for any other run with no box.
   */
  const void * style;
  double zoom;               ///< The style's effective zoom (gmark_css_computed_effective_zoom()); 1 for no style.
  /**
   * Which byte of the box's text (glay_box_text()) the run's first byte is: the paragraph's text is the box texts
   * one after the other, so `run->start - span_start`. Text only; 0 otherwise.
   */
  size_t box_offset;
  size_t span_start;         ///< Where the box's text begins in the paragraph's.
  size_t span_end;           ///< And ends.
  double x, y, width, height; ///< The run's rectangle in the fragment, moved by `dx` and `dy`: along the line its advance, across it its face's ascent and descent about its baseline.
  double dx, dy;             ///< How far `position: relative` moved the run, in the fragment's physical px; 0 for an object and where nothing moves it.
  double origin_x, origin_y; ///< Subtracted from a glyph's `x`, `y`, `pen_x` or `pen_y` it is the glyph's place in the fragment (before `dx` and `dy`).
  /**
   * How the glyphs are turned from the paragraph's axes to the page: 0 for a row of horizontal text or upright glyphs, 1
   * for a quarter turn clockwise, 3 for one counterclockwise, about the glyph's origin (::GLAYINLINE_Orientation).
   */
  unsigned quarter_turns;
  bool vertical;             ///< The line is a column: its runs advance downward.
  bool hidden;               ///< Every glyph of the run is a cluster `text-overflow` hides, so none is drawn; a run with none is not.
  size_t decoration_count;   ///< How many boxes decorate it, innermost first.
  const GLAY_TextDecoration * decorations; ///< Those boxes; NULL for none. Geometry: glay_text_decoration_layout().
  /** Other than ::GLAY_MARKER_SYMBOL_NONE, the run is a marker's symbol: draw this shape in the text's color and not the glyphs. Its
      size and place are Chromium's, from the marker font's ascent; horizontal lines only. */
  GLAY_MarkerSymbol symbol;
  double symbol_x, symbol_y, symbol_size; ///< The square the shape is in, in the fragment's physical px, moved by `dx` and `dy`.
} GLAY_TextRun;

/**
 * @brief Run `index` of `fragment`'s line.
 *
 * @param out Receives it; zeroed when there is no such run.
 * @return Whether there is.
 */
GLAY_API bool glay_text_run(const GLAY_Fragment * fragment, size_t index, GLAY_TextRun * out);

/**
 * @brief The leader (CSS Generated Content 3) a ::GLAY_TEXT_RUN_LEADER run is: the string whose copies it draws.
 *
 * Its `leader_count` copies of the string stand along the line, copy k at the run's `leader_pos` plus the string's
 * advance times k.
 *
 * @param line Receives the string laid out as one line of a paragraph of its own, whose glyph coordinates are its own
 *   (from 0); NULL for none.
 * @param text Receives its text, which that line's byte offsets are into.
 * @param length Receives its length.
 * @return Whether the run is a leader's.
 */
GLAY_API bool glay_text_leader(const GLAY_Fragment * fragment, size_t run, const GLAYINLINE_Line ** line, const char ** text,
    size_t * length);

/**
 * @brief The glyphs of an initial letter (CSS Inline 3, Initial Letter Layout): for the fragment of an inline box that is an
 * initial letter's (a `::first-letter`, or an element with `initial-letter`), one per line of a multi-line letter, its own
 * paragraph's line laid out at its size, and its text.
 *
 * It is not a line of the block's text: the line it is beside holds an object of kind ::GLAY_TEXT_RUN_INITIAL_LETTER where it
 * stands. Its glyph coordinates are its own paragraph's, whose origin glay_text_letter_origin() gives.
 *
 * @param fragment The inline box's fragment (a child of a line's).
 * @param line Receives the line; NULL where the fragment is not an initial letter's.
 * @param text Receives its text, which the line's byte offsets are into. May be NULL.
 * @param length Receives its length. May be NULL.
 * @return Whether it is an initial letter's.
 */
GLAY_API bool glay_text_letter(const GLAY_Fragment * fragment, const GLAYINLINE_Line ** line, const char ** text, size_t * length);

/**
 * @brief Where the origin of the coordinates of glay_text_letter()'s line is: inside the letter's border and padding, and as far
 * over its box as the line's ascent reaches above the glyphs, which the box is only as tall as (CSS Inline 3, Sizing the Initial
 * Letter Box).
 *
 * @param fragment The inline box's fragment.
 * @param x Receives the distance right from the fragment's left edge, px; 0 where it is not an initial letter's. May be NULL.
 * @param y Receives the distance down from its top edge, px; 0 likewise. May be NULL.
 * @return Whether it is an initial letter's.
 */
GLAY_API bool glay_text_letter_origin(const GLAY_Fragment * fragment, double * x, double * y);

/** @brief The `text-overflow` marks and hidden clusters of a line: false, `*out` zeroed, for a line with none. */
GLAY_API bool glay_text_overflow(const GLAY_Fragment * fragment, GLAY_TextOverflow * out);

/** @brief A ruby or emphasis track of a line, with the boxes it is of. */
typedef struct GLAY_TextAnnotation {
  size_t index;              ///< Its index among the line's annotations.
  const GLAYINLINE_LineAnnotation * annotation; ///< The track: its runs, its rectangle, its kind and position, its children.
  /**
   * The box of the ruby annotation (`rt`'s); NULL for an emphasis mark, whose owner is the box of the text it marks
   * (glay_text_run() of the run holding `annotation->base_start`), and for an anonymous annotation.
   */
  const GLAY_Box * box;
  const GLAY_Box * container; ///< Its annotation container's box; NULL for none.
  /**
   * The style of the annotation box (a `GMARK_CSS_Computed_Style`), or its container's when it has none, which each run of its text
   * need not have (glay_text_annotation_run()); for an emphasis mark the style of the text it marks. NULL when none can be told.
   */
  const void * style;
  /**
   * How far `position: relative` moves the track, physical px: a ruby annotation by its own box and the inline boxes that is
   * in (not by its base's); an emphasis mark as the text it marks. Added to a glyph's coordinates. A box inside the annotation may
   * move a run of its text further.
   */
  double dx, dy;
  double x, y;               ///< The track's top left corner in the line fragment's physical px, `dx` and `dy` included.
  double origin_x, origin_y; ///< Subtract from a glyph's coordinates for the fragment's, as GLAY_TextRun::origin_x.
} GLAY_TextAnnotation;

/** @brief Annotation `index` of `fragment`'s line; false, `*out` zeroed, past the end. */
GLAY_API bool glay_text_annotation(const GLAY_Fragment * fragment, size_t index, GLAY_TextAnnotation * out);

/** @brief A run of the text of a ruby annotation. */
typedef struct GLAY_TextAnnotationRun {
  /**
   * The run as one of a line's is, but for its bytes, which are of @p track's text: `index` is its index among the annotation's, `box`
   * the box whose text it is, `style`, `dx`, `dy` and the decorations by the boxes that is in, up to the annotation container
   * ("the decorations are propagated only to the ruby base", CSS Text Decoration 4, 2.1). `box_offset` is 0: white space was processed
   * in the text, so its bytes are not told of the box's.
   */
  GLAY_TextRun text;
  const GLAYINLINE_LineAnnotation * track; ///< The annotation it is in: the line's, or one nested in that.
  /**
   * The room along the line, physical px, that its text's spread (`ruby-align: space-around`) leaves before it at the annotation's end,
   * toward the smaller coordinate, and after it. It is the text's, so a decoration covers it. 0 for a run at neither end.
   */
  double room_before;
  double room_after; ///< See @p room_before.
  /**
   * The bytes of the run's box's text, white space processed: those of `text.span_start` to `text.span_end` of the track's. A glyph's cluster
   * less `text.span_start` is its place here.
   */
  const char * bytes;
} GLAY_TextAnnotationRun;

/** @brief How many runs the text of annotation `index` has, those of the annotations nested in it counted; 0 for an emphasis mark. */
GLAY_API size_t glay_text_annotation_run_count(const GLAY_Fragment * fragment, size_t index);

/**
 * @brief Run `run` of the text of annotation `index` of `fragment`'s line: those of its own track in visual order, then those of each
 * annotation nested in it. The emphasis marks on them are `track`'s children.
 *
 * @param out Receives it; zeroed where there is none.
 * @return Whether there is.
 */
GLAY_API bool glay_text_annotation_run(const GLAY_Fragment * fragment, size_t index, size_t run, GLAY_TextAnnotationRun * out);

/** @brief glay_text_box_shift() for a box round run `run` of annotation `index`: from the baseline of the outermost box of the annotation. */
GLAY_API double glay_text_annotation_box_shift(const GLAY_Fragment * fragment, size_t index, size_t run, const GLAY_Box * box);

/** @brief Where a byte of a line's paragraph came from. */
typedef struct GLAY_TextSource {
  const GLAY_Box * box;      ///< The box whose text holds it: a text run's, a `::first-letter`'s, a generated box's.
  size_t box_offset;         ///< The byte of that box's text (glay_box_text()).
  GLAY_TextRunKind kind;     ///< What the span holding it is.
  /**
   * Where the box's text is in a text node's data (glay_box_text_source()): the node and the byte of the node's
   * data this byte is; `node` is NULL, and `node_offset` 0, where the text is not a slice of one node's.
   */
  const void * node;
  size_t node_offset;
} GLAY_TextSource;

/**
 * @brief The box, the box's byte and the node's byte a byte of a line's paragraph stands for.
 *
 * The paragraph's text is the text of its boxes' spans, in order, so a byte's place in its box is its offset in the
 * paragraph less its span's. The offsets are of the source text, not of the white space collapsed text drawn: the
 * collapsing is layout-inline's, and a collapsed space is a cluster of the glyph that shows it.
 *
 * @param byte A byte of the paragraph's text (a glyph's `cluster`, a run's `start`).
 * @param out Receives it; zeroed where no span holds the byte.
 * @return Whether one does.
 */
GLAY_API bool glay_text_source(const GLAY_Fragment * fragment, size_t byte, GLAY_TextSource * out);

/**
 * @brief The bytes of a line's paragraph a range of a text node's data covers (a selection's or a registered
 * highlight's, a spelling error's): the inverse of glay_text_source().
 *
 * The range is in bytes of the node's UTF-8 data; glay_text_utf16_to_utf8() converts a DOM range's offsets. It is
 * clipped to the line, and where the node's text is in several boxes (a `::first-letter` took part of it) the
 * range is the one stretch of bytes from the first box's covered bytes to the last's, as the boxes lie in the paragraph.
 *
 * @param node The text node, as the styled tree names it.
 * @param node_start First byte of its data.
 * @param node_end One past the last.
 * @param start Receives the first paragraph byte covered.
 * @param end Receives one past the last.
 * @return Whether any byte of the line's is covered.
 */
GLAY_API bool glay_text_range(const GLAY_Fragment * fragment, const void * node, size_t node_start, size_t node_end,
    size_t * start, size_t * end);

/**
 * @brief The UTF-8 byte offset of UTF-16 code unit `offset` of `text`.
 *
 * A DOM range counts UTF-16 code units of a node's data, which is UTF-8 here. A supplementary character is two units; an
 * ill-formed byte is one. An offset in the middle of a surrogate pair is rounded down to the character's start.
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_INVALID for a NULL `text` or `out`, or an offset past the text's end.
 */
GLAY_API GLAY_Result glay_text_utf16_to_utf8(const char * text, size_t length, size_t offset, size_t * out);

/** @brief The UTF-16 code unit offset of byte `offset` of `text`; ::GLAY_ERR_INVALID past its end, or in the middle of a character. */
GLAY_API GLAY_Result glay_text_utf8_to_utf16(const char * text, size_t length, size_t offset, size_t * out);

/**
 * @brief The geometry of one decoration over bytes of a line (CSS Text Decoration 4): layout-inline's
 * glayinline_paragraph_decoration_layout() over the paragraph and layout this line holds, with `[start, end)` clipped
 * to the line.
 *
 * The segments are in the paragraph's coordinates; ::GLAY_TextRun::origin_x and ::GLAY_TextRun::origin_y bring them to the
 * fragment's. The run's `position: relative` movement (::GLAY_TextRun::dx) is not in them.
 *
 * @param kind The line.
 * @param offset Cross-axis offset from the baseline, signed.
 * @param thickness Positive.
 * @param skip_ink Glyph interruption.
 * @param out Zeroed or freed; free with glayinline_decoration_layout_free().
 */
GLAY_API GLAY_Result glay_text_decoration_layout(const GLAY_Fragment * fragment, size_t start, size_t end,
    GLAYINLINE_DecorationLine kind, double offset, double thickness, GLAYINLINE_DecorationSkipInk skip_ink,
    GLAYINLINE_DecorationLayout * out, GLAY_Error * error);

/** @brief Where a line stands among the fragments of an inline box's text (see glay_text_box_fragments()). */
typedef struct GLAY_TextBoxFragments {
  bool first;   ///< No text of the box (or of a box inside it) is on an earlier line of its paragraph.
  bool last;    ///< None is on a later one.
  double total; ///< The length of the box's decorated stretch over all its fragments, in physical px along the line (a width, or in vertical text a height).
  double before; ///< The part of `total` on the lines before this one; the part after it is `total` less this and `before`.
} GLAY_TextBoxFragments;

/**
 * @brief Whether the line `fragment` holds the first and the last fragment of the text of `box` and the boxes inside it, and how long
 * that text is over all its fragments: what a decoration's `text-decoration-inset` is applied to (CSS Text Decoration 4, "text-decoration-inset": for
 * `box-decoration-break: slice` the start edge of the first fragment and the end edge of the last, percentages of the total).
 *
 * @param box An inline box with text.
 * @param out Receives it; zeroed on false.
 * @return Whether the line is a line of the paragraph, and the box has text in it.
 */
GLAY_API bool glay_text_box_fragments(const GLAY_Fragment * fragment, const GLAY_Box * box, GLAY_TextBoxFragments * out);

/**
 * @brief How far the baseline of the inline box that `box` is, or else of the nearest one it is in, lies from the baseline of the line
 * `fragment`: what its `vertical-align`, and those of the inline boxes round it, moved it by. A decoration is placed from the baseline of
 * the box that decorates, whatever the text it crosses was moved by.
 *
 * @return Physical px of the line's glyph coordinates: down in a row, to the right in a column. 0 for a box that is not on the line, or
 *   that no inline box of the line holds (a block container's), and for a fragment that is not a line's.
 */
GLAY_API double glay_text_box_shift(const GLAY_Fragment * fragment, const GLAY_Box * box);

/**
 * @brief The element a box is of: for a text run's box, its parent element; for an element's box, the element; for a
 * pseudo-element's box, the element it is of; none for an anonymous box.
 *
 * The highlight pseudo-elements of a run are asked of this element, since a highlight is the element's.
 *
 * @param element Receives the node, NULL for none.
 * @return ::GLAY_OK, or ::GLAY_ERR_INVALID for a NULL argument.
 */
GLAY_API GLAY_Result glay_context_box_element(const GLAY_Context * context, const GLAY_Box * box, GLAY_Node * element);

/**
 * @brief The computed style of `element`'s highlight pseudo-element (CSS Pseudo-Elements 4, "Highlight Pseudo-elements"):
 * what a selection, a found match, a spelling or grammar error or a registered highlight paints its text in.
 *
 * It is a style and never a box. It reaches the styled tree's `highlight_style` (::GLAY_StyledTree), and holds what the
 * cascade of the highlight, with its per-element inheritance, gives.
 *
 * @param highlight Which one.
 * @param name With ::GLAY_HIGHLIGHT_CUSTOM, the registered name, `name_length` bytes.
 * @param out Receives the style, which the caller frees with gmark_css_computed_free(); NULL where the element has none.
 * @param version Receives its version; 0 for none. May be NULL.
 * @return ::GLAY_OK; ::GLAY_ERR_UNSUPPORTED when the tree has no `highlight_style`; ::GLAY_ERR_INVALID; ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_context_highlight_style(const GLAY_Context * context, GLAY_Node element, GLAY_Highlight highlight,
    const char * name, size_t name_length, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PAINT_TEXT_H
