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
 * @file context.h
 *
 * The layout context: the entry point that lays out a styled tree (design.md §12).
 *
 * A context is made over a ::GLAY_StyledTree. glay_context_layout() generates the box tree from the tree's
 * styles, lays it out in the initial containing block the caller's environment describes, and returns the
 * layout result of that block, whose one child (when the root generates a box) is the root element's
 * fragment. The context keeps the box tree and each box's last layout result between calls, so a later
 * call reuses every result whose dependency report still holds (design.md §4). The caller says what changed
 * in between (glay_context_changed()); a change the context is not told of is never seen.
 *
 * **Text** is laid out in inline formatting contexts (design.md §12): each block container whose content is
 * inline-level sets it, through layout-inline, in line boxes, in the faces the caller's font table
 * (::GLAY_Fonts) gives for its computed font properties. Each line box is a fragment with no box, a child of
 * its block container's fragment; each inline box on a line has a fragment there, a child of the line's, so an
 * inline box broken across lines has one fragment a line, and one for each piece of a line that bidi reordering
 * splits its content into. Inline-level content beside block-level boxes is
 * wrapped in anonymous block boxes (glay_box_anonymous()), and a text node's run is a box whose node is the
 * text node, whose text is glay_box_text()'s.
 *
 * **Vertical text and bidi** (design.md §12, "Vertical text and bidi"). In a vertical writing mode a line box is a
 * column, stacked in the block direction (right to left in vertical-rl and sideways-rl, left to right in
 * vertical-lr and sideways-lr), its text running down the column (up it in sideways-lr) from its inline-start side;
 * the fragments are logical, so glay_logical_to_physical() turns them into the physical columns. Text is set by
 * `text-orientation` and `text-combine-upright`, and a line's baselines are its dominant baseline's: the central one
 * under mixed and upright, the alphabetic one in the sideways modes and under sideways. `unicode-bidi` and
 * `direction` on inline boxes and block containers reorder the text of each line by the Unicode bidirectional
 * algorithm.
 *
 * **Markers and run-in boxes** (design.md §12, "Markers", "Run-in boxes"). A list item's `::marker` box (a list
 * item `::before`'s or `::after`'s is ::GLAY_PSEUDO_BEFORE_MARKER or ::GLAY_PSEUDO_AFTER_MARKER, whose style the
 * tree's `style` callback gives) is its first child. An inside one is an inline box at the start of its inline
 * content. An outside one is a block container whose fragment is a child of the list item's, placed on the
 * inline-start side of its border box with its first baseline on the list item's, and its line height joins the
 * list item's first line when that line is the list item's own or its first anonymous block's. A `run-in` box
 * that a block box follows is generated at the start of that box's first inline formatting context (one that holds a
 * block-level box is refused there); any other is an inline box.
 *
 * **The first line and the first letter** (design.md §12, "The first line and the first letter"). A `::first-line`
 * styles the content of its element's first formatted line, found through nested blocks; it generates no box, and a
 * line fragment's text is in its style where it is on that line. A `::first-letter` is an inline box whose node is
 * its element and whose pseudo is ::GLAY_PSEUDO_FIRST_LETTER (::GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER for a
 * details' slot's, whose node is the details), holding the letter and its punctuation as its text (glay_box_text()),
 * the first child of the box that text was in; the rest of the text node is a text run after it.
 * With `initial-letter` its fragment is the letter's border box, placed beside the lines it excludes. A block
 * container's `text-box-trim` trims its first and last line boxes. A text decoration moves nothing; the boxes that
 * decorate each run of text are recorded with the line for the painter.
 *
 * **What is not built is refused by name.** A property the ledger refuses (refusal.h), a `display` value, a
 * kind of content or a flow that is not supported yet is a refusal: a ::GLAY_Refusal naming the element, the
 * feature and the planned step that builds it. The strict form fails the layout on the first, with
 * ::GLAY_ERR_UNSUPPORTED and the feature in ::GLAY_Error::field. The reporting form calls back once per
 * refusal and lays out the rest, in a way that is defined for each kind: an element whose box cannot be
 * generated generates none (its subtree is neither laid out nor asked); a refused property is laid out as
 * if it had its initial value; refused content (text whose block container cannot hold an inline formatting
 * context, or whose style no face matches, and every inline box set in it) is laid out as if absent, and a
 * refused item of generated content is absent from its box's text (glay_box_text()); a marker whose placement is
 * refused is laid out as if absent. A refused element and its subtree change no counter. A few refusals depend on
 * geometry, and are found only by the layout (::GLAY_LayoutRefusal: a block overflow ellipsis that would displace a
 * line's whole content, a line that overflows under `text-overflow: ellipsis`): the reporting form reports them after
 * box generation's, at each layout, and lays the feature out as it says where it is met. The
 * reporting form's output is never a conforming layout when it reported anything.
 *
 * **Lifetimes.** The result's fragments name boxes (glay_fragment_box()), which belong to the context: a box
 * pointer is valid until the context is destroyed or until a later glay_context_layout() rebuilds the box
 * tree (after a structural change). The fragments themselves are reference-counted and outlive both.
 *
 * A context is single threaded and is not re-entered from the tree's callbacks.
 */

#ifndef GHOTI_IO_GLAY_CONTEXT_H
#define GHOTI_IO_GLAY_CONTEXT_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/limits.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/styled.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/font/match.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/unicode/break.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A layout context (the struct is private). */
typedef struct GLAY_Context GLAY_Context;

/** @brief One refusal: what is not built, where, and which step builds it. Every string is static. */
typedef struct GLAY_Refusal {
  GLAY_Node node;      ///< The element (for text, its parent element, or the pseudo-element's) the refusal is about.
  GLAY_Pseudo pseudo;  ///< The pseudo-element, or ::GLAY_PSEUDO_NONE.
  const char * feature; ///< What is refused: a property's name (`float`), or a feature (`display: inline-block`, `inline content (no fonts given)`).
  const char * step;   ///< The planned step that builds it, an identifier of this library's own (design.md §9: `3.9`, `7.T1`), `?` for one no step owns yet, `markup` for one that waits on what markup gives layout, or `-` for what the caller gives (fonts).
} GLAY_Refusal;

/**
 * @brief The reporting form's callback: called once per refusal at each layout. A refusal is its node, pseudo-element
 * and feature, so one that several places find (box generation and the line it is laid out on, an atomic inline
 * and its copy for a first line) is reported once.
 */
typedef void (*GLAY_RefusedFn)(void * user, const GLAY_Refusal * refusal);

/**
 * @brief The document's mode (the HTML Standard's "document mode"), which the quirks of the Quirks Mode Standard
 * read. A tree that is not an HTML document is in no-quirks mode.
 */
typedef enum GLAY_DocumentMode {
  GLAY_DOCUMENT_NO_QUIRKS = 0, ///< The default.
  GLAY_DOCUMENT_LIMITED_QUIRKS, ///< Its quirks, the line height calculation quirk and the blocks ignore line-height quirk, are applied to inline content (design.md §12, "The line height quirks").
  GLAY_DOCUMENT_QUIRKS          ///< The block quirks (the html element fills the viewport, the body element fills the html element, the percentage height calculation quirk) and the line height quirks of limited-quirks mode are applied; its table quirks act on tables, refused until built. Needs the tree's `html_name`.
} GLAY_DocumentMode;

/**
 * @brief The faces a font query matched (CSS Fonts 4, 5): the fallback list for text of one style, most preferred
 * first, and the variation each face is set at.
 */
typedef struct GLAY_FontMatch {
  const GFNT_Face * const * faces;           ///< The faces; at least one when the query matched. Owned by the table.
  const GFNT_Variation * const * variations; ///< One per face (an entry may be NULL for the face's default), or NULL for all defaults.
  size_t count;                              ///< How many faces; 0 when no face matches the query.
  /**
   * For each face, the features the rule that describes it asks for (`font-feature-settings` of `@font-face`), `feature_counts[i]`
   * of them, or NULL for no face's. They come after the font's defaults and before what the text's own style asks for (CSS Fonts 4,
   * "Feature and variation precedence"); only `tag` and `value` are read. Owned by the table. Layout clears both before it asks,
   * so a `match` that knows of none leaves them.
   */
  const GFNT_ShapeFeature * const * features;
  const size_t * feature_counts;             ///< See @p features.
  /**
   * For each face, where it is set on its axes in user coordinates, one 16.16 value for each axis in `fvar` order (the weight, width and
   * slant the match gives it, what its rule's `font-variation-settings` name, and the default elsewhere): the place `variations[i]` is
   * the normalized form of. NULL, or a NULL entry: not said, and layout then normalizes the axes a style sets apart from the others, which
   * is wrong in a face with `avar` version 2 alone, where one axis moves another. Owned by the table; cleared before it is asked.
   */
  const GFNT_F16Dot16 * const * axes;
  /**
   * For each face, whether its rule's `font-variation-settings` name `opsz`. `font-optical-sizing: auto` then leaves the axis where the rule
   * put it (design.md §12). NULL: none does. Owned by the table; cleared before it is asked.
   */
  const bool * optical_size_set;
} GLAY_FontMatch;

/**
 * @brief The caller's fonts: how inline layout (design.md §12) finds the faces a computed style names.
 *
 * `match` is asked once for each distinct query (a family list, weight, width and slant, as GFNT_FontQuery has them;
 * a generic family is passed by its keyword, `serif`, `monospace`, and GFNT_FontQuery::family_named tells it from a family of
 * that name, which `font-family: "serif"` asks for and an `@font-face` rule may describe) and its answer is kept by the context until it is
 * destroyed, so the faces, variations and arrays it gives must stay valid and unchanged that long. An answer of no
 * face is a refusal of the text and of every inline box set in that style (`font-family: no face matches`). Where
 * `font-variant-alternates` names a feature value, each family of a list is also asked for alone, and a face of the list
 * takes the values of the first family whose own answer gives that same face object; one that no family's answer gives
 * takes none. So every face a family's own answer gives must be that same object among the list's faces, where the
 * family's `@font-feature-values` selects anything for the text: a face that is not (a new object for each query, or a
 * list that leaves a family's face out, which layout cannot tell apart) is refused (`font-variant-alternates`, step
 * `-`), and the text is set without the values. The table is copied when the context is made; `user` is the table's.
 */
typedef struct GLAY_Fonts {
  size_t size; ///< `sizeof` this struct as the caller's header has it. Required.
  /** Match a query: fill `out`, return ::GLAY_OK; anything else fails the layout with that result. Required. */
  GLAY_Result (*match)(void * user, const GFNT_FontQuery * query, GLAY_FontMatch * out, GLAY_Error * error);
  void * user;                    ///< Passed to `match`.
  GFNT_FontProvider provider;     ///< The fallback provider shaping asks for a character no listed face has; zeroed for none.
  /**
   * A face for `codepoint` in a presentation (CSS Fonts 4, `font-variant-emoji`, and a variation selector U+FE0E or
   * U+FE0F in text): one with color glyphs (`COLR`, `SVG `, `CBDT` or `sbix`) where `emoji`, one without where not;
   * NULL for none. Asked, with `user`, for a character no face of its text's list, nor one `provider` gave, has in that
   * presentation; `script`, `language` and `primary` as GFNT_FontProvider::font_for has them. NULL: none; an emoji
   * presentation is then taken from the generic family `emoji` of `match`, and a text one from `provider`.
   */
  const GFNT_Face * (*presentation)(void * user, uint32_t codepoint, GFNT_Tag script, GFNT_Tag language,
      const GFNT_Face * primary, bool emoji);
} GLAY_Fonts;

/**
 * @brief `menclose` of MathML 4 is laid out and draws its `notation`: every value of the text's list and its twelve arrows,
 * and the deprecated `longdiv` and `radical` (::GLAY_ContextOptions::math_extensions). In MathML Core it is an unknown
 * element, which is laid out as `mrow`. How far the strokes are from the contents, and how thick, MathML leaves to the
 * renderer; this library's design document has them.
 */
#define GLAY_MATH_EXTENSION_MENCLOSE ((uint32_t)1 << 0)
/**
 * @brief Text at a `math-depth` of 1 is set in the font's forms for scripts, and from 2 on in those for scripts of scripts:
 * OpenType's feature `ssty` with that value, which `font-feature-settings` may set in turn. MathML Core does not name the
 * feature, whose glyphs are of other widths. Firefox does this and Chromium does not.
 */
#define GLAY_MATH_EXTENSION_SSTY ((uint32_t)1 << 1)
/**
 * @brief Scripts are cut into their base by the font's `MathKernInfo` table, as OpenType's `MATH` chapter has it. MathML Core does not
 * read that table, and neither do Chromium and Firefox.
 */
#define GLAY_MATH_EXTENSION_KERN ((uint32_t)1 << 2)
/**
 * @brief The elementary math of MathML 4 is laid out: `mstack` and `mlongdiv` with `msgroup`, `msrow`, `mscarries`, `mscarry` and `msline` in them, whose
 * numbers are in columns of digits. In MathML Core these are unknown elements, each laid out as `mrow`, as Chromium and Firefox
 * do. That the children of `mscarries` are smaller is a matter of their style, which markup gives them where it is asked to
 * (`GMARK_CSS_STYLE_MATHML_CARRIES`). What MathML leaves to the renderer, the distances above all, this library's design document has.
 */
#define GLAY_MATH_EXTENSION_ELEMENTARY ((uint32_t)1 << 3)
/**
 * @brief A formula wider than its room is broken into lines, and where an `mo` or an `mspace` has `linebreak="newline"`, as MathML 4 has it:
 * `linebreak`, `linebreakstyle`, `linebreakmultchar`, `lineleading` and the attributes that indent a line. MathML Core breaks no formula, nor does Chromium.
 * Firefox breaks between any two children of the `math` element and reads none of the attributes. An `mrow` in the formula is broken too,
 * and nothing in a fraction, a radical or a script is.
 */
#define GLAY_MATH_EXTENSION_LINEBREAK ((uint32_t)1 << 4)

/** @brief What a context is made with. Start from glay_context_options_default(). */
typedef struct GLAY_ContextOptions {
  size_t size;                        ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  const GLAY_StyledTree * tree;       ///< The styled tree. Required; it passes glay_styled_tree_check() and outlives the context.
  const GMARK_CSS_Registry * registry; ///< The registry the tree's styles are computed with. Required; it outlives the context.
  bool strict;                        ///< True (the default): the first refusal fails the layout. False: each is reported to `refused`.
  GLAY_RefusedFn refused;             ///< The reporting form's callback; required when `strict` is false, ignored otherwise.
  void * refused_user;                ///< Passed to `refused`.
  const GLAY_Limits * limits;         ///< Resolved when the context is made (NULL: the defaults).
  const GLAY_Allocator * allocator;   ///< NULL: the default.
  GLAY_DocumentMode mode;             ///< The document's mode.
  /**
   * The fonts inline content is set in. NULL: none, and every piece of inline content (text, and every inline-level
   * box) is refused as `inline content (no fonts given)`. Copied when the context is made. Read only when `size`
   * reaches it, so a caller built against the struct without it has none.
   */
  const GLAY_Fonts * fonts;
  /**
   * The font-metric callbacks that computed the tree's styles (font_metrics.h), or NULL. Given, a failure they kept
   * (glay_font_metrics_status()) fails the layout with it. Borrowed: it outlives the context. Read only when `size`
   * reaches it.
   *
   * Whether or not it is given, a style that holds a value markup made from an assumed font metric
   * (gmark_css_computed_assumed_any()) is refused, by each unit marked: `ex units without the font's metric` (and
   * `ch`, `cap`, `ic`, `lh`, and `rex` and the other root forms), step `-`, the caller's fonts deciding it. The
   * reporting form lays the style out with the assumed value.
   */
  const struct GLAY_FontMetrics * font_metrics;
  /**
   * Where a line may break inside a run of the scripts only a dictionary segments (Thai, Lao, Khmer, Myanmar: Unicode's
   * line breaking class `SA`), as a ::GUNI_BreakProvider's callback: asked about one position strictly inside one run,
   * it answers whether a break is allowed there; offsets are codepoints of the paragraph's text. NULL (the default):
   * the context's own word-list segmenter, `unicode`'s (guni_sa_dictionary_create()), which it makes the first time a
   * paragraph holds an `SA` character and keeps until it is destroyed, one per context. A caller who wants no breaks
   * inside such runs passes a callback that answers false. Asked only while the context lays out, and only from the
   * thread that does. Read only when `size` reaches it.
   */
  bool (*sa_break_at)(void * user, const GUNI_BreakText * text, size_t start, size_t end, size_t position);
  void * sa_break_user; ///< Passed to `sa_break_at`. Read only when `size` reaches it.
  /**
   * The hyphenation patterns `hyphens: auto` uses, one entry per language (::GLAY_HyphenationPatterns), or NULL. A
   * paragraph whose block container's `hyphens` is `auto` is hyphenated with the entry whose language is the
   * container's content language or a prefix of it ending at a subtag (`en` serves `en-US`), the longest such. Text
   * whose `hyphens` is `auto` in a language no entry serves is refused as `hyphens: auto in a language no hyphenation
   * patterns were given for`, step `-`, and the reporting form lays it out with manual hyphenation. The patterns are
   * built into hyphenators when the context is made, so the entries need not outlive the call. Read only when `size`
   * reaches it.
   */
  const struct GLAY_HyphenationPatterns * hyphenation;
  size_t hyphenation_count; ///< The entries of `hyphenation`. Read only when `size` reaches it.
  /**
   * The text of the default summary of an HTML `details` that has no `summary` child (::GLAY_PSEUDO_DEFAULT_SUMMARY),
   * UTF-8 and NUL-terminated: the HTML Standard leaves it "implementation-defined (and probably locale-specific)", so it
   * is the caller's. NULL (the default): `Details`, what both pinned browsers show. Copied when the context is made.
   * Read only when `size` reaches it.
   */
  const char * details_summary;
  /**
   * True: a layout with a diagnostic (glay_layout_result_diagnostics()) fails with ::GLAY_ERR_INVALID, naming the first
   * one's node, its field `replaced` for ::GLAY_DIAG_MISSING_MEASURE and `grid` for ::GLAY_DIAG_GRID_CLAMPED. False (the default): the layout is given and
   * carries them. Apart from `strict`, which is about features layout does not build. Read only when `size` reaches it.
   */
  bool strict_diagnostics;
  /**
   * True: the contents a box skips (CSS Containment 2: `content-visibility: hidden`, `auto` while the box is not
   * relevant to the user, a closed `details`) are laid out in it all the same, each box of them visually suppressed
   * (glay_fragment_child_suppressed()): not painted, not hit-tested, no part of an ancestor's overflow and no acceptable
   * anchor element outside the box. The box that skips them is sized as before. For a host that must answer for their
   * geometry, as a browser does when script asks (cssom.h); the reporting and strict forms then report and fail for what
   * they hold too. False (the default): they generate no boxes. Read only when `size` reaches it.
   */
  bool lay_out_skipped_contents;
  /**
   * What is laid out of MathML beyond MathML Core, as a set of `GLAY_MATH_EXTENSION_*`. 0 (the default): nothing, so that
   * a formula is laid out as Core defines it. Each changes only what Core lays out in another way; a bit that is none of
   * them is ::GLAY_ERR_INVALID. Read only when `size` reaches it.
   */
  uint32_t math_extensions;
  /**
   * True: the caller promises that after every edit it reports, as a ::GLAY_CHANGE_STYLE, every element whose computed
   * style, or that of one of its pseudo-elements, the edit changed, or an element above it. That includes what a
   * selector does elsewhere (`:empty`, `:has()`, `:nth-child()`, `+`, `~`). A style not reported may be left as it was.
   * Every change of the tree is reported too, those to a node while it is out of the document among them: a node put
   * back where it was may keep the boxes it had.
   * False (the default, and in a zeroed struct): nothing is relied on; slower and always right. Read only when `size`
   * reaches it.
   */
  bool restyles_reported;
  /**
   * For a caller's own debug build, with `restyles_reported` (without it this does nothing): after an edit the style
   * version of every element box is asked, and the first that moved in an element not reported, nor below one reported,
   * fails the layout with ::GLAY_ERR_INVALID, field `restyles_reported`, naming the element. It costs what the promise
   * saves. An element with no box has no version to compare. Read only when `size` reaches it.
   */
  bool check_restyles;
  /**
   * True: a finished page is let go. After glay_context_layout_page() the context holds no layout result and no shaped
   * text of the page on any box, so that the memory of a long document does not grow with the results of its pages: what
   * the caller releases (glay_page_release()) is then freed. Pages are the same as without it. A page laid out again, after
   * a change or in a further pass (glay_context_pages_settled()), is computed anew, which costs time. A grid container that
   * goes on over pages keeps no item's layout from one page to the next: each item is laid out again for its page, as it
   * was. Layouts that are
   * not in pages are as without it. A page ledger (fragment_index.h) is what a caller keeps of the pages it released, to draw them
   * in a second pass. False (the default, and in a zeroed struct). Read only when `size` reaches it.
   */
  bool release_pages;
} GLAY_ContextOptions;

/**
 * @brief One language's hyphenation patterns: Liang's patterns and an exception list, in layout-inline's text form
 * (glayinline_pattern_hyphenator_create()).
 */
typedef struct GLAY_HyphenationPatterns {
  const char * language;   ///< A BCP 47 tag, NUL-terminated (`en-US`, `de`), compared without regard to case. Required.
  const char * patterns;   ///< The patterns. Required.
  size_t patterns_length;  ///< Their bytes. Not 0.
  const char * exceptions; ///< The exceptions (hyphenated words), or NULL for none.
  size_t exceptions_length; ///< Their bytes; 0 with NULL.
} GLAY_HyphenationPatterns;

/** @brief The defaults: `size` set, `strict` true, everything else NULL. */
GLAY_API GLAY_ContextOptions glay_context_options_default(void);

/**
 * @brief Make a context.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID naming the field (no options or `out`, a size too small, no tree or
 *   registry, the reporting form with no callback, limits above their maxima, a mode outside the enumeration);
 *   what glay_styled_tree_check() returns for the tree; ::GLAY_ERR_UNSUPPORTED naming `html_name` (quirks mode, and
 *   the tree has no `html_name`); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_context_create(const GLAY_ContextOptions * options, GLAY_Context ** out, GLAY_Error * error);

/** @brief Free a context, its box tree and its cached results. NULL is accepted. */
GLAY_API void glay_context_destroy(GLAY_Context * context);

/**
 * @brief Tell the context what changed in the tree since its last layout.
 *
 * Each change is checked (glay_change_check()). Nothing is laid out here: what a change takes away goes at the next
 * layout.
 *
 * - A change of style alone (::GLAY_CHANGE_STYLE and no other reason) keeps the boxes where the element's own box takes
 *   the new style in place, and drops the cached results of that box and of its ancestors (with position options, of its
 *   descendants too). Where the style may decide more than that box - which boxes there are, what descendants inherit,
 *   inline content, a table or one of its parts - the box tree is generated again.
 * - A change of text, of a child list, of replaced content or of a size given from outside generates the whole box tree
 *   again, wherever in the document it is, and no cached result is kept.
 * - With ::GLAY_ContextOptions::restyles_reported, a change of text or of a child list generates again the content of
 *   one block container alone where nothing reaches from that content to another's (design.md §12), keeping the boxes of
 *   the children that no edit is in; a restyle that cannot be taken in place generates the content of the element's
 *   parent the same way, and a restyled element with an element among its children is such a one.
 * - An environment change drops nothing by itself: a cached result that read the environment is checked against the new
 *   one when it is next asked.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no context, NULL changes with a count, or a change glay_change_check()
 *   refuses, which leaves the context as it was before the call).
 */
GLAY_API GLAY_Result glay_context_changed(GLAY_Context * context, const GLAY_Change * changes, size_t count,
    GLAY_Error * error);

/** @brief The axis of a frame's size that `frame-sizing` takes from the framed document (CSS Sizing 4, 4.4). */
typedef enum GLAY_FrameSizing {
  GLAY_FRAME_SIZING_NONE = 0, ///< `auto`: neither.
  GLAY_FRAME_SIZING_WIDTH,    ///< `content-width`, or the logical keyword that is the width in the element's writing mode.
  GLAY_FRAME_SIZING_HEIGHT    ///< `content-height`, likewise.
} GLAY_FrameSizing;

/**
 * @brief Which axis the `frame-sizing` of `style`, computed with `registry`, names: what a caller locks of the framed
 * document's initial containing block (::GLAY_Environment), and that it need not measure one for ::GLAY_FRAME_SIZING_NONE.
 */
GLAY_API GLAY_FrameSizing glay_frame_sizing(const GMARK_CSS_Registry * registry, const GMARK_CSS_Computed_Style * style);

/**
 * @brief The "internal layout intrinsic size" of a document laid out by glay_context_layout() in `environment` (CSS
 * Sizing 4, "Responsively-sized iframes"), in CSS px: how far its content reaches from the scroll origin, that is, its
 * root element's margin box and what overflows from it, not the initial containing block and not fixed boxes. It is what a
 * caller gives the embedding element as ::GLAY_Replaced::frame_width and `frame_height`, where the document opted in
 * (gmark_html_responsive_embedded_sizing()).
 *
 * As both Chromium and web-platform-tests have it, it is smaller than the viewport where the content is, which CSSOM View's
 * "scrolling area" never is.
 *
 * @return false, with `*width` and `*height` untouched, for no result, a result of a layout in a rectangle or in pages, or
 * a NULL argument.
 */
GLAY_API bool glay_result_content_size(const GLAY_LayoutResult * result, const GLAY_Environment * environment,
    GLAY_Unit * width, GLAY_Unit * height);

/**
 * @brief Lay the tree out in the initial containing block of `environment`.
 *
 * The initial containing block is the environment's viewport (`viewport_width` by `viewport_height`); its
 * writing mode is the principal writing mode: the root element's, or, for an HTML document, its `body`'s (CSS Writing
 * Modes 4, 8). `*out` receives the initial containing block's layout result with one
 * reference: its fragment's box is the block's own anonymous box (no node), and the root element's fragment is its one
 * child, unless the root generates no box. The fragment is the viewport's scrollport: its size is the viewport's less the
 * gutters of the scrollbars the viewport shows (CSS Overflow 3, 3.3), which lie outside it, at the viewport's edges, and
 * its glay_fragment_scroll() gives the viewport's used overflow, its gutters and which scrollbars show. Its overflow is
 * the viewport's scrollable overflow.
 *
 * **Container queries** (CSS Conditional 5), with a tree that has the container callbacks (styled.h): the styles
 * inside a query container read its box, which is laid out after them. So the tree is laid out, the containers' answers
 * taken from its fragments (a size container's content box, a scroll-state container's scroll state) and given to the
 * tree (`containers`), and, while an answer that some style read (`container_reads`) changed, its boxes are generated
 * again and it is laid out again (::GLAY_ContextStats::container_passes counts these). A container's size does not
 * depend on its contents (`container-type` gives it size or inline-size containment), so nested containers settle in as
 * many layouts as they are deep. A scroll-state answer may change the styles that change it back (CSS Conditional 5,
 * 6.3.1, "Scroll state may cause layout cycles"; a browser takes the answer of the last frame); when the answers return
 * to those of the layout before last, the loop ends and each container whose answer flips is refused (step `-`). The
 * answers are kept for the next call, whose first layout reads them. In the strict form a refusal is final only in the
 * box tree the loop ends with, so it fails then.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no context, environment or `out`; a negative viewport size);
 *   ::GLAY_ERR_UNSUPPORTED (the strict form: the first refusal, its feature in `error->field`);
 *   ::GLAY_ERR_LIMIT (`max_boxes`, `max_depth`; `max_restarts`, container queries that did not settle in that many
 *   layouts again); ::GLAY_ERR_OOM; what the tree's callbacks return. On failure `*out` is untouched, and the next call
 *   starts again from the tree.
 */
GLAY_API GLAY_Result glay_context_layout(GLAY_Context * context, const GLAY_Environment * environment,
    GLAY_LayoutResult ** out, GLAY_Error * error);

/** @brief A containing block of a given size, in CSS px, in physical axes. */
typedef struct GLAY_ContainingBlock {
  GLAY_Unit width;  ///< Its width. Not negative.
  GLAY_Unit height; ///< Its height. Not negative.
} GLAY_ContainingBlock;

/**
 * @brief Lay the tree out as a root whose containing block is a given rectangle, as the content of an SVG
 * `foreignObject` is laid out in its positioning rectangle (SVG 2, 12.2).
 *
 * The context's styled tree is the subtree: its `root` is the element laid out (with markup's adapter,
 * ::GLAY_MarkupTreeOptions::root). The root's box is a block container of the rectangle's size whatever its computed
 * `display` (`none` and `contents` make no box), and it is the containing block of every box inside, percentages
 * resolving against it; the rectangle ends the search for the containing block of
 * an `absolute` or `fixed` box inside it. The root's own `margin`, `border`, `padding`, `width`, `height`, `min-` and `max-` sizes, `aspect-ratio`,
 * `position`, insets, `float`, `clear` and transforms have no effect: the rectangle places it, and a transform is the
 * caller's to apply after layout (the caller composes it with the rectangle's position). Its `overflow` is its own,
 * `visible` unless a style sheet gives it another (SVG 2's user agent style sheet gives `foreignObject` none), and a
 * scrollbar it shows is inside the rectangle. Its other properties apply to it as to a block container. Inheritance is
 * the tree's: the styles the tree gives are computed from the element's own ancestors. A property of SVG only, inherited
 * into the content, changes no geometry. Viewport units, media queries and a box's fallback available space are the
 * environment's viewport, not the rectangle.
 *
 * The rectangle's position is not read: the result's coordinates have the rectangle's start at its own origin.
 *
 * `*out` receives a layout result as glay_context_layout()'s: its fragment's box is an anonymous box with no node, its
 * size the rectangle's in the root's writing mode, and the root's fragment its one child, at its start, unless the root
 * generates no box. The context keeps one box tree: a call of this function after glay_context_layout(), or the
 * reverse, generates the boxes again. Laying the same tree out again with another size keeps them, and
 * ::GLAY_CHANGE_CONTAINER_SIZE needs no report: the size is this call's.
 *
 * The strict form, refusals, limits and errors are glay_context_layout()'s.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (also no `block`, or a negative size); and as glay_context_layout().
 */
GLAY_API GLAY_Result glay_context_layout_embedded(GLAY_Context * context, const GLAY_ContainingBlock * block,
    const GLAY_Environment * environment, GLAY_LayoutResult ** out, GLAY_Error * error);

/** @brief What one page is laid out from. Zero it, then set `size` and the rest. */
typedef struct GLAY_PageInput {
  size_t size;     ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  uint32_t number; ///< The page's place in the document, from 1.
  /** The page size where `size` is `auto`, and what `portrait` and `landscape` turn (CSS Paged Media 3, 7.1), in CSS px. */
  GLAY_Unit width, height;
  /** Where the page before ended (GLAY_Page::next): NULL exactly for page 1. Borrowed. */
  const GLAY_BreakToken * after;
  /**
   * The page of this number from before a change of the document, or NULL. Where nothing that is on it or comes after it has changed since and
   * it begins at the same place, it is given back (GLAY_Page::stands). A caller that keeps the pages it has thus lays out again,
   * after a change, the ones from the first that a change reaches to the last whose end it moves. Borrowed, and it may be one of
   * a box tree that is gone. Not to be `out`.
   */
  const struct GLAY_Page * was;
  /**
   * How much of the page along each side a printer leaves blank, by ::GMARK_CSS_Side, in CSS px and not negative: the `<safe-printable-inset>`
   * of CSS Paged Media 3. Zero for media that show it all. Only a rule with `page-margin-safety` reads it. Where the printer may turn the
   * sheet, all four are to be the largest.
   */
  GLAY_Unit safe_inset[4];
  /**
   * How far the sheet the page is printed on goes past the page box along each side, by ::GMARK_CSS_Side, in CSS px and not negative. Zero, as
   * where the sheet has the size of the page: nothing is seen then of the `marks` of the page, nor of what bleeds. A caller that prints on a
   * larger sheet draws the page's list with the page box so far inside (GLAY_LayoutOutputs::page_sheet).
   */
  GLAY_Unit sheet_room[4];
} GLAY_PageInput;

/** @brief One laid-out page. Zero it and set `size` before the call; glay_page_release() drops what it holds. */
typedef struct GLAY_Page {
  size_t size;
  /** The page's result, one reference: its fragment is the page box's (::GLAY_PSEUDO_PAGE), and that one's children are the
      page area, a fragment of what glay_context_layout() gives (none on a blank page, or on one of
      footnotes alone), the footnote area (::GLAY_PSEUDO_PAGE_FOOTNOTES) of a page with footnotes, and the margin boxes that are generated, each
      told by its box's pseudo-element. The boxes of margin boxes and of footnotes are good until the page of that number is laid out again. */
  GLAY_LayoutResult * result;
  GLAY_BreakToken * next;    ///< Where the next page starts, one reference; NULL after the last page.
  GLAY_Unit width, height;   ///< The page box's size in device px, as its fragment's, before `page-orientation` turns it.
  int32_t rotation;          ///< `page-orientation`: a quarter turn to the right (90) or left (-90) for display, or 0.
  /** Which `@page` rules matched. Its `name` is valid until the next call that lays the context's tree out. */
  GMARK_CSS_Page_Context context;
  /** It is GLAY_PageInput::was, with a `next` that is good for the document as it is now, and so are the pages that followed that one: each
      stands too, but for one that a positioned box goes on from or to, or that a fixed one is on, which is laid out again as it was. */
  bool stands;
  GLAY_BreakToken * from;    ///< Where it began (GLAY_PageInput::after), one reference; NULL for page 1.
  uint64_t made, styled;     ///< The library's: how old the document was, and the version of the page's style.
  GLAY_Unit safe_inset[4];   ///< GLAY_PageInput::safe_inset.
} GLAY_Page;

/**
 * @brief Lay out one page of the document (CSS Paged Media 3).
 *
 * **Two layouts over one tree, or one document, must not run at the same time**, in this context or another, in pages or not: what viewport
 * units are of is a state of the document (styled.h, `viewport`), which each layout sets before it reads a style. They may take turns.
 *
 * A caller lays pages out in order, each from the `next` of the one before, and may stop after any. The page's size and
 * margins and its margin boxes' styles are the tree's `page_style` and `page_descriptor` (styled.h); fixed-size media, a
 * forced break and the names of pages decide where it ends.
 *
 * **What is relative to a page.** Viewport units are of the page area of page 1, on every page, through the tree's `viewport`
 * (styled.h); in the `@page` rules, which decide that area, they are of the size given here (GLAY_PageInput::width). So a change of page 1's area
 * makes every box again, and a layout that is not in pages, between two pages, starts the document over. That area is the room of an orthogonal flow too. Media queries are the
 * caller's to answer, before anything is laid out: print them for the page the document gets with no `@page` rule, `width` and
 * `height` being that page's area inside its default margins, as browsers have them, and `device-width` and `device-height` the whole page. The
 * `viewport_width` and `viewport_height` of the environment are not read.
 *
 * **What is only known later.** A positioned box may turn out to be on a page before the one it is found on, which was given out
 * without it. `counter(pages)` and the target functions of generated content ask about pages not laid
 * out yet, and string() in the document about the page that its own text helps to decide. A query container on a later page may have another size than its contents' styles were computed for. The context keeps what it finds while a document's pages are laid out, and uses it the next time page 1 is:
 * after the last page, ask glay_context_pages_settled(), and lay the pages out again while it is false. Pages laid out again after
 * that, with no change reported, are the same pages. A document can be
 * written that never settles, so a caller stops after a few passes and keeps the last.
 *
 * A change reported to the context (glay_context_changed()) invalidates every token: start again from page 1, giving each page
 * the one of its number from before (GLAY_PageInput::was), so that only those are laid out that the change reaches. Only a change of
 * style that leaves the boxes what they were is told apart from one of the whole document.
 *
 * @return ::GLAY_OK, `*out` filled; ::GLAY_ERR_INVALID naming the field (a missing argument, a size too small, a page size
 *   not above 0, a `number` that does not go with `after`); ::GLAY_ERR_UNSUPPORTED (a tree without `page_style`);
 *   ::GLAY_ERR_LIMIT (`max_pages` among the others); and as glay_context_layout(), with one refusal more: regions
 *   are not laid out in pages yet. Where the pages have query containers, what is refused is final only once they are settled: the strict form
 *   fails on the last page then, and of what the reporting form reports, that of the pages laid out last holds. On failure `*out` is untouched.
 */
GLAY_API GLAY_Result glay_context_layout_page(GLAY_Context * context, const GLAY_PageInput * input,
    const GLAY_Environment * environment, GLAY_Page * out, GLAY_Error * error);

/** @brief Drop what a page holds, which may be nothing. NULL is allowed. */
GLAY_API void glay_page_release(GLAY_Page * page);

/**
 * @brief Whether the pages last laid out, from page 1 to the last, have the positioned boxes that turned out to be on them, and used the
 * numbers of pages and targets and the sizes of query containers that they turned out to have, and in the document's own string() what its name is there. A text of string() that has changed eight times over
 * passes that did not settle is left as it is, and this stays false. True when nothing asked for one, and before any page.
 */
GLAY_API bool glay_context_pages_settled(const GLAY_Context * context);

/**
 * @brief One element's last remembered size (CSS Sizing 4, 5.2.2), as the last layout found it: in CSS px, so that it is
 * kept over a change of the device pixel ratio.
 */
typedef struct GLAY_RememberedSize {
  GLAY_Node element; ///< The element.
  GLAY_Unit width;   ///< Its principal box's inner (content box) width, in CSS px.
  GLAY_Unit height;  ///< Its height.
} GLAY_RememberedSize;

/**
 * @brief The last remembered sizes the last successful glay_context_layout() found, for the caller to keep: the draft
 * keeps them "at the time that ResizeObserver events are determined and delivered", which is the caller's, and gives
 * them back through the environment's view source (::GLAY_ViewSource::remembered).
 *
 * One entry for each element that "has a contain-intrinsic-size: auto keyword in contain-intrinsic-size property ...
 * but does not have size containment" (its `contain-intrinsic-width` or `-height` holds `auto`; one skipping its
 * contents has size containment) and whose box has an inner box (a block container, an atomic inline, a replaced
 * element; not an inline box). The draft's other half is the caller's too: an element whose computed style no longer
 * holds `auto` in either has its remembered size removed, whether or not it has a box ("it will remember its last
 * remembered size even across changes such as going to/from display: none").
 *
 * @param count Set to the number of entries (0 for NULL, or before any layout).
 * @return The entries, valid until the next glay_context_layout() or glay_context_destroy(); NULL when there are none.
 */
GLAY_API const GLAY_RememberedSize * glay_context_remembered_sizes(const GLAY_Context * context, size_t * count);

/**
 * @brief One anchor's remembered scroll offset (CSS Anchor Positioning 1, "Taking Scroll Into Account"), as the last
 * layout used it: what the scroll containers above the anchor, up to the positioned box's containing block, had moved it
 * by, with the sticky shifts, in device px (unit.h). Positive is toward the top and left, as a scroll offset of a horizontal
 * left-to-right container is: an anchor seen at its laid-out place less (x, y).
 */
typedef struct GLAY_RememberedScroll {
  GLAY_Node element; ///< The positioned box's element.
  int pseudo;        ///< Its ::GLAY_Pseudo.
  GLAY_Node anchor;  ///< The anchor's element.
  int anchor_pseudo; ///< Its ::GLAY_Pseudo.
  GLAY_Unit x;       ///< Physical, horizontally.
  GLAY_Unit y;       ///< Physical, vertically.
} GLAY_RememberedScroll;

/**
 * @brief The remembered scroll offsets the last successful glay_context_layout() used, for the caller to keep and give
 * back through the environment's view source (::GLAY_ViewSource::anchor_scroll): one for each anchor of each
 * anchor-positioned box. A caller replaces what it keeps with what a layout reports, so that an element that stopped
 * generating boxes is forgotten.
 *
 * @param count Set to the number of entries (0 for NULL, or before any layout).
 * @return The entries, valid until the next glay_context_layout() or glay_context_destroy(); NULL when there are none.
 */
GLAY_API const GLAY_RememberedScroll * glay_context_remembered_scrolls(const GLAY_Context * context, size_t * count);

/** @brief Which position option one box with position options was laid out with (CSS Anchor Positioning 1, "Recording
 * the last successful position option"). */
typedef struct GLAY_PositionChoice {
  GLAY_Node element;              ///< The element.
  GLAY_Pseudo pseudo;             ///< Its pseudo-element, or ::GLAY_PSEUDO_NONE.
  size_t option;                  ///< The entry of `position-try-fallbacks` in effect, or ::GLAY_POSITION_OPTION_NONE.
  GMARK_CSS_Flow containing_flow; ///< The flow of its containing block, which the try tactics were read in.
} GLAY_PositionChoice;

/**
 * @brief The position option in effect for each box with `position-try-fallbacks` in the last layout.
 *
 * The specification records a box's *last successful position option* "at the time that ResizeObserver events are
 * determined and delivered": the caller records each of these then
 * (markup's gmark_cssom_document_set_position_option(), with ::GLAY_POSITION_OPTION_NONE taking a record back), reports
 * a ::GLAY_CHANGE_STYLE of the elements whose record changed, and lays out again. A recorded option is kept while the
 * box does not overflow with it.
 *
 * @param context The context.
 * @param count Receives the number of boxes; may be NULL.
 * @return The choices, the context's, valid until its next layout or its destruction; NULL where there are none.
 */
GLAY_API const GLAY_PositionChoice * glay_context_position_choices(const GLAY_Context * context, size_t * count);

/** @brief How much of its named flow a region shows (CSS Regions 1, "regionOverset"). */
typedef enum GLAY_RegionState {
  GLAY_REGION_EMPTY = 0, ///< The flow ended in a region before it, or has no content.
  GLAY_REGION_FIT,       ///< Its part of the flow fits; there may be more in the next region.
  GLAY_REGION_OVERSET    ///< It is the last that the flow can use, and the rest of the flow does not fit.
} GLAY_RegionState;

/** @brief One CSS Region: an element that shows a part of a named flow (CSS Regions 1, "flow-from"). */
typedef struct GLAY_Region {
  GLAY_Node element;
  const char * flow;      ///< The name of its flow, UTF-8, NUL-terminated.
  GLAY_Node scope;        ///< The element with style containment the name is scoped to; NULL for the document.
  size_t place;           ///< Its place in the flow's region chain, from 0.
  GLAY_RegionState state;
  GLAY_Pseudo pseudo;     ///< ::GLAY_PSEUDO_NONE where `element` is the region, else the pseudo-element of it that is.
} GLAY_Region;

/**
 * @brief The regions of the last layout: what a script binding answers `NamedFlow` and `regionOverset` from.
 *
 * A flow's `overset` is that its last region that is not empty is overset; its `firstEmptyRegionIndex` is the lowest place among its
 * empty ones. An element with `flow-from` that is no region, for example one inside its own flow, is not here.
 *
 * @param context The context.
 * @param count Receives the number of regions; may be NULL.
 * @return The regions, those of one flow together and in document order; the context's, valid until its next layout or its
 *   destruction; NULL where there are none.
 */
GLAY_API const GLAY_Region * glay_context_regions(const GLAY_Context * context, size_t * count);

/** @brief What the context has done, for tests and tools: every count since the context was made. */
typedef struct GLAY_ContextStats {
  uint64_t box_builds;   ///< Times the box tree was generated from the styled tree.
  uint64_t layouts;      ///< Layouts a mode computed (a box laid out, not taken from the cache).
  uint64_t cache_hits;   ///< Layouts answered from a box's cached result.
  uint64_t measures;     ///< Measures a mode computed: a box's min-content and max-content sizes found, not taken from the cache.
  uint64_t measure_hits; ///< Measures answered from a box's cached measure results.
  uint64_t sa_dictionaries; ///< Word-list segmenters the context made for `SA` runs: 0 or 1 (::GLAY_ContextOptions::sa_break_at).
  uint64_t container_passes; ///< Layouts done again inside a glay_context_layout() because a query container's box answered otherwise than its styles had read.
  uint64_t float_steps;  ///< Steps taken to place the floats in text and to find the room lines and formatting context roots have beside floats.
  uint64_t boxes;        ///< Boxes generated from the styled tree, in every generation together.
  uint64_t list_builds;  ///< Times one element's content was generated again alone (::GLAY_ContextOptions::restyles_reported).
} GLAY_ContextStats;

/** @brief The context's counts. Zeroes for NULL. */
GLAY_API GLAY_ContextStats glay_context_stats(const GLAY_Context * context);

/** @brief The face one character is set in (glay_context_font_for()). What it points to is the fonts table's (::GLAY_FontMatch). */
typedef struct GLAY_FontFor {
  const GFNT_Face * face;               ///< NULL: neither the faces of the query nor the table's `provider` have the character.
  size_t order;                         ///< Its place among the faces of the query, 0 the most preferred; past them all for the provider's.
  const GFNT_Variation * variation;     ///< As ::GLAY_FontMatch has it for the face, like the fields below.
  const GFNT_F16Dot16 * axes;
  bool optical_size_set;
  const GFNT_ShapeFeature * features;
  size_t feature_count;
  bool provided;                        ///< The face is the `provider`'s, and of none of the families asked for.
} GLAY_FontFor;

/**
 * @brief The face the context's fonts give a character: the first of the faces ::GLAY_Fonts::match has for `query` that maps it, else the
 * `provider`'s.
 *
 * It is for text that layout does not set and that is in the document's fonts all the same, `@font-face` rules and all: that of an inline
 * `svg` element, which its renderer sets. The table is asked, and its answer kept, as for the text layout sets.
 *
 * @param query The family list and the style. `family_named` says which names are generic families' keywords; NULL: none is.
 * @param language The OpenType language system tag of the text, or 0: for the provider.
 * @param out Receives the face, which is as valid as the table's answers are.
 * @return ::GLAY_OK, with no face too, and for a context without fonts; ::GLAY_ERR_INVALID; ::GLAY_ERR_OOM; and what `match` returns.
 */
GLAY_API GLAY_Result glay_context_font_for(GLAY_Context * context, const GFNT_FontQuery * query, uint32_t codepoint, GFNT_Tag language,
    GLAY_FontFor * out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_CONTEXT_H
