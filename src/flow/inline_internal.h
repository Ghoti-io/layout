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
#include <ghoti.io/layout-inline/layout.h>

#include "flow_internal.h"

#include <stdbool.h>
#include <stddef.h>

/** The inline properties layout reads, by id. */
typedef struct GLAY_InlineProps {
  GMARK_CSS_Property_Id font_family, font_size, font_weight, font_style, font_width, line_height;
  GMARK_CSS_Property_Id letter_spacing, word_spacing, white_space_collapse, text_wrap_mode;
  GMARK_CSS_Property_Id text_indent, text_align_all, text_align_last;
  GMARK_CSS_Property_Id alignment_baseline, baseline_shift, box_decoration_break, unicode_bidi;
  GMARK_CSS_Property_Id dominant_baseline, baseline_source, font_variant_numeric;
} GLAY_InlineProps;

/** One font query's answer, as the context keeps it. */
typedef struct GLAY_FontEntry {
  GLAY_FontMatch match;
  double ascent;  ///< The first face's ascent (font-wide metrics), in ems.
  double descent; ///< Its descent, positive, in ems.
  double gap;     ///< Its line gap, in ems.
} GLAY_FontEntry;

/** Inline layout's state in a context: one per context, shared by its block modes. */
typedef struct GLAY_InlineEnv {
  const GLAY_Allocator * a;
  const GLAY_FlowProps * flow;
  GLAY_InlineProps p;
  bool has_fonts;
  GLAY_Fonts fonts;
  uint64_t max_text_bytes;
  /* The modes of an inline box and of a text run's box: never run (the block container that holds them lays their
     content out); each step fails if it is. */
  GLAY_Mode inline_mode, text_mode;
  /* An atomic inline's mode: the block mode, independent (an atomic inline is a block formatting context root), which
     the block container holding it runs before laying its paragraph out. */
  GLAY_BlockModeData atomic_data;
  GLAY_Mode atomic_mode;
  /* The font cache: one entry per distinct query, kept until the context is destroyed. */
  struct GLAY_FontSlot * fonts_slots;
  size_t fonts_cap, fonts_count;
  /* The parts of an inline box split by a block-level box inside it (CSS 2 §9.2.1.1): box to flags. */
  struct GLAY_PartSlot * parts;
  size_t parts_cap, parts_count;
} GLAY_InlineEnv;

/** A part of a split inline box: it continues one before it, or one after it. */
enum { GLAY_PART_PREV = 1, GLAY_PART_NEXT = 2 };

GLAY_Result glay__inline_env_init(GLAY_InlineEnv * env, const GMARK_CSS_Registry * registry, const GLAY_FlowProps * flow,
    const GLAY_Fonts * fonts, const GLAY_Limits * limits, const GLAY_Allocator * a, GLAY_Error * error);
void glay__inline_env_free(GLAY_InlineEnv * env);

/** Record a split inline box's part flags (ORed in). */
GLAY_Result glay__inline_part_mark(GLAY_InlineEnv * env, const GLAY_Box * box, unsigned flags, GLAY_Error * error);
unsigned glay__inline_part_flags(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Forget every part (the box tree is generated again). */
void glay__inline_parts_clear(GLAY_InlineEnv * env);

/** Whether a box is inline-level: an inline box, an atomic inline or a text run's box. */
bool glay__inline_level(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether a box is an atomic inline (`inline-block`). */
bool glay__inline_atomic(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** The next atomic inline of the inline formatting context of `owner` after `after` (NULL: the first), in tree order,
    the order its paragraph holds them in: inside its inline boxes, not inside another atomic inline. NULL: none. */
const GLAY_Box * glay__inline_next_atom(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * after);
/** Whether a box is a text run's box. */
bool glay__inline_text(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether a block container lays out an inline formatting context: its first in-flow child is inline-level, it is a
    pseudo-element box whose text is its content, or its only child is its outside ::marker, whose line it makes. */
bool glay__inline_owner(const GLAY_InlineEnv * env, const GLAY_Box * box);
/** Whether a box is an outside ::marker (CSS Lists 3, `list-style-position: outside`): a block container placed by its
    list item, outside it, and not in flow. An inside one is an inline box. */
bool glay__inline_outside_marker(const GLAY_InlineEnv * env, const GLAY_Box * box);

/** How a check refuses: the feature and its step, both static. */
typedef GLAY_Result (*GLAY_InlineRefuseFn)(void * user, const char * feature, const char * step, GLAY_Error * error);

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

/**
 * A style set inside an inline formatting context beside the box it is in: `container` the block container's,
 * `parent` the inline box it is directly in (NULL for the root inline box), `child` its own; `box`: it is an inline
 * box's (not text's, whose style is an element's that generates no box here). The paragraph-wide
 * properties must be the container's, and an inline box inside another must not need a line box contribution of the
 * outer one that layout-inline cannot make.
 */
GLAY_Result glay__inline_check_nested(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * container,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * child, bool box, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error);

/** An inside ::marker's style (CSS Lists 3, 3.5), an inline box beside `container` and `parent` as
    glay__inline_check_nested() has it, whose `unicode-bidi: isolate` (the UA sheet's) is taken: its content is one span. */
GLAY_Result glay__inline_check_marker(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * container,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse, void * user,
    GLAY_Error * error);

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

/** Whether `text` is all white space that collapses under `style` (CSS Text 3, 4.1.1). */
bool glay__inline_collapsible(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const char * text, size_t length);

/** What an inline formatting context's layout gives its block container. */
typedef struct GLAY_InlineOut {
  GLAY_Unit block_size; ///< The lines' total block size (phantom lines are none).
  bool has_lines;       ///< A line that is not phantom (CSS 2 §9.4.2): margins do not collapse through the container.
  GLAY_Baselines baselines; ///< The first and last line's, as block offsets in the container.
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
} GLAY_InlineAtom;

/**
 * Lay out the inline formatting context of `box` (glay__inline_owner()), whose content box is `content_inline` long
 * and begins at `origin` in its fragment, in its used `flow`: each line becomes a fragment with no box, a child of
 * `builder`, holding the fragments of the inline boxes and atomic inlines on it. `atoms` are its atomic inlines, laid
 * out, in the order glay__inline_next_atom() gives.
 */
GLAY_Result glay__inline_layout(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    GLAY_LogicalOffset origin, const GLAY_InlineAtom * atoms, size_t atom_count, GLAY_FragmentBuilder * builder,
    const GLAY_Allocator * a, GLAY_InlineOut * out, bool * clamped, GLAY_Error * error);

/**
 * The min-content and max-content sizes of the inline formatting context of `box` (glay__inline_owner()), its content
 * box's, in its used `flow` (CSS Sizing 3, intrinsic sizes): the widest unbreakable stretch and the widest line between
 * forced breaks, inline box edges and text-indent counted on the lines they are on, rounded up (design.md §2, rule 2).
 * `atoms` are its atomic inlines, measured (their contributions), each one unbreakable item.
 */
GLAY_Result glay__inline_measure(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, GLAY_Intrinsic * out, bool * clamped,
    GLAY_Error * error);

/**
 * The glyph data of a line: for a line's fragment (one glay__inline_layout() made, which has no box), its line as
 * layout-inline laid it out, valid as long as the fragment is, and the paragraph's text its runs' byte offsets are
 * into; NULL for any other fragment. The public accessor for painting is designed with painting (step 5).
 */
const GLAYINLINE_Line * glay__inline_fragment_line(const GLAY_Fragment * fragment, const char ** text, size_t * length);

#endif // GHOTI_IO_GLAY_INLINE_INTERNAL_H
