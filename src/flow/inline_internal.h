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
 * Inline layout (design.md §12, the inline part): what box generation asks about a style that is set in an inline
 * formatting context, the fonts it is set in, and the layout of a block container's inline formatting context
 * through layout-inline, into line box fragments and the inline box fragments on each line.
 */

#ifndef GHOTI_IO_GLAY_INLINE_INTERNAL_H
#define GHOTI_IO_GLAY_INLINE_INTERNAL_H

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/paint_text.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/unicode/break.h>

#include "../core/fragment_internal.h"
#include "../style/fonts_internal.h"
#include "float_internal.h"
#include "flow_internal.h"
#include "text_internal.h"

#include <stdbool.h>
#include <stddef.h>

/** The inline properties layout reads, by id. */
typedef struct GLAY_InlineProps {
  GMARK_CSS_Property_Id font_family, font_size, font_weight, font_style, font_width, line_height;
  GMARK_CSS_Property_Id letter_spacing, word_spacing, white_space_collapse, text_wrap_mode;
  GMARK_CSS_Property_Id content, list_style_type; /* of a marker: whether its text is a predefined symbol */
  GMARK_CSS_Property_Id color, text_shadow; /* paint only: a ::first-line that changes them still has styles on its line */
  GMARK_CSS_Property_Id text_indent, text_align_all, text_align_last;
  GMARK_CSS_Property_Id alignment_baseline, baseline_shift, box_decoration_break, unicode_bidi;
  GMARK_CSS_Property_Id dominant_baseline, baseline_source, font_variant_numeric;
  GMARK_CSS_Property_Id text_box_trim, text_box_edge, initial_letter, initial_letter_align, initial_letter_wrap;
  GMARK_CSS_Property_Id text_decoration_line, float_, position;
  GMARK_CSS_Property_Id ruby_position, ruby_align, ruby_merge, ruby_overhang, visibility;
} GLAY_InlineProps;

/** How many properties a ::first-line can set over its originating element that inline layout reads (the font, the
    line height, the spacing, the numeric variants, and the text properties a span reads, ::GLAY_TEXT_FIRST_LINE_PROPS). */
enum { GLAY_FIRST_LINE_PROPS = 13 + GLAY_TEXT_FIRST_LINE_PROPS };

/** An inter-character annotation's column in a block container's paragraph. */
typedef struct GLAY_InlineColumn {
  const GLAY_Box * box; /**< The annotation box, or its container where it has none. */
  double height, got;   /**< The column's length in px: with its percentages cyclic, and as last laid out. */
  double pad;           /**< What is added to its content's length to make it `height` again, px. */
  bool probe;
  GLAY_Unit basis;      /**< Its content box's height. */
} GLAY_InlineColumn;

typedef struct GLAY_InlineColumns {
  GLAY_InlineColumn * at;
  size_t count, cap;
} GLAY_InlineColumns;

/** Inline layout's state in a context: one per context, shared by its block modes. */
#define GLAY_KEPT_PARAGRAPHS 16
struct KeptParagraph;

typedef struct GLAY_InlineEnv {
  /* The paragraph being made is a MathML token's: its faces are set at the exact size, as the sizes math layout reads from them are. */
  bool exact_size;
  /* The paragraphs that broke in the layout in progress, the latest last, for their next fragments (inline_break.c); and how
     often one was used again. */
  struct KeptParagraph * kept[GLAY_KEPT_PARAGRAPHS];
  size_t kept_count;
  uint64_t kept_uses;
  struct GLAY_Shaped * shaped; /* the paragraphs last made in the layout in progress (inline_share.c); NULL: none */
  const GLAY_Allocator * a;
  const GLAY_FlowProps * flow;
  GLAY_InlineProps p;
  /* For the inline formatting context being laid out (glay__inline_layout()), set by its block container: its box, at
     which a walk up its inline boxes ends, and the containing block their relative insets resolve against. */
  const GLAY_Box * inset_owner;
  GLAY_InsetBasis inset;
  bool has_fonts;
  GLAY_Fonts fonts;
  uint64_t max_text_bytes;
  uint32_t math_extensions; ///< GLAY_ContextOptions::math_extensions.
  /* What the text U+2062 is replaced with in the paragraph being made: that of an operator a line of a formula breaks at
     (glay__math_shown_set()). NULL: nothing. */
  const char * math_shown;
  size_t math_shown_length;
  uint32_t max_math_glyphs; ///< GLAY_Limits::max_math_glyphs, for a formula's stretched glyphs.
  uint64_t max_shape_pixels, max_shape_steps; ///< GLAY_Limits', for the shape of an initial letter.
  struct GLAY_MathConstructionSlot * math_constructions; ///< What fonts can do with the glyphs of operators (math_operator.c), or NULL.
  /* The modes of an inline box and of a text run's box: never run (the block container that holds them lays their
     content out); each step fails if it is. */
  GLAY_Mode inline_mode, text_mode;
  /* A forced line break's box (an HTML `br`): a text run of one segment break that ends its line whatever the white space
     of its paragraph. Never run, like a text run's. */
  GLAY_Mode break_mode;
  /* An atomic inline's mode: the block mode, independent (an atomic inline is a block formatting context root), which
     the block container holding it runs before laying its paragraph out. */
  GLAY_BlockModeData atomic_data;
  GLAY_Mode atomic_mode;
  /* The same for `inline-flex`: an atomic inline whose inside is a flex formatting context. */
  GLAY_BlockModeData atomic_flex_data;
  GLAY_Mode atomic_flex_mode;
  GLAY_BlockModeData atomic_grid_data; ///< And the inline-grid's.
  GLAY_Mode atomic_grid_mode;
  /** And of the wrapper of an `inline-table`, which the layout context sets up with the tables' other modes. */
  GLAY_Mode atomic_table_mode;
  GLAY_Mode atomic_math_mode; ///< `inline math`: a math box in a line (math_internal.h).
  GLAY_Mode atomic_frameset_mode; ///< A `frameset` in a ruby box, where it is on a line (frameset_internal.h).
  /* The font cache: one entry per distinct query, kept until the context is destroyed. */
  GLAY_FontCache fonts_cache;
  /* The parts of an inline box split by a block-level box inside it (CSS 2 §9.2.1.1): box to flags. */
  struct GLAY_PartSlot * parts;
  size_t parts_cap, parts_count;
  /* The ::first-line styles of block container boxes that box generation found one for (a reference each): box to
     style. */
  struct GLAY_FirstLineSlot * first_lines;
  size_t first_lines_cap, first_lines_count;
  /* The Quirks Mode Standard's line height quirks (quirks and limited-quirks mode): the blocks ignore line-height quirk
     (no paragraph strut) and the line height calculation quirk (an inline box with no inline-axis border or padding adds
     nothing to a line's height but through text of its own there; collapsible white space removed at a line's start or
     end adds nothing). */
  bool line_quirks;
  /* The environment's device pixel ratio (glay__device_pixel_ratio()) of the layout in progress. A paragraph is laid out in
     device px, and this says how many of them its CSS pixel is, for what is defined in CSS pixels whatever the unit
     (GLAYINLINE_ParagraphOptions::css_px_per_unit). */
  double ratio;
  GMARK_CSS_Flow root_flow; ///< The principal writing mode, the root element's used one, of the layout in progress.
  /* How many parts of a device px the metrics of a font and the half-leading over its text are rounded to: 1, whole ones,
     but while an initial letter's size is being found (inline_letter.c). */
  double grid;
  GLAY_LangTable * langs; /* of the layout in progress */
  /* Where a line breaks inside an `SA` run: the caller's callback (`sa_given`), or the context's word-list segmenter,
     made the first time a paragraph holds an `SA` character (`sa_dict`, with `sa_made` counting it). The segmenter
     allocates through `sa_alloc`, which forwards to the context's allocator and sets `sa_failed` when it returns NULL:
     unicode's segmenter answers "no break" when memory runs out, and a paragraph made while that happened is failed
     with ::GLAY_ERR_OOM rather than laid out without its breaks. */
  bool (*sa_given)(void * user, const GUNI_BreakText * text, size_t start, size_t end, size_t position);
  void * sa_given_user;
  GUNI_SaDictionary * sa_dict;
  GUNI_Allocator sa_alloc;
  bool sa_failed;
  uint64_t sa_made;
  uint64_t float_steps; /* GLAY_ContextStats::float_steps */
  uint64_t root_steps;  /* of them, those the roots beside floats took in this layout (GLAY_Limits::max_float_steps) */
  /* What asking for a face in a presentation failed with while a paragraph was made (presentation_face()). */
  GLAY_Result presentation_failed;
  /* Of the lines being laid out: whether a break is right before the first line of the box, or right after its last one, as far
     as the boxes round it go. Set by the block container, and false otherwise. */
  bool after_break, before_break;
  /* And whether a box that spans the columns is before the row of columns the lines are in, or ends it (GLAY_Fragmentainer). */
  bool after_spanner, before_spanner;
  /* The group alignment of the lines being laid out (glay__inline_layout()'s); zeroed otherwise. */
  GLAY_TextGroup group;
  /* Set by the block container of a table cell alone. In a layout, where the alignment axis of its column lies, from the line-right
     edge of its content box; `character_sides`, in a measure, receives what its lines have beside it (inline_character.c). */
  GLAY_CharacterAxis character_axis;
  GLAY_CharacterSides * character_sides;
  /* The inter-character columns of the paragraph being made (glay__inline_column_heights()); NULL otherwise. */
  GLAY_InlineColumns * columns;
  /* The text properties (text.c): their ids, the hyphenators of the context's patterns, and the styled tree whose
     `lang` gives each element's content language (NULL, or a tree without it: no language is known). */
  GLAY_TextProps t;
  GLAY_Advances advances; /* t.advances: emptied at each layout */
  GLAY_Hyphenation hyph;
  const GLAY_StyledTree * tree;
  struct GLAY_Context * context; /* whose boxes these are: what glay__gen_style() is asked with */
  /* Whether a span's features were resolved through the styled tree's `feature_values` since the boxes were generated,
     and the version of the rules it was given then (context.c compares it at the next layout). */
  bool url_shape_read;  ///< A layout asked the tree's `url_shape` (motion.c): its boxes are made again at the next.
  bool feature_values_read;
  uint64_t feature_values_version;
} GLAY_InlineEnv;

/** A part of a split inline box: it continues one before it, or one after it. */
enum { GLAY_PART_PREV = 1, GLAY_PART_NEXT = 2 };

GLAY_Result glay__inline_env_init(GLAY_InlineEnv * env, const GMARK_CSS_Registry * registry, const GLAY_FlowProps * flow,
    const GLAY_Fonts * fonts, const GLAY_Limits * limits, const GLAY_Allocator * a, GLAY_Error * error);
void glay__inline_env_free(GLAY_InlineEnv * env);

/** Drop the paragraphs kept for their next fragments: before boxes or styles change, and when a layout ends. */
void glay__inline_kept_clear(GLAY_InlineEnv * env);
/* Let go of the paragraphs kept to be shared (inline_share.c). */
void glay__inline_shaped_clear(GLAY_InlineEnv * env);

/** The content language of `box`'s text: the styled tree's `lang` of the nearest element box at or above it. */
GLAY_Lang glay__inline_lang(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Record a split inline box's part flags (ORed in). */
GLAY_Result glay__inline_part_mark(GLAY_InlineEnv * env, const GLAY_Box * box, unsigned flags, GLAY_Error * error);
unsigned glay__inline_part_flags(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Forget every part (the box tree is generated again). */
void glay__inline_parts_clear(GLAY_InlineEnv * env);
/** Box `box` is to be freed, and what is kept by box is not (glay__gen_tree_drop()): what is kept of it goes, its paragraph with it, as another box
    may be made at its address. */
void glay__inline_forget(GLAY_InlineEnv * env, const GLAY_Box * box);

/** How a check refuses: the feature and its step, both static. */
typedef GLAY_Result (*GLAY_InlineRefuseFn)(void * user, const char * feature, const char * step, GLAY_Error * error);

/** Keep `style`, the ::first-line of block container `box` (a reference is taken), for the box tree's life. */
GLAY_Result glay__inline_first_line_put(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error);
/** The ::first-line style kept for `box`, or NULL. */
const GMARK_CSS_Computed_Style * glay__inline_first_line_get(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Release every ::first-line style kept (the box tree is generated again). */
void glay__inline_first_lines_clear(GLAY_InlineEnv * env);

/**
 * The properties inline layout reads that a ::first-line style `first` gives values other than its originating
 * element's `origin` (CSS Pseudo 4, 2.4: what it applies besides its decorations), written to `ids`
 * (::GLAY_FIRST_LINE_PROPS long); how many.
 */
size_t glay__inline_first_line_props(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * first,
    const GMARK_CSS_Computed_Style * origin, GMARK_CSS_Property_Id * ids);


/**
 * Where the first formatted line of block container `box` is when it is not in its own inline formatting context
 * (CSS Pseudo 4, 2.3): its first in-flow child, when that is a block container in the same block formatting context,
 * one that establishes an independent formatting context of its own included ("The first line of a block container
 * that does not itself participate in a block formatting context cannot be the first formatted line of an ancestor
 * element": a flow root does participate in its parent's). NULL when `box` lays out an inline formatting context, has
 * no in-flow child, or its first one is not a block container (a flex, grid or table formatting context, or a replaced
 * element). The one predicate box generation's checks and the layout's walk up share.
 */
const GLAY_Box * glay__inline_first_line_child(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** The same for `text-box-trim`, which a block that comes first in an inline box has a line for. */
const GLAY_Box * glay__inline_first_trim_child(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether `box`, in flow, is passed over in the search for a first or last line: an outside marker, or an anonymous block round
    phantom line boxes. A block-level box without a line is not: where it is first, there is no first formatted line. */
bool glay__inline_no_line_of(const GLAY_InlineEnv * env, const GLAY_Box * box);
/**
 * Whether `box` is that child of its parent for the last line box (CSS Inline 3, 6.1 `text-box-trim`): its last in-flow
 * child. Asked of the child, for every paragraph asks it, and no box knows its last child.
 */
bool glay__inline_last_line_child(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether a line has the `text-indent` of `po` as layout-inline indents it: `first` for the paragraph's first, `after_break` for
    one after a forced break. */
bool glay__inline_indented(const GLAYINLINE_ParagraphOptions * po, bool first, bool after_break);

/** Whether `k` is an anonymous block, left of an inline box beside a block in it, that has no line box but phantom ones. */
bool glay__inline_without_lines(const GLAY_InlineEnv * env, const GLAY_Box * k);
/** Whether the last line before a break between two children of `box` is trimmed there, by `box` or by one round it. */
bool glay__inline_trims_before_break(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether the first line of `box`, which comes first after a break, is trimmed there by a box round it. */
bool glay__inline_trims_after_break(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether a style's `text-decoration-line` is not `none`: its box decorates the text it propagates to. */
bool glay__inline_decorates(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style);

/** Whether a style's `initial-letter` is not `normal`. */
bool glay__inline_initial_letter(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style);

/**
 * A ::first-letter's `initial-letter`, `initial-letter-align` and `initial-letter-wrap` (CSS Inline 3, 7), checked
 * where box generation makes it: what layout-inline cannot size or wrap is refused by name.
 */
GLAY_Result glay__inline_check_initial_letter(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style,
    GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error);

/**
 * An atomic inline `box` first-most in its block container with `initial-letter` (CSS Inline 3, Initial Letter Layout:
 * an atomic initial letter), checked where box generation finds it: its values as glay__inline_check_initial_letter()
 * checks them, and what an atomic initial letter is not laid out with refused by name. `*built`: it is laid out as one
 * (the caller marks it, glay__box_set_atomic_letter()); else as an ordinary atomic inline.
 */
GLAY_Result glay__inline_check_atomic_letter(GLAY_InlineEnv * env, const GLAY_Box * box, GLAY_InlineRefuseFn refuse, void * user,
    bool * built, GLAY_Error * error);

/**
 * An atomic initial letter's automatic block size (CSS Inline 3, Sizing the Initial Letter Box: "if the box has an
 * automatic block size (height: auto), then its block size is determined as for an inline initial letter with
 * border-box alignment, and is definite"): its border box's, from its block container's styles and fonts alone.
 * Indefinite where `box` is not an atomic initial letter (glay__box_atomic_letter()), or `env` is NULL.
 */
GLAY_Result glay__inline_letter_block(GLAY_InlineEnv * env, const GLAY_Box * box, GLAY_Size * border_block, bool * clamped,
    GLAY_Error * error);

/** A block container's `text-box-edge` (CSS Inline 3, 6.2), checked where its inline content is set. */
GLAY_Result glay__inline_check_text_box(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error);

/** Whether a box is inline-level: an inline box, an atomic inline or a text run's box. */
bool glay__inline_level(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether `initial-letter` applies to inline-level box `box` where it sits (CSS Inline 3, Applicability): it is the
    first child of its parent, and each inline box it is in, up to its block container, is the first child of its own and
    has `initial-letter: normal`. Where it does not, its used value is `normal`. */
bool glay__inline_initial_applies(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether a box is an atomic inline (`inline-block`). */
bool glay__inline_atomic(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether `mode` is that of a frameset on a line (GLAY_InlineEnv::atomic_frameset_mode). */
bool glay__inline_frameset(const GLAY_InlineEnv * env, const GLAY_Mode * mode);

/** Whether an atomic inline has the style of the box it stands for and none of its own, so that properties of the box itself have their
    initial values: an anonymous replaced element or table. */
bool glay__inline_atom_unstyled(const GLAY_Box * atom);
/** The next atomic inline of the inline formatting context of `owner` after `after` (NULL: the first), in tree order,
    the order its paragraph holds them in: inside its inline boxes, not inside another atomic inline. NULL: none. */
const GLAY_Box * glay__inline_next_atom(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * after);
/** The next float of the inline formatting context of `owner` after `after` (NULL: the first), as
    glay__inline_next_atom() goes: a float in another float, or in an atomic inline, is theirs. NULL: none. */
const GLAY_Box * glay__inline_next_float(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * after);
/** Whether a box is a text run's box. */
bool glay__inline_text(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether a box is a forced line break's (an HTML `br`), whose text is one segment break that always ends its line. */
bool glay__inline_break(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether an inline box is `box-decoration-break: clone`. */
bool glay__inline_cloned(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether a block container lays out an inline formatting context: its first in-flow child is inline-level, it is a
    pseudo-element box whose text is its content, or its only child is its outside ::marker, whose line it makes. */
bool glay__inline_owner(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether the text of block container `box` starts with an initial letter (a `::first-letter` or a first-most inline-level box with an
    `initial-letter`). */
bool glay__inline_starts_with_letter(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** How far an outside ::marker of list item `item` is moved along the block axis (px, toward the block end) from where
    its exported baseline is on the item's first baseline, so that it is aligned by its baseline of the kind of the
    item's dominant baseline on the item's of that kind (CSS Inline 3, 4.2.2): each exported baseline is the one a line
    keeps (CSS Align 3, 9.1), generated from the root inline box's style `at.first` and `marker.first`, and the one of
    that kind is as far from it as layout-inline reads that box's first face. A NULL style has every baseline there. */
GLAY_Result glay__inline_marker_offset(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * item, GLAY_BaselineSource at,
    GLAY_BaselineSource marker, double * out, bool * clamped, GLAY_Error * error);
/** Whether a box is an outside ::marker (CSS Lists 3, `list-style-position: outside`): a block container placed by its
    list item, outside it, and not in flow. An inside one is an inline box. */
bool glay__inline_outside_marker(const GLAY_InlineEnv * env, const GLAY_Box * box);


/**
 * A style text or an inline box is set in: each value of an inline property layout implements that layout-inline
 * cannot take, and the style's fonts. `*settable` is false when its text cannot be set at all (no fonts, no face
 * matches); the refusal has been made. Every reader inline layout uses decides the same way, so the reporting form lays
 * a refused value out as its initial one.
 */
GLAY_Result glay__inline_check_style(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, bool * settable, GLAY_Error * error);

/** The block container's own: what its paragraph takes (white space, alignment, indent, its writing mode), and its
    style as the root inline box's (glay__inline_check_style()). `*settable` false: its inline content is refused. */
GLAY_Result glay__inline_check_container(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_InlineRefuseFn refuse, void * user, bool * settable, GLAY_Error * error);

/** Text set in a `display: contents` element's style `text`, directly in the inline box of style `outer` (the block
    container's for the root inline box, `root`): refused where its first available font's ascent less descent is not
    the box's, the box's line height is not `normal`, and either the box's strut is not counted (the line height quirks)
    or the box's line height is less than the difference. */
GLAY_Result glay__inline_check_loose_text(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * outer, bool root,
    const GMARK_CSS_Computed_Style * text, GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error);

/** Whether a style's vertical-align moves what is inside its box off that box's baseline: an alignment other than the
    baseline, or a shift. */
bool glay__inline_shifted(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style);

/**
 * An atomic inline's own style set in an inline formatting context (CSS 2 §9.2.2): its vertical-align, and what it is
 * aligned against. `container` is the block container's style, `parent` the inline box it is directly in (NULL for the
 * root inline box), `shifted` the nearest inline box it is inside whose vertical-align moves its content (NULL for none).
 */
GLAY_Result glay__inline_check_atomic(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * container,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * shifted, const GMARK_CSS_Computed_Style * style,
    GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error);

/** Whether a style's inline-axis margin, border or padding (at either end) is nonzero, as far as it can be told
    without the containing block: a percentage that is not zero counts. */
bool glay__inline_has_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow);
/** Whether an inline box of `style` takes the line height calculation quirk (the Quirks Mode Standard §3.3), as far as
    its style says: quirks or limited-quirks mode, and no inline-axis border or padding (its margins are not among the
    conditions), read as glay__inline_has_edges() reads them. Whether its content is text is the caller's. */
bool glay__inline_quirk_applies(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style);

/** Copy a paragraph's text: a carriage return, which markup's parser leaves only where a character reference made it, is a space, being
    "treated identically to spaces (U+0020) in all respects" (CSS Text 3, 4.1). */
void glay__inline_text_copy(char * to, const char * text, size_t length);

/** Whether `text` is all white space that collapses under `style` (CSS Text 3, 4.1.1). */
bool glay__inline_collapsible(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const char * text, size_t length);

/* ---- ruby (ruby.c): CSS Ruby 1's box fixup and pairing, over the box tree ---- */

/** The ruby part a box is (glay__ruby_role_of() of its style): ::GLAY_RUBY_NONE for a text run's box, a forced break's,
    an atomic inline's (a replaced element of a ruby display is an inline one) and every box whose `display` is not a
    ruby one. */
GLAY_RubyRole glay__ruby_role(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether `box` is the principal box of a `block ruby` or `run-in ruby` (::GLAY_RUBY_PRINCIPAL): a block box or an
    inline box of its element, whose children are those of its anonymous inline-level ruby container. */
bool glay__ruby_principal(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** What a ruby base is (CSS Ruby 1, 2.2 and 2.3). */
typedef enum GLAY_RubyBaseKind {
  GLAY_RUBY_BASE_BOX = 0, ///< A ruby base box (`display: ruby-base`): `first`.
  GLAY_RUBY_BASE_ANON,    ///< An anonymous ruby base: the run of sibling boxes `first` to `last` it wraps (2.2 step 3).
  GLAY_RUBY_BASE_SPACE,   ///< Inter-base or inter-segment white space (2.2 step 5): the run `first` to `last`; no
                          ///< annotation pairs with it alone.
  GLAY_RUBY_BASE_EMPTY    ///< An anonymous empty base, paired with an annotation that had no base (2.3.2).
} GLAY_RubyBaseKind;

typedef struct GLAY_RubyBase {
  GLAY_RubyBaseKind kind;
  const GLAY_Box * first, * last;
  const GLAY_Box * container; ///< The ruby base container box it is in; NULL: an anonymous one.
  size_t segment;             ///< Its ruby segment, from 0; SIZE_MAX for inter-segment white space.
} GLAY_RubyBase;

/** One ruby annotation, paired. */
typedef struct GLAY_RubyAnnotation {
  const GLAY_Box * box;           ///< The ruby annotation box; NULL: an anonymous annotation, the run `first` to `last`.
  const GLAY_Box * first, * last; ///< Its content: the box's children, or the anonymous one's run (text runs alone).
  const GLAY_Box * container;     ///< Its annotation container box; NULL: an anonymous one.
  size_t segment;                 ///< Its ruby segment, from 0.
  size_t level;                   ///< Its annotation level in its segment, from 0.
  size_t base_first, base_last;   ///< The bases it spans, indices of GLAY_RubyPlan::bases, inclusive.
  /** The one empty annotation an annotation container with no in-flow content is sized as (CSS Ruby 1, 3.1.2): `box`,
      `first` and `last` NULL, `container` that container. */
  bool empty;
  /** Inter-annotation white space (CSS Ruby 1, 2.2 step 6), the run `first` to `last` (`box` NULL), paired (2.3.2) with
      the inter-base white space between its neighbors' bases or with an anonymous empty base put between them. */
  bool white_space;
} GLAY_RubyAnnotation;

/**
 * A ruby structure, fixed up and paired: its base level in order (bases, and the white space kept between them) and its
 * annotations.
 */
typedef struct GLAY_RubyPlan {
  const GLAY_Box * ruby;          ///< The ruby container box; NULL: an anonymous one around the run `first` to `last`.
  const GLAY_Box * first, * last;
  GLAY_RubyBase * bases;
  size_t base_count, base_cap;
  GLAY_RubyAnnotation * annotations;
  size_t annotation_count, annotation_cap;
  size_t segment_count;
} GLAY_RubyPlan;

/** Whether `box` begins a run of misparented internal ruby boxes that an anonymous ruby container wraps (CSS Ruby 1,
    2.2 step 2): it is an internal ruby box whose parent is no ruby box, and no such box is before it in the run. */
bool glay__ruby_run_start(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** The plan of ruby container box `ruby`, or (`ruby` NULL) of the anonymous ruby container around the run that `first`
    begins (glay__ruby_run_start()), or around every child of a principal box (glay__ruby_principal()) whose first
    child `first` is. glay__ruby_plan_free() releases it, whatever the result. */
GLAY_Result glay__ruby_plan(const GLAY_InlineEnv * env, const GLAY_Box * ruby, const GLAY_Box * first, GLAY_RubyPlan * out,
    GLAY_Error * error);
void glay__ruby_plan_free(const GLAY_InlineEnv * env, GLAY_RubyPlan * plan);

/** The plan of the anonymous ruby container around the run of sibling boxes `first` to `last` (glay__ruby_nested()). */
GLAY_Result glay__ruby_plan_run(const GLAY_InlineEnv * env, const GLAY_Box * first, const GLAY_Box * last, GLAY_RubyPlan * out,
    GLAY_Error * error);

/** Whether box `k`, in an annotation's content that ends at its sibling `last` (NULL: at the end), begins a nested ruby
    (CSS Ruby 1, 2.2 step 2): a ruby container, or an internal ruby box an annotation does not hold properly, which with
    the internal boxes after it (and the white space between) an anonymous ruby container wraps; its last box in
    `*end`. */
bool glay__ruby_nested(const GLAY_InlineEnv * env, const GLAY_Box * k, const GLAY_Box * last, const GLAY_Box ** end);

/** Whether `box` is in a ruby annotation or annotation container, directly or in inline boxes in it: a nested ruby's,
    laid out with the annotation it is in (and checked with its outer ruby), never as a ruby of its own. */
bool glay__ruby_in_annotation(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether a plan is consistent with itself and its boxes: it names its container or its first box; every base and
    annotation it counts is held; every run reaches its last box among its siblings; every annotation spans bases the
    plan holds, in a segment it holds. ::GLAY_ERR_INTERNAL, with a message, when it is not. Every reader of a plan
    (inline_ruby.c's verdict, which box generation's check and the inline layout both go through) begins with it, so an
    inconsistent plan is never indexed. */
GLAY_Result glay__ruby_plan_check(const GLAY_RubyPlan * plan, GLAY_Error * error);

/**
 * What layout cannot lay out of a planned ruby, beyond the plan's own refusal (inline_ruby.c): the properties layout-inline's
 * annotations take, the line height, the text the annotations hold. Refused through `refuse`; `*taken` false when
 * there is one, and the ruby is then laid out as the inline boxes it is made of. Box generation and the layout ask the
 * same question.
 */
GLAY_Result glay__inline_ruby_check(GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, GLAY_InlineRefuseFn refuse, void * user,
    bool * taken, GLAY_Error * error);

/** What an inline formatting context's layout gives its block container. */
typedef struct GLAY_InlineOut {
  GLAY_Unit block_size; ///< The lines' total block size (phantom lines are none).
  bool has_lines;       ///< A line that is not phantom and not visually suppressed (CSS 2 §9.4.2): margins do not collapse through the container.
  GLAY_Baselines baselines; ///< The first and last such line's, as block offsets in the container.
  GLAY_BaselineSource baseline_source; ///< The root inline box styles of those lines (fragment_internal.h).
  /**
   * Under an active line clamp (CSS Overflow 4): what the lines did with it, as a box reports it (GLAY_ClampReport), but
   * that when found its `reach` is where the content ends, before any block overflow ellipsis shrank the line before the
   * clamp point, as a block offset from the content box's start (the frame of `block_size`). A line that is phantom is not
   * there, and holds no opportunity.
   */
  GLAY_ClampReport clamp;
  GLAY_Unit clamp_end;  ///< When found: where the content ends (the last line before the clamp point, and an initial letter), in that frame.
  bool has_line_room;  ///< A line that is not phantom or suppressed.
  GLAY_Unit line_room; ///< With `has_line_room`: the least room left on those lines, never negative.
} GLAY_InlineOut;

/** An atomic inline of a paragraph, as its block container found it: laid out, or measured. */
typedef struct GLAY_InlineAtom {
  const GLAY_Box * box;
  /* Laid out: its fragment (its border box) and its margins, in the block container's flow (an `auto` one is 0, CSS 2
     §10.3.9 and §10.6.6). */
  const GLAY_Fragment * fragment;
  GLAY_Unit margin_inline_start, margin_inline_end, margin_block_start, margin_block_end;
  /* Measured: its min-content and max-content contributions, margins included (CSS Sizing 3, 5.1). */
  GLAY_Intrinsic contribution;
  /* Said by the lines: it is in a ruby annotation that is hidden (CSS Ruby 1, 2.4), so no line of any fragment shows it. */
  bool unshown;
} GLAY_InlineAtom;

/** Whether `box` is inside an inter-character annotation (CSS Ruby 1, 4.1), which is a vertical-rl column in its
    horizontal block container: an atomic inline there is sized as content of that column. */
bool glay__inline_in_column(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** The inter-character annotation box (an `rt`, or an `rtc` with text of its own) whose column `box` is in; NULL none. */
const GLAY_Box * glay__inline_column_of(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether `box`, in an inter-character annotation, has a percentage or a stretch that reads the annotation box: a margin
 * or padding, and for an atomic inline a size. */
bool glay__inline_reads_column(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether any box of the inline formatting context of `owner` does (glay__inline_reads_column()). */
bool glay__inline_reads_columns(const GLAY_InlineEnv * env, const GLAY_Box * owner);

/**
 * The columns' heights, found with every percentage in them cyclic (`atoms` laid out so), for a container whose content
 * box is `width` wide: each column's GLAY_InlineColumn::basis is what a percentage in it then resolves against. With
 * GLAY_InlineEnv::columns set to them, glay__inline_layout() and glay__inline_measure() resolve them and keep each column
 * that height. `pass` is glay__inline_paragraph_make()'s (0 laid out; 2 a measure's, the atomic inlines outside the columns at their
 * contributions).
 */
GLAY_Result glay__inline_column_heights(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit width,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, int pass, GLAY_InlineColumns * columns,
    const GLAY_Allocator * a, bool * clamped, GLAY_Error * error);

/** The `text-group-align` of `style`, as a ::GLAY_TextGroupAlign. */
uint8_t glay__inline_text_group(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style);

/**
 * @brief A place along a line, or the length of an inline box on it, in px, to the nearest 1/64 px.
 *
 * Not glay_unit_from_measure(), which rounds up so that a box is never narrower than its text: layout-inline has each length on
 * its paragraph's own grid, so a sum of whole 1/64 px comes back a little over or under it, and rounded up it is 1/64 px too
 * far from the line's start whenever it is over.
 *
 * @return false, with *out untouched, for NaN; true otherwise.
 */
static inline bool glay__inline_position(double v, GLAY_Unit * out, bool * clamped) {
  return glay_unit_from_px(v < 0 ? v - GLAY_UNIT_LEAST_PX / 2 : v + GLAY_UNIT_LEAST_PX / 2, out, clamped);
}

/**
 * @brief Where a box of no width stands on a line of `style`'s block container that holds nothing else, px from the
 * content box's inline start: the static position of an inline-level out-of-flow box with no line of text to be on
 * (CSS Positioned Layout 3, 3.1), as `text-align` (and `text-align-last`, the line being its paragraph's last) and,
 * on the container's first formatted line, `text-indent` place it.
 */
double glay__inline_static_offset(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_Unit content_inline, bool first_line, bool * clamped);

/** Where the lines of a block container go on after a break, in its break token: compared by its bytes, so of one integer
    size. The byte says all of where the lines go on: what has none of its own there, an empty inline box or a float, is on
    one side of a break by the text alone (layout-inline's design.md, "A paragraph laid in pieces"). */
typedef struct GLAY_LinesData {
  uint32_t byte;            ///< The first byte of the paragraph's text not laid; 0: no lines.
  uint32_t lines;           ///< The line boxes laid, over every fragment so far.
  uint32_t hyphens;         ///< How many of the last of them, one after another, end at hyphenation points.
  uint32_t after_break;     ///< The last of them ends at a forced break.
  uint32_t floats;          ///< How many of the floats in the text have a place, over every fragment so far.
  uint32_t met;             ///< And how many the lines met: no fewer. The others wait, above the next line.
  uint32_t clear;           ///< The sides (GLAY_EXCLUSION_SIDE_*) a break before `byte` clears of floats that had no place yet.
  /** Under `text-wrap: balance` and `pretty`: the flow the lines were chosen in, from `set_byte` to the text's end, at the inline
      size `set_size`. At another, the lines that are left are chosen anew. -1: they are not chosen together. */
  int32_t set_size;
  uint32_t set_byte, set_lines, set_hyphens, set_after_break;
  uint32_t fit[2];          ///< The bits of what `text-fit` keeps for all the lines (Room::fit); 0: nothing.
  int32_t shown;            ///< The line at `byte` is higher than a page, and is shown in slices: how much of it earlier pages have.
  uint32_t at_byte;         ///< Where `byte` is in the text of `at`,
  const GLAY_Box * at;      ///< the box whose text or object it is in; NULL: in none, or at the text's end.
} GLAY_LinesData;

/** GLAY_LinesData::byte of lines that go on in the boxes of another tree (region_tree.h): it is known once their text is, by `at`. */
#define GLAY_LINES_MOVED UINT32_MAX

/** The fragmentainer the lines of a block container are laid in, and what they did there (inline_break.c). */
typedef struct GLAY_LineBreaks {
  GLAY_FragmentationKind kind;
  bool spread;                  ///< GLAY_Fragmentainer::spread.
  GLAY_Unit room;               ///< How much of it is left, from the start of the content box.
  GLAY_Unit full;               ///< Its whole size, the only one known, which the next one is taken to have.
  GLAY_Unit beyond;             ///< GLAY_Fragmentainer::cloned_end.
  bool movable;                 ///< Something is before the box in it, so that the box may begin in the next.
  GLAY_Unit before;             ///< And how much of it is before that.
  bool stays;                   ///< Where not one line fits, the first stays and overflows; else the box breaks before it.
  bool yields;                  ///< GLAY_Fragmentainer::yields: the break before the first line is as good as any.
  size_t stop;                  ///< Break after this many lines, counted from the box's start; 0: where it has to.
  size_t most;                  ///< A break is forced after this many of the lines still to come, where more follow; 0: none is.
  const GLAY_LinesData * from;  ///< Where they go on; NULL: they begin.
  uint32_t lines_before;        ///< GLAY_Fragmentainer::lines_before.
  /* What they did. */
  bool forced;                  ///< The break is that one.
  bool in_letter;               ///< It would be beside an initial letter that is several lines high, and is after it.
  bool reads_first;             ///< GLAY_InlineEnv::after_break counts for them.
  bool push;                    ///< The box is to begin in the next one: nothing is placed.
  bool broke;                   ///< They go on in the next one, from `to`, by a break of `appeal`; from their start where its `byte` is 0.
  GLAY_LinesData to;
  GLAY_BreakAppeal appeal;
  size_t best;                  ///< The best break they passed, where it is better than one taken: after so many lines from the box's start; 0: none.
  GLAY_BreakAppeal best_appeal;
  GLAY_Unit tallest;            ///< The tallest piece that no break may divide.
  GLAY_Unit letter;             ///< How far down an initial letter that begins in it reaches; 0: none does.
  bool trims;                   ///< One next to a break is trimmed there (`text-box-trim`).
  bool few_widows;              ///< Fewer than `widows` go on: so many have no room even alone.
  bool has_shortage;
  GLAY_Unit shortage;           ///< The least room more that would have changed the break.
} GLAY_LineBreaks;

/** Whether `line`, a line's fragment, is of a phantom line box (CSS 2 9.4.2). */
bool glay__inline_line_phantom(const GLAY_Fragment * line);

/** `orphans` or `widows` of `style`. */
uint32_t glay__inline_break_count(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id);

/**
 * Lay out the inline formatting context of `box` (glay__inline_owner()), whose content box is `content_inline` long
 * and begins at `origin` in its fragment, in its used `flow`: each line becomes a fragment with no box, a child of
 * `builder`, holding the fragments of the inline boxes and atomic inlines on it. `atoms` are its atomic inlines, laid
 * out, in the order glay__inline_next_atom() gives. Under an active `clamp` (NULL: none) its lines count the clamp
 * down (GLAY_LineClamp); the lines after a clamp point between two of them are marked visually suppressed in `builder`,
 * and the line a block overflow ellipsis goes on holds it as content (glay__inline_fragment_mark()). `percent_block` is what
 * a block-axis percentage of a box in it resolves against (an inline initial letter's `height`; NULL: indefinite).
 * `group` is the group alignment its line boxes are in (CSS Text 4, `text-group-align`; zeroed: none). `oofs` receives
 * the out-of-flow boxes among them with their static-position rectangles (CSS Positioned Layout 3, 3.1), from the
 * line's fragment or, below the last line, from `builder`'s border box. `floats` holds the floats around the paragraph and
 * its own (NULL: there are none around it, and its own go to `oofs`, for the caller to refuse). `breaks` is the fragmentainer
 * it is in (NULL: none).
 */
GLAY_Result glay__inline_layout(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    const GLAY_Size * percent_block, GLAY_LogicalOffset origin, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_LineClamp * clamp,
    const GLAY_TextGroup * group, GLAY_FragmentBuilder * builder, GLAY_OofList * oofs, GLAY_InlineFloats * floats, GLAY_LineBreaks * breaks,
    const GLAY_Allocator * a, GLAY_InlineOut * out, bool * clamped, GLAY_Error * error);

/**
 * The min-content and max-content sizes of the inline formatting context of `box` (glay__inline_owner()), its content
 * box's, in its used `flow` (CSS Sizing 3, intrinsic sizes): the widest unbreakable stretch and the widest line between
 * forced breaks, inline box edges and text-indent counted on the lines they are on, rounded up (design.md §2, rule 2).
 * `atoms` are its atomic inlines, measured (their contributions), each one unbreakable item. `percent_block` is as for
 * glay__inline_layout(); inline-axis percentages are cyclic here (CSS Sizing 3, 5.2.1). `floats` are the `float_count` floats in
 * it, in glay__inline_next_float() order: between two forced breaks they lie beside the text and one another in the
 * max-content size, and the min-content one leaves them to the caller. `lead` is what floats just before it take on the two
 * sides (inline start, inline end) of its first line.
 */
GLAY_Result glay__inline_measure(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_FloatSize * floats, size_t float_count,
    const GLAY_Unit lead[2], const GLAY_Allocator * a, GLAY_Intrinsic * out, bool * clamped, GLAY_Error * error);

/** What a block container judges its lines' `text-overflow` again with (glay__inline_judge_overflow()): the perspective it
 * gives its children (NULL: none) and its element's box, whose children alone it reaches (CSS Transforms 2, 6). */
typedef struct GLAY_InlineJudge {
  const GLAY_FragmentTransform * perspective;
  const GLAY_Box * owner;
} GLAY_InlineJudge;

/** A ::GLAY_FragmentJudge (core/fragment_internal.h) for a line `text-overflow` marks over transformed atomic inlines;
 * `ctx` a ::GLAY_InlineJudge. */
GLAY_Result glay__inline_judge_overflow(void * ctx, const GLAY_Fragment * line, double x, double y, void ** attachment,
    void (**release)(void * attachment), GLAY_Error * error);

/**
 * The glyph data of a line: for a line's fragment (one glay__inline_layout() made, which has no box), its line as
 * layout-inline laid it out, valid as long as the fragment is, and the paragraph's text its runs' byte offsets are
 * into; NULL for any other fragment. The public accessor for painting is designed with painting (step 5).
 */
const GLAYINLINE_Line * glay__inline_fragment_line(const GLAY_Fragment * fragment, const char ** text, size_t * length);

/**
 * The block overflow ellipsis of a line's fragment (CSS Overflow 4, `block-ellipsis`): true when the line holds it, with
 * `*start` and `*end` its bytes in the text glay__inline_fragment_line() gives, which its runs are among. It is content
 * of the line, an inline box of its own (an anonymous inline, a child of the root inline box), not text of any element,
 * and the line's byte offsets around it are the paragraph's with it. false for a line with none and any other fragment.
 */
bool glay__inline_fragment_mark(const GLAY_Fragment * fragment, size_t * start, size_t * end);

/**
 * The string of the leader() (CSS Generated Content 3) whose run on a line's fragment starts at `byte` of the text
 * glay__inline_fragment_line() gives: its one laid out line, with `*text` and `*length` the string its runs' offsets are
 * in. That run's GLAYINLINE_LineRun::leader_count copies of it stand along the line, copy k at `leader_pos` + the
 * line's advance times k. NULL where no leader starts there.
 */
const GLAYINLINE_Line * glay__inline_fragment_leader(const GLAY_Fragment * fragment, size_t byte, const char ** text,
    size_t * length);

/** What `text-overflow` does on a line (CSS Overflow 4) and a mark on one edge: the public accessor's (paint_text.h). */
typedef GLAY_TextOverflowMark GLAY_InlineOverflowMark;
typedef GLAY_TextOverflow GLAY_InlineTextOverflow;

/**
 * The `text-overflow` marks of a line's fragment (one glay__inline_layout() made): true, with `*out` filled and valid as
 * long as the fragment is, when it has one; false, `*out` zeroed, for a line with none (its box does not clip, its edges'
 * values only clip, its content overflows no edge with a mark, it is visually suppressed) and any other fragment. The
 * public accessor for painting is designed with painting (step 5).
 */
bool glay__inline_fragment_text_overflow(const GLAY_Fragment * fragment, GLAY_InlineTextOverflow * out);

/** A box whose `text-decoration-line` decorates a run of text (CSS Text Decoration 4, 2.1), or its ::first-line: the public
    accessor's (paint_text.h). */
typedef GLAY_TextDecoration GLAY_InlineDecoration;

/**
 * The decorating boxes of run `run` of a line's fragment (one glay__inline_layout() made), innermost first, and how
 * many: the boxes the run's text is in, and the block containers above them, up to and including the nearest atomic
 * inline (whose ancestors' decorations do not reach its content), each whose `text-decoration-line` is not `none`, and
 * on the first formatted line the ::first-line of a box that has one that decorates. NULL with 0 for an atomic inline's
 * run, an outside marker's, and any fragment that is not a line's. Geometry only: what each line looks like is step 5's.
 */
const GLAY_InlineDecoration * glay__inline_run_decorations(const GLAY_Fragment * fragment, size_t run, size_t * count);

/** One run of a line's text: the text run's box, and the run's rectangle in the line fragment's physical px. */
typedef void (*GLAY_InlineTextRunFn)(void * ctx, const GLAY_Box * box, double x, double y, double width, double height);

/**
 * `fn` for each run of a line's fragment (one glay__inline_layout() made) that is the text of a box, in the line's
 * order: its box and its rectangle - along the line its advance, across it its face's ascent and descent about the
 * baseline it is set on (halved about a central one), moved by `position: relative`. None for any other fragment.
 */
void glay__inline_text_runs(const GLAY_Fragment * fragment, GLAY_InlineTextRunFn fn, void * ctx);

/**
 * Whether a line's fragment holds anything drawn that is no box's text: the block overflow ellipsis, a mark of
 * `text-overflow`, a leader's copies. They are painted with the line's text, and where it has none, by themselves.
 */
bool glay__inline_line_marked(const GLAY_Fragment * fragment);

/**
 * The fictional inline box a `::first-line` makes round the content of the line of `fragment` (CSS Pseudo-Elements 4, 2.1), in the
 * fragment's physical px: along the line the content without the spaces that hang at its end, across it the content area of the
 * `::first-line`'s font. False: the line is no such one, or has nothing on it.
 */
bool glay__inline_first_line_box(const GLAY_Fragment * fragment, double * x, double * y, double * width, double * height);

/** Whether `fragment` is a line that a `::first-line` styles, and not a phantom or suppressed one, whatever is on it. */
bool glay__inline_first_line(const GLAY_Fragment * fragment);

/**
 * One of the floats and absolutely positioned boxes in the text of the line `fragment`: number `*at` or a later one of its paragraph's, which
 * `*at` is then past. NULL: no more. One between the line's last text and the next line's first is on the next, as its static
 * position is.
 */
const GLAY_Box * glay__inline_line_out_of_flow(const GLAY_Fragment * fragment, size_t * at);

/** Whether `text-overflow` hides the atomic inline `box` on a line's fragment ("hide characters and atomic inline-level elements"). */
bool glay__inline_atomic_hidden(const GLAY_Fragment * fragment, const GLAY_Box * box);

/** What a span of a paragraph, and so a run of a line, is. */
typedef enum GLAY_InlineSpanKind {
  GLAY_INLINE_SPAN_TEXT = 0,    ///< The text of a text run's box.
  GLAY_INLINE_SPAN_MARKER,      ///< An outside or inside marker's content.
  GLAY_INLINE_SPAN_ATOMIC,      ///< An atomic inline (a replaced element, an inline block).
  GLAY_INLINE_SPAN_LEADER,      ///< A leader() (CSS Generated Content 3).
  GLAY_INLINE_SPAN_BLOCK_ELLIPSIS, ///< The block overflow ellipsis's text.
  GLAY_INLINE_SPAN_INITIAL_LETTER, ///< The object an initial letter is in its line.
  GLAY_INLINE_SPAN_OTHER,       ///< Any other object (an empty ruby base, a forced break).
  GLAY_INLINE_SPAN_HYPHEN,      ///< The hyphen a line breaking inside a word ends with.
  GLAY_INLINE_SPAN_TRUNCATION   ///< The truncation mark layout-inline drew.
} GLAY_InlineSpanKind;

/** A line's fragment, as the public accessor (paint_text.c) reads it. */
typedef struct GLAY_InlineLineView {
  const GLAYINLINE_Line * line;
  const char * text; ///< the paragraph's text the line's byte offsets are in
  size_t length;
  bool first_line;   ///< the paragraph is the block's first formatted line's, set in its ::first-line
  bool suppressed;   ///< visually suppressed
  bool phantom;      ///< CSS 2 9.4.2
  size_t annotation_count; ///< of the paragraph
} GLAY_InlineLineView;

/** `fragment`'s line, or false for a fragment that is not a line's (`*out` zeroed). */
bool glay__inline_line_view(const GLAY_Fragment * fragment, GLAY_InlineLineView * out);

/** glay_text_box_shift() of a line's fragment; 0 for another. */
double glay__inline_box_shift(const GLAY_Fragment * fragment, const GLAY_Box * box);

/** Run `run` of a line, with its box, its rectangle in the fragment's physical px before it is moved, how far `position:
 * relative` moves it, and where the fragment's coordinates and the line's glyphs' differ (origin). */
typedef struct GLAY_InlineRunView {
  const GLAYINLINE_LineRun * run;
  GLAY_InlineSpanKind kind;
  const GLAY_Box * box;      ///< the text run's, marker's, atomic's or leader's box; NULL for none
  const GMARK_CSS_Computed_Style * style; ///< the style its text is set in; NULL where it is not a box's own
  size_t span_start, span_end; ///< the paragraph's bytes of the span
  double x, y, width, height; ///< rectangle, fragment's physical px
  double dx, dy;             ///< `position: relative`'s displacement, physical px
  double origin_x, origin_y; ///< subtract from a glyph's coordinates for the fragment's
  double central;            ///< in a column, what `x` is short of a rectangle centered on the central baseline
  uint8_t symbol;            ///< SpanMeta::symbol
  bool symbol_outside;
  double symbol_ascent;
} GLAY_InlineRunView;

bool glay__inline_run_view(const GLAY_Fragment * fragment, size_t run, GLAY_InlineRunView * out);

/** Annotation `i` of a line, with the boxes of the ruby annotation and its container (NULL for an emphasis mark's). */
typedef struct GLAY_InlineAnnotationView {
  const GLAYINLINE_LineAnnotation * annotation;
  const GLAY_Box * box, * container;
  size_t run_count;          ///< the runs of its text (glay__inline_annotation_run_view())
  double x, y, width, height; ///< rectangle, fragment's physical px, before it is moved
  double dx, dy;             ///< a ruby annotation's displacement by its own boxes' `position: relative`, physical px
  double origin_x, origin_y; ///< subtract from a glyph's coordinates for the fragment's
} GLAY_InlineAnnotationView;

bool glay__inline_annotation_view(const GLAY_Fragment * fragment, size_t i, GLAY_InlineAnnotationView * out);

/** A run of the text of a ruby annotation of a line, as GLAY_InlineRunView is one of the line's own: its bytes and its span's are of its track's text. */
typedef struct GLAY_InlineAnnotationRunView {
  GLAY_InlineRunView run;
  const GLAYINLINE_LineAnnotation * track; ///< the annotation it is in: the line's, or one nested in that
  const GLAY_InlineDecoration * decorations; ///< what decorates it, innermost first
  size_t decoration_count;
  const char * bytes;        ///< the text from the run's span_start to its span_end
  double room_before, room_after; ///< what the track's column leaves of its text's spread, at an end of the track the run is at
} GLAY_InlineAnnotationRunView;

/** Run `run` of the text of annotation `i` of a line, the runs of those nested in it after its own; false for an emphasis mark. */
bool glay__inline_annotation_run_view(const GLAY_Fragment * fragment, size_t i, size_t run, GLAY_InlineAnnotationRunView * out);

/** glay_text_annotation_box_shift() of a line's annotation. */
double glay__inline_annotation_box_shift(const GLAY_Fragment * fragment, size_t i, size_t run, const GLAY_Box * box);

/** Span `i` of a line's paragraph: its box, what it is and its bytes. */
typedef struct GLAY_InlineSpanView {
  GLAY_InlineSpanKind kind;
  const GLAY_Box * box;
  size_t start, end;
} GLAY_InlineSpanView;

bool glay__inline_span_view(const GLAY_Fragment * fragment, size_t i, GLAY_InlineSpanView * out);

/** How many spans the line's paragraph has; 0 for a fragment that is not a line's. */
size_t glay__inline_span_count(const GLAY_Fragment * fragment);

/** glayinline_paragraph_decoration_layout() over the paragraph and layout `fragment`'s line is of. */
GLAY_Result glay__inline_decoration_layout(const GLAY_Fragment * fragment, size_t start, size_t end,
    GLAYINLINE_DecorationLine kind, double offset, double thickness, GLAYINLINE_DecorationSkipInk skip_ink,
    GLAYINLINE_DecorationLayout * out, GLAY_Error * error);

/** The run of the line whose bytes hold `byte`, SIZE_MAX for none. */
size_t glay__inline_run_of_byte(const GLAY_Fragment * fragment, size_t byte);

/** The glyph data of an initial letter's fragment (an inline box fragment of a ::first-letter, or of an inline box, with
    `initial-letter`; one per line of a multi-line letter): its own paragraph's line there, laid out at its size, and its
    text; NULL for any other fragment. */
const GLAYINLINE_Line * glay__inline_fragment_letter(const GLAY_Fragment * fragment, const char ** text, size_t * length);

/** Where the origin of that line's coordinates is from the fragment's top left, px (glay_text_letter_origin()). */
bool glay__inline_fragment_letter_origin(const GLAY_Fragment * fragment, double * x, double * y);

#endif // GHOTI_IO_GLAY_INLINE_INTERNAL_H
