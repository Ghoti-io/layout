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
 * The text properties (design.md §12, "The text properties"): each computed value of CSS Fonts 4 and 5, CSS Text 4,
 * the emphasis marks of CSS Text Decoration 4 and `text-combine-upright` mapped to the field of layout-inline's span
 * style or paragraph options that takes it, the values layout-inline has no field for refused by name, and the
 * content language those need.
 */

#ifndef GHOTI_IO_GLAY_TEXT_INTERNAL_H
#define GHOTI_IO_GLAY_TEXT_INTERNAL_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_font_rules.h>

#include <stdbool.h>
#include <stddef.h>

/** The advances a layout keeps: a few font settings are what a document's paragraphs are set in. A setting with more features or
    axes than these is shaped for each time. */
enum { GLAY_ADVANCE_SLOTS = 8, GLAY_ADVANCE_FEATURES = 8, GLAY_ADVANCE_COORDS = 8 };

/** The advance of one character as a face shapes it with one set of features and one location, in the face's units. */
typedef struct GLAY_Advance {
  const GFNT_Face * face; ///< NULL: an empty slot.
  uint32_t cp;
  uint32_t value_count, coord_count;
  uint32_t values[GLAY_ADVANCE_FEATURES][2]; ///< Each feature's tag and value (all of one glyph: a feature of one character alone is its own).
  size_t ranges[GLAY_ADVANCE_FEATURES][2];   ///< And its range.
  GFNT_F2Dot14 coords[GLAY_ADVANCE_COORDS];
  GFNT_DeltaRounding rounding;
  double advance;
} GLAY_Advance;

/** The advances asked for last (a `tab-size` number asks for a space's in every paragraph). Zeroed: empty. A face is known by its
    address, so it is emptied at each layout, as the caller may free a face between two. */
typedef struct GLAY_Advances {
  GLAY_Advance slot[GLAY_ADVANCE_SLOTS];
  unsigned next;
} GLAY_Advances;

/** The text properties layout reads, by id. */
typedef struct GLAY_TextProps {
  GMARK_CSS_Property_Id font_feature_settings, font_kerning, font_language_override, font_optical_sizing, font_size_adjust;
  GMARK_CSS_Property_Id font_synthesis_weight, font_synthesis_style, font_synthesis_small_caps, font_synthesis_position;
  GMARK_CSS_Property_Id font_variant_alternates, font_variant_caps, font_variant_east_asian, font_variant_emoji;
  GMARK_CSS_Property_Id font_variant_ligatures, font_variant_position, font_variation_settings;
  GMARK_CSS_Property_Id hyphens, hyphenate_character, hyphenate_limit_chars, hyphenate_limit_last, hyphenate_limit_lines,
      hyphenate_limit_zone;
  GMARK_CSS_Property_Id line_break, word_break, overflow_wrap, tab_size, text_transform, text_justify, text_wrap_style;
  GMARK_CSS_Property_Id text_align_all, text_align_last;
  GMARK_CSS_Property_Id text_autospace, text_autospace_size, text_spacing_trim, white_space_trim, word_space_transform, wrap_before, wrap_after,
      wrap_inside;
  GMARK_CSS_Property_Id text_group_align, line_padding, line_fit_edge, text_emphasis_style, text_emphasis_position, writing_mode,
      text_emphasis_skip;
  GMARK_CSS_Property_Id math_depth;
  bool ssty; ///< Text at a `math-depth` above 0 is set in the font's `ssty` forms (::GLAY_MATH_EXTENSION_SSTY).
  GMARK_CSS_Property_Id text_combine_upright, inline_sizing, text_fit, hanging_punctuation;
  struct GLAY_Advances * advances; ///< Or NULL: every advance is shaped for.
} GLAY_TextProps;

/** Find every id in `registry`; ::GLAY_ERR_INTERNAL naming the first it lacks. */
GLAY_Result glay__text_props_init(GLAY_TextProps * t, const GMARK_CSS_Registry * registry, GLAY_Error * error);

/** An element's content language (BCP 47, as the styled tree's `lang` gives it): `tag` NULL when it is not known. */
typedef struct GLAY_Lang {
  const char * tag;
  size_t length;
} GLAY_Lang;

/** The languages the styled tree gave in one layout, by element, so that no element is asked twice however many texts are
    below it. Zeroed but for `a`: empty. */
typedef struct GLAY_LangTable {
  const GLAY_Allocator * a;
  struct GLAY_LangSlot * slots;
  size_t cap, count;
  uint64_t pass;
  bool failed; ///< Memory ran out: the layout fails when it ends (context_layout()).
} GLAY_LangTable;

/** A new layout begins: the tree may have changed. */
void glay__lang_table_next(GLAY_LangTable * table);
void glay__lang_table_free(GLAY_LangTable * table);

/** The content language of `element` (NULL: none is known), its own or the one it inherits. */
GLAY_Lang glay__lang_of(GLAY_LangTable * table, const GLAY_StyledTree * tree, GLAY_Node element);

/** The CJK content language a BCP 47 tag selects (::GLAYINLINE_TextStyle::content_language, which layout-inline's
    segment break rule reads), as a span in `lang` is given. */
GLAYINLINE_ContentLanguage glay__content_language(GLAY_Lang lang);

/* Whether the underline of a column is on the right by the language alone (GLAY_TextDecoration::underline_right). */
bool glay__underline_right(GLAY_Lang lang);

/** The hyphenation patterns of the context (::GLAY_ContextOptions::hyphenation), one hyphenator per entry. */
typedef struct GLAY_Hyphenation {
  const GLAY_Allocator * a;
  struct GLAY_HyphEntry * items;
  size_t count;
} GLAY_Hyphenation;

/** Build one hyphenator per entry of `patterns` (copying the language tags). ::GLAY_ERR_INVALID naming `hyphenation` for
    an entry without a language or patterns, or patterns layout-inline refuses; ::GLAY_ERR_OOM. */
GLAY_Result glay__hyphenation_init(GLAY_Hyphenation * h, const GLAY_HyphenationPatterns * patterns, size_t count,
    const GLAY_Allocator * a, GLAY_Error * error);
void glay__hyphenation_free(GLAY_Hyphenation * h);

/** The hyphenator for `lang`: the entry whose language is `lang` or a prefix of it that ends at a subtag (RFC 4647's
    basic filtering, `en` serving `en-US`), the longest such; NULL for none. */
const GLAYINLINE_PatternHyphenator * glay__hyphenation_for(const GLAY_Hyphenation * h, GLAY_Lang lang);

/** Memory a paragraph's span styles point into (features, variation coordinates, the hyphenation table): freed with the
    paragraph. */
typedef struct GLAY_TextStore {
  const GLAY_Allocator * a;
  void ** blocks;
  size_t count, cap;
} GLAY_TextStore;

void * glay__text_store_alloc(GLAY_TextStore * s, size_t bytes);
void glay__text_store_free(GLAY_TextStore * s);

/** How a check refuses (the inline checks' form): the feature and its step, both static. */
typedef GLAY_Result (*GLAY_TextRefuseFn)(void * user, const char * feature, const char * step, GLAY_Error * error);

/**
 * The values of `style` that apply to its text and that layout does not build: each refused by name. What is taken is set
 * by glay__text_span().
 */
GLAY_Result glay__text_check_span(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, GLAY_TextRefuseFn refuse,
    void * user, GLAY_Error * error);

/** `hyphens: auto` on `style`, whose element is in `lang`, with no patterns for it: refused by name (reported, not silent). */
GLAY_Result glay__text_check_hyphens(const GLAY_TextProps * t, const GLAY_Hyphenation * hyph, const GMARK_CSS_Computed_Style * style,
    GLAY_Lang lang, GLAY_TextRefuseFn refuse, void * user, GLAY_Error * error);

/** The computed value `v` of `font-size-adjust` (NULL: the initial one) as inline layout takes it. */
void glay__text_size_adjust(const GMARK_CSS_Value * v, GLAYINLINE_SizeAdjust * out);

/**
 * The first face of `ts` as text in `style` is set in it: its location, by `font-variation-settings` and the optical size, NULL
 * for the face's default, and its size, by `font-size-adjust`. `ts` is glay__inline_text_style()'s of the style, and `match` the
 * answer its faces are of. A location
 * other than the caller's is in `store`.
 */
GLAY_Result glay__text_first_font(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_TextStyle * ts,
    const GLAY_FontMatch * match, GLAY_TextStore * store, const GFNT_Variation ** variation, double * size, GLAY_Error * error);

/** Whether text in `style` is hyphenated automatically (`hyphens: auto`). */
bool glay__text_hyphenates(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style);

/** How many text properties a span reads that a ::first-line can set (::glay__text_first_line_props()). */
enum { GLAY_TEXT_FIRST_LINE_PROPS = 34 };

/** The text properties layout reads per span (font features and variations, `text-transform`, the emphasis marks, the
    spacing and trimming of CSS Text 4, and those a span is checked for) that
    a ::first-line `first` gives values other than its element `origin`, written to `ids`
    (::GLAY_TEXT_FIRST_LINE_PROPS long); how many. */
size_t glay__text_first_line_props(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * first,
    const GMARK_CSS_Computed_Style * origin, GMARK_CSS_Property_Id * ids);

/** Whether `style`'s `font-variant-alternates` has a functional value, one that names a feature value of
    `@font-feature-values` (CSS Fonts 4, 6.8): every value but `normal` and `historical-forms`. */
bool glay__text_alternates_named(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style);

/**
 * The features the functional values of `style`'s `font-variant-alternates` select through `values`, the
 * `@font-feature-values` of one family (NULL for a family with none, and for a generic family, to which they never
 * apply): at most `cap` written to `out`, in the order the value names them; the return is how many. A name the family
 * does not define, and an index OpenType has no feature for, select nothing (CSS Fonts 4, 6.8 and 6.9.3).
 */
size_t glay__text_alternates(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Feature_Values * values,
    GFNT_ShapeFeature * out, size_t cap);

/**
 * The features `font-variant-alternates` selects for a span through `@font-feature-values`
 * (glay__text_alternates(), by family): `every` for all its faces where `each` is NULL, else `each[i]` for its face
 * `i`, of `each_count[i]`, and none for a face beyond them.
 */
typedef struct GLAY_TextAlternates {
  const GFNT_ShapeFeature * every;
  size_t every_count;
  const GFNT_ShapeFeature * const * each;
  const size_t * each_count;
} GLAY_TextAlternates;

/**
 * Fill the text properties of a span style `ts` (whose faces, `match`'s, and size and spacing are set) from `style`, set in `lang`:
 * features (`numeric` is the `font-variant-numeric` value the span is set with, the ::first-line's where it sets one;
 * `alternates` those its `font-variant-alternates` names through `@font-feature-values` (NULL: none),
 * the language system, the content language, the case tailoring, each face's location, the capitals, position and
 * synthesis, `font-size-adjust`, `text-transform`, `text-combine-upright` and the spacing values. What it points to is
 * allocated from `store`. ::GLAY_ERR_OOM; ::GLAY_ERR_INTERNAL for a face whose axes the font library cannot read.
 */
GLAY_Result glay__text_span(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * numeric,
    const GLAY_TextAlternates * alternates, GLAY_Lang lang, const GLAY_FontMatch * match, GLAYINLINE_TextStyle * ts,
    GLAY_TextStore * store, GLAY_Error * error);

/** `line-padding` of `style`, px (CSS Text 4, #line-padding). */
/* The advance of the character `cp` in the style `ts`, px; 0 when it cannot be had. */
double glay__text_char_advance(const GLAYINLINE_TextStyle * ts, uint32_t cp);
double glay__text_line_padding(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style);

/** The spacing values (`text-autospace`, `text-spacing-trim`) of `style`, as a span's ::GLAYINLINE_TextSpacingValues. */
void glay__text_spacing(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, GLAYINLINE_TextSpacingValues * out);

/**
 * The text properties of `style` that apply to text, and so to each inline box, as layout-inline's box rules. `strut` is
 * the root inline box's span style, whose first face's space a `tab-size` number counts in. `hyphens: auto` is
 * ::GLAYINLINE_HYPHENS_AUTO here; the caller makes it manual where no span has patterns.
 */
void glay__text_rules(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_TextStyle * strut,
    GLAYINLINE_TextRules * out);
bool glay__text_rules_equal(const GLAYINLINE_TextRules * a, const GLAYINLINE_TextRules * b);

/** A `hyphenate-limit-zone` calculation, resolved against each line's width, and the zoom of its element. */
typedef struct GLAY_TextZone {
  const GMARK_CSS_Value * value;
  double zoom;
} GLAY_TextZone;

/**
 * The paragraph options a block container's `style` sets: its own (`text-wrap-style`, the hyphenation limits of the block,
 * the spacing defaults) and, from `line`, the root inline box's text rules (the ::first-line's on the first line, else
 * `style`). `hyphens: auto` is left manual, with no hyphenator: the patterns are each span's language's, which the caller
 * sets. `zone` is where a `hyphenate-limit-zone` that is a calculation is kept, for the paragraph options to point at:
 * it lasts as long as the paragraph.
 */
void glay__text_paragraph(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Computed_Style * line,
    const GLAYINLINE_TextStyle * strut, GLAY_TextZone * zone, GLAYINLINE_ParagraphOptions * po);

/** A box's `text-justify` as layout-inline takes it. */
GLAYINLINE_Justify glay__text_justify(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style);
/** `text-emphasis-style` of `style`: whether it has marks, and the annotation (kind, position, mark) for a span with them.
    The caller sets the range and the style. */
bool glay__text_emphasis(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, GLAYINLINE_Annotation * out);

/** `inline-sizing: stretch` on an inline box's `style`. */
bool glay__text_stretch(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style);

/** CSS Text 5 `text-fit` of a block container's style, as layout-inline's glayinline_layout_text_fit() takes it: false
    for `none`. A limit of 0 is none (an omitted percentage). */
bool glay__text_fit(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * style, GLAYINLINE_TextFitMode * mode,
    GLAYINLINE_TextFitScope * scope, double * limit);

#endif // GHOTI_IO_GLAY_TEXT_INTERNAL_H
