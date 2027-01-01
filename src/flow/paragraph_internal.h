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
 * The paragraph of an inline formatting context as the files of inline layout share it (design.md §12, the inline part).
 * inline.c reads the values, gathers the boxes and makes the paragraph; inline_room.c lays it into line boxes;
 * inline_lines.c makes the lines' fragments; inline_clamp.c marks lines cut by a line clamp or `text-overflow`;
 * inline_ruby.c, inline_letter.c and inline_atoms.c hold ruby, initial letters and atomic inlines.
 */

#ifndef GHOTI_IO_GLAY_PARAGRAPH_INTERNAL_H
#define GHOTI_IO_GLAY_PARAGRAPH_INTERNAL_H

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/markup/css/css_registry.h>

#include "../core/fragment_internal.h"
#include "exclusion.h"
#include "inline_internal.h"
#include "wrap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** A `br`'s text: U+2029, a forced line break under every white-space-collapse (CSS Text 3, "Forced Line Breaking": the
    BK and NL classes), and, as a segment break a paragraph keeps is, a forced bidi paragraph break (CSS Writing Modes 4,
    2.4: "bidi type B"), which U+2028 (type WS) is not. */
#define FORCED_BREAK "\xE2\x80\xA9"

#define FORCED_BREAK_BYTES 3

/** A reader's verdict: all NULL when layout-inline takes the value; else the feature refused and its step; or, for a
    computed value markup cannot give (its grammar and computation hold no such value), the internal error's message and
    the property it names. */
typedef struct Verdict {
  const char * feature;
  const char * step;
  const char * internal;
  const char * field;
} Verdict;

/** `white-space-collapse` with `text-wrap-mode` (the `white-space` shorthand's longhands that layout-inline takes):
    every collapse value goes with either wrap mode. */
typedef struct WhiteSpace {
  GLAYINLINE_WhiteSpaceCollapse collapse;
  bool no_wrap;
} WhiteSpace;

/** The baseline-shift and alignment-baseline of an inline box (the `vertical-align` shorthand's longhands, CSS Inline
    3, 4), which both apply: one of layout-inline's alignments, and a shift after it, whose length or percentage is
    kept for the caller to resolve. */
typedef struct Shift {
  GLAYINLINE_Alignment align;
  GLAYINLINE_BaselineShift kind;
  const GMARK_CSS_Value * amount; /* for a length or percentage shift */
} Shift;

/** Whether line `l` of `text` has the forced break that ends it: a preserved newline, or a `<br>`. */
bool glay__inline_ends_at_break(const char * text, const GLAYINLINE_Line * l);

/** What a span of a paragraph is (glay__inline_run_view()). */
typedef struct SpanMeta {
  size_t start, end;
  uint8_t kind; /* a GLAY_InlineSpanKind */
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style; /* the style its text is set in, a box's (so it lasts as they do); NULL: none, or a
                                             `display: contents` element's, whose style lasts only as long as the build */
  uint8_t symbol;        /* a GLAY_MarkerSymbol: the span is a symbol marker's */
  bool symbol_outside;   /* and the marker an outside one */
  double symbol_ascent;  /* the ascent of its first face, rounded as the browsers round it, px */
} SpanMeta;

/** A box out of the flow of a paragraph, and the byte of its text it stands before. */
typedef struct LineOof {
  const GLAY_Box * box;
  size_t at;
} LineOof;

/** A stretch of the text of a ruby annotation, for painting it (inline_ruby_text.c). */
typedef struct AnnPiece {
  size_t start, end;    /* its bytes of the annotation's text */
  const GLAY_Box * box; /* the box whose text it is, or the atomic inline's */
  uint8_t kind;         /* a GLAY_InlineSpanKind */
  const GLAY_InlineDecoration * decos; /* what decorates it, innermost first */
  size_t deco_count;
} AnnPiece;

/** The text of a ruby annotation by the boxes it is in, kept for painting: one for each of layout-inline's annotations, with
    those nested in it. In the paragraph's store. */
typedef struct AnnText {
  size_t index;                /* its own in the list it is in: GLAYINLINE_LineAnnotation::annotation_index */
  size_t from;                 /* where its text begins in its level's, which layout-inline sets as one where the level merges */
  const char * bytes;          /* its text */
  size_t length;
  size_t plan, segment, level; /* its level (RubyAnn) */
  const AnnPiece * pieces;     /* in the text's order */
  size_t count;
  const GLAY_Box ** boxes;     /* layout-inline's boxes of it; NULL for one that is no element's */
  size_t box_count;
  struct AnnText * children;
  size_t child_count;
} AnnText;

typedef struct Holder {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  GLAYINLINE_Paragraph * paragraph;
  GLAYINLINE_Layout layout;
  bool laid_out;
  /* Lines shared (inline_share.c). `laid_for`: what `layout` was laid for, where that was nothing but a width and a
     direction, from the top. `lines_of` not NULL: `layout` is a copy of that holder's, which is held and alone frees it. `lent`: not NULL
     once another holder has taken `layout`, which is then kept, on `old_lines`, as long as this holder is. */
  struct {
    bool known, rtl;
    double width;
  } laid_for;
  struct Holder * lines_of;
  struct OldLines * lent, * old_lines;
  size_t shaped_at; /* the entry of the paragraphs kept that is its paragraph's, its index + 1; 0: none */
  char * text;
  size_t text_length;
  GLAYINLINE_TextSpan * spans;
  GLAYINLINE_InlineObject * objects;
  GLAY_TextStore store; /* what the span styles' text properties point to (features, locations, annotations) */
  GLAYINLINE_TextStyle * strut; /* the root inline box's: in the block of `spans`, after them, or the lender's or base's */
  GLAYINLINE_InlineBox * boxes; /* the paragraph's inline boxes (Build::tree), in the options; NULL none */
  size_t box_count;
  const GLAY_Box ** box_of; /* the element's box each of `boxes` is, NULL for one that is no element's; NULL with no `boxes` (glay__inline_box_shift()) */
  /* The decorating boxes of each span (glay__inline_run_decorations()): span i's are decos[deco_start[i]] up to
     decos[deco_start[i + 1]]. NULL: none at all. */
  GLAY_InlineDecoration * decos;
  size_t * deco_start;
  size_t deco_spans; /* how many spans deco_start covers */
  /* For each span, the text run's box it is, NULL where it is no box's text: what a line's text is hit and painted as
     (glay__inline_text_runs()). NULL for a paragraph layout makes for itself (a mark, a letter, an annotation). */
  const GLAY_Box ** span_boxes;
  size_t span_box_count;
  /* For each span, what it is and its box (glay__inline_run_view()), and where it begins and ends in `text`: the bytes of
     the text of a text run are those of the run's box's text. NULL for a paragraph layout makes for itself. */
  struct SpanMeta * meta;
  size_t meta_count;
  bool first_line; /* the paragraph is the block's first line's, set in its ::first-line (Build::first) */
  /* With it: the floats and the absolutely positioned boxes in the text, in its order (glay__inline_line_out_of_flow()). */
  struct LineOof * oofs;
  size_t oof_count;
  /* With it: the ascent and descent of the ::first-line's font, px, 0 where it has no face (glay__inline_first_line_box()). */
  double first_ascent, first_descent;
  bool first_wrapped; /* box 0 is the box round all of the first line that its ::first-line shifts (AnonBox::first_line) */
  /* For each of the paragraph's annotations, the box of the ruby annotation and of its annotation container (NULL where
     it has none, or for an emphasis mark); NULL where it has no annotations (glay__inline_ruby_make()). */
  const GLAY_Box ** ann_box, ** ann_container;
  AnnText * ann_text; /* with them, each one's text; zeroed for an emphasis mark */
  /* A line laid again at its `text-fit` factor (glay__inline_fit_lines()): the paragraph's holder, held, whose text, objects,
     decorations and span data this one's point into; this one owns only its paragraph, layout and spans. NULL: none. */
  struct Holder * base;
  /* Not NULL: `paragraph` is this holder's, shaped from input alike (inline_share.c); it is held, and only it frees the
     paragraph. `spans`, `strut` and `boxes` are its too: they set text as this one's would, so this one keeps none. */
  struct Holder * lender;
  bool again; /* another layout of the paragraph of `base`, whose all but the layout is (inline_break.c) */
  /* For each of the paragraph's annotations (GLAYINLINE_ParagraphOptions::annotations), the index of its ruby
     annotation in Build::ruby, SIZE_MAX for an emphasis mark (glay__inline_ruby_make()); NULL when it has no ruby. */
  size_t * ruby_of;
  size_t ruby_of_count;
  /* The block overflow ellipsis's bytes in `text` (glay__inline_ellipsis_make()); equal: none. */
  size_t mark_start, mark_end;
  /* Each leader()'s string laid out, one copy (glay__inline_leader_object()). */
  struct Leader * leaders;
  size_t leader_count, leader_cap;
} Holder;

/** A leader()'s string (CSS Generated Content 3, leaders) as a paragraph of its own, one line: what each copy draws. */
typedef struct Leader {
  size_t byte; /* its object's U+FFFC in the line's paragraph */
  char * text;
  size_t length;
  GLAYINLINE_Paragraph * paragraph;
  GLAYINLINE_Layout layout;
} Leader;

/** A `text-overflow` mark (CSS Overflow 4) laid out: its text as a paragraph of its own (mark_lay()), one line. Shared by
    the line fragments it marks, one reference each. */
typedef struct OverflowMark {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  char * text;
  size_t length;
  GLAYINLINE_Paragraph * paragraph;
  GLAYINLINE_Layout layout;
  double advance;
} OverflowMark;

/** What a line's fragment carries: its paragraph, held, and which line of it it is; and where `text-overflow` marks it,
    what it does at each edge (low: the smaller coordinate along the line), each edge's mark held, and the clusters it
    hides (owned). */
typedef struct LineRef {
  Holder * h;
  size_t line;
  double x, y; /* an initial letter's: where its paragraph's origin is from its fragment's top left, px */
  double scale; /* what `text-fit` scaled the line's text by; 1: nothing did */
  GLAYINLINE_TextOverflowEdge low, high;
  OverflowMark * low_mark, * high_mark;
  GLAYINLINE_HiddenCluster * hidden;
  size_t hidden_count;
  /* The clusters `position: relative` moves along the line, where the line is marked (owned). */
  GLAYINLINE_ClusterExtent * moved;
  size_t moved_count;
  /* How far `position: relative` moves each run's text (CSS Positioned Layout 3, 3.3), one per run of the line, in the
     line's flow; NULL where none is moved. */
  GLAY_LogicalOffset * run_moved;
  GLAY_LogicalOffset * ann_moved; /* and each ruby annotation's, one per annotation of the line; NULL likewise */
  GLAY_LogicalOffset * ann_run_moved; /* and that of each run of their text (glay__inline_ann_run()), one annotation's after another's */
  struct OverflowJudged * judged; /* a line judged again where it is placed (overflow_judge()); owned */
  bool suppressed; /* the line is visually suppressed (a line clamp's, or after a block ellipsis's) */
  bool phantom;    /* CSS 2 §9.4.2 */
} LineRef;

/** An atomic inline of a line that `text-overflow` judges by where it is seen: its cluster, and where the line put its
    margin box, along it. */
typedef struct OverflowAtom {
  const GLAY_Box * box;
  const GLAY_Fragment * fragment; /* as laid out; kept by the block's atoms while its line is made */
  size_t start;
  double at, advance;
} OverflowAtom;

/** What a line is judged again from: what layout-inline was asked, the marks either edge would take, and the atomic
    inlines whose transforms move them. */
typedef struct OverflowJudged {
  GLAYINLINE_TextOverflowOptions o;
  OverflowMark * low, * high;
  size_t count;
  OverflowAtom atoms[];
} OverflowJudged;

/** A base a spanning annotation is over: where its column begins (in ruby_verdict_at(), its base's index in the plan;
    then a span of the paragraph, or a byte of the text of the annotation it is nested in) and the base's own
    `ruby-align`. */
typedef struct RubyCol {
  size_t at;
  GLAYINLINE_AnnotationAlign align;
} RubyCol;

/** An out-of-flow box in a ruby annotation's text: where it stands in that text, as glayinline_layout_annotation_anchor()
    is asked. */
typedef struct AnnOof {
  const GLAY_Box * box;
  size_t at;     /* byte offset in the annotation's text */
  size_t in;     /* 1 + the index of the innermost box of the annotation's that holds it; 0: none */
  size_t before; /* how many of the annotation's boxes begin before it */
} AnnOof;

/** One ruby annotation of a paragraph, as layout-inline takes it (glay__inline_ruby_make()), with the boxes whose fragments it gives
    (glay__inline_ruby_on_line()). */
typedef struct RubyAnn {
  const GLAY_Box * box;       /* the annotation box; NULL: an anonymous annotation, which has no fragment */
  const GLAY_Box * container; /* its annotation container box; NULL: an anonymous one */
  const GMARK_CSS_Computed_Style * style; /* its text's */
  size_t base_first, base_last; /* its bases, in its plan */
  size_t span_first, span_end;  /* the spans of those bases, [first, end) (collect()) */
  char * text;                  /* its text, white space processed; owned */
  size_t length;
  GLAYINLINE_AnnotationPosition position;
  GLAYINLINE_AnnotationAlign align;
  GLAYINLINE_AnnotationAlign base_align; /* its bases' own ruby-align, where `base_align_set` (it is not `align`) */
  bool base_align_set;
  bool merge, merge_auto;       /* its level's ruby-merge: merge, auto */
  RubyCol * cols;               /* over more than one base: each base's column; owned */
  size_t col_count;
  size_t plan;                  /* which ruby of the paragraph it is in: the index of its first annotation (glay__inline_ruby_collect()) */
  size_t segment, level;        /* in its plan */
  size_t base_elem, base_anon;  /* its base's box (glay__inline_ruby_collect()): Elem, or anonymous box; SIZE_MAX none */
  const GMARK_CSS_Computed_Style * parent_style; /* its annotation container's (an anonymous one's: the ruby's) */
  GLAYINLINE_RubyOverhang overhang;
  bool hidden;                  /* `visibility: collapse` (CSS Ruby 1, 2.4), or its text is its base's (ruby_same_text()) */
  bool own_text;                /* its text is not its base's, whatever layout-inline finds (ruby_same_text()) */
  bool white_space;             /* inter-annotation white space (GLAY_RubyAnnotation::white_space) */
  bool emphasis;                /* emphasis marks over some of its text (its spans' styles'), its last children in
                                   layout-inline */
  /* The annotations of the rubies nested in it (CSS Ruby 1, 2.2), layout-inline's children of it, in order of their
     base ranges; owned. */
  struct RubyAnn * children;
  size_t child_count;
  size_t start, end;            /* a nested one's: its bases' bytes in its parent's text */
  size_t in_box;                /* a nested one's: 1 + the index of the box of its parent's its first base's text is in */
  size_t on_box;                 /* a nested one's: its base_box, 1 + the index of its base's box; 0: none */
  /* Its content as layout-inline's annotation holds it (ann_content()): the spans of its text, and the boxes over it,
     each after the box it is in; owned. */
  struct AnnSpan * spans;
  size_t span_count;
  struct AnnBox * boxes;
  size_t box_count;
  AnnOof * oofs; /* the out-of-flow boxes in its text; owned */
  size_t oof_count;
} RubyAnn;

/** A box over an annotation's text (GLAYINLINE_Annotation::boxes): the annotation box itself, an inline box in it, a
    nested ruby's ruby container, base container or base box, or an anonymous box round text whose white space is other
    than the box it is in says (a `display: contents` element's, which generates no box: CSS Text 3, 4.1.1 and 5.1 read
    white space per box, and layout-inline per box too). */
typedef enum AnnBoxKind {
  ANN_BOX_OWN,    /* the annotation box */
  ANN_BOX_INLINE, /* an inline box in it */
  ANN_BOX_RUBY,   /* a nested ruby's ruby container */
  ANN_BOX_BC,     /* its base container: no margin, border or padding (CSS Ruby 1, "Styling Ruby Boxes") */
  ANN_BOX_BASE,   /* a base of it */
  ANN_BOX_ANON    /* anonymous: no edges, no strut, no fragment. Round text whose white space is other than its box's, or
                     a nested ruby's anonymous ruby container, base container or base */
} AnnBoxKind;

typedef struct AnnBox {
  const GLAY_Box * box; /* NULL: ANN_BOX_ANON */
  const GMARK_CSS_Computed_Style * style;
  AnnBoxKind kind;
  size_t parent;        /* 1 + the index of the box it is in; 0: none */
  size_t start, end;    /* its bytes of the text */
  WhiteSpace ws;
} AnnBox;

/** A span of an annotation's text (GLAYINLINE_Annotation::spans): text in its style, a forced line break's segment break,
    or an atomic inline's U+FFFC in the style of the box it is in. */
typedef struct AnnSpan {
  size_t start, end;
  const GMARK_CSS_Computed_Style * style;
  size_t box;            /* 1 + the index of the innermost box it is in; 0: none */
  const GLAY_Box * of;   /* the box whose text it is, or the atomic inline's; NULL: an empty base's */
  const GLAY_Box * atom; /* an atomic inline's box; NULL: text */
  size_t atom_index;     /* that atomic inline's among Build::atoms (glay__inline_ruby_collect()); SIZE_MAX not found */
  bool own_shift;        /* its object is set off the baseline of the box it is in (glay__inline_atom_object()) */
  bool empty;            /* the U+FFFC of an empty base of a nested ruby: an object of no advance (empty_bases()) */
  const GLAYINLINE_InlineObject * object; /* its object as layout-inline was given it (ruby_desc()); NULL none */
} AnnSpan;

/** An inline box of the paragraph: an element's inline box, or an inline ::before or ::after. */
typedef struct Elem {
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style;
  size_t parent; /* SIZE_MAX: the root inline box */
  size_t first, last; /* its spans */
  bool empty;         /* empty and one of layout-inline's boxes, with no span: it stands at byte `at` of the text */
  size_t at;
  bool holds;         /* an absolutely or fixed positioned box is directly in it */
  bool tail;          /* a pseudo-element's inline box: its text follows its children (its ::marker) */
  bool cloned;        /* box-decoration-break: clone */
  bool start_on, end_on; /* its start and end edges are drawn (not the inner side of a split under slice) */
  double ms, me;      /* inline-start and inline-end margins, px */
  double bps, bpe;    /* border and padding at the inline start and end, px */
  double block_before, block_after; /* border and padding at the block start and end, px */
  Shift shift;
  const GLAY_FontEntry * font;
  double size;
  double line_height; /* used, px */
  size_t rf, rl;      /* on the line being made: its logically first and last runs, SIZE_MAX none */
  bool on_line;       /* on the line being made: it, or a box in it, has a piece there (GLAYINLINE_Line::boxes) */
  bool initial;       /* a ::first-letter with `initial-letter`: its text is laid out on its own (Letter) */
  bool stretch;       /* `inline-sizing: stretch`: its margin box fills its line box in the block axis */
  double mbs, mbe;    /* with `stretch`, its block-start and block-end margins, px */
  size_t tree;        /* 1 + its index among the paragraph's inline boxes (boxes_make()); 0 none */
  /* 1 + the index of its piece after the block overflow ellipsis, where the ellipsis is inserted inside it and splits
     it in two (boxes_make()): `tree` is then the piece before it. 0 none. */
  size_t tree2;
  size_t in;          /* the innermost `display: contents` element it is in, inside its parent (Contents); SIZE_MAX none */
  /* This box of the element is its first one, and its last: not a part of it split around a block (or a `::first-line`
     twin's rest), which has no start, or no end, of the element's (`wrap-before`, `wrap-after`, `white-space-trim`). */
  bool first_piece, last_piece;
  /* 1 + the index of the last box up to this one, itself among them, with an edge that makes a line where nothing else is, and
     of the last empty one of layout-inline's (glay__inline_note_boxes()), so that finding the one before a place takes no walk
     over the paragraph's boxes. 0 none. */
  size_t edged, bare;
} Elem;

typedef struct SpanInfo {
  size_t start, end; /* bytes */
  size_t owner;      /* the innermost inline box, SIZE_MAX the root */
  const GMARK_CSS_Computed_Style * style;
  size_t atom;       /* the atomic inline it holds, SIZE_MAX none */
  const GLAY_Box * marker; /* the outside ::marker whose line box contribution it is, NULL none */
  bool own_shift;    /* an object set off the baseline of the box it is in (object_extent()) */
  const GLAY_Box * box; /* where its decorations are found from: its text run's box, or its own inline box; NULL none */
  bool own;          /* `box` is its own inline box (its decoration counts), not a text run's (whose parent's does) */
  bool initial;      /* the object an initial letter is in its line */
  bool brk;          /* a forced line break's segment break (glay__inline_break()) */
  bool ruby_empty;   /* an anonymous empty ruby base (CSS Ruby 1, 2.3.2): an object of no advance */
  bool leader;       /* a leader() (CSS Generated Content 3): an object, its string the box's text */
  bool mark;         /* the block overflow ellipsis's text (Mark) */
  GLAYINLINE_WhiteSpaceCollapse ws; /* the white-space-collapse its characters are laid out under (glay__inline_paragraph_make()) */
  size_t in;         /* the innermost `display: contents` element it is in, inside its owner (Contents); SIZE_MAX none */
} SpanInfo;

/** A `display: contents` element (or pseudo-element) among a paragraph's inline content (CSS Display 3, 2.5: it generates
    no box, its children and pseudo-elements standing in its place). What is in it inherits from it, its text included
    (CSS Cascade 4, 3: a text node's style is its parent element's), so its text is set in its style already
    (glay__inline_add_span()). But white space is treated as the inline box that holds it says (CSS Text 3, 4.1.1 and 5.1: and a line
    may break between two characters only as their nearest common ancestor's text-wrap-mode allows), and layout-inline
    reads that pair per box, so an element whose pair is other than what it is in is a box of layout-inline's of its
    own (`own`, boxes_make()) over its content, generating nothing: no edges, no strut, no shift, no control, the
    metrics of the box it is in. Elements and spans in it say which is innermost (Elem::in, SpanInfo::in), inside the
    box they are in. */
typedef struct Contents {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  size_t owner;      /* the Elem it is in, SIZE_MAX the root inline box */
  size_t parent;     /* the Contents it is in inside `owner`, SIZE_MAX none */
  size_t first, end; /* its spans */
  size_t efirst;     /* the first Elem made inside it (the count of Elems when it began) */
  bool known;        /* its white space was read (`ws`); false: it is the box it is in's */
  WhiteSpace ws;
  bool own;          /* a box of its own in layout-inline's tree (boxes_make()) */
  GMARK_CSS_Computed_Style * style; /* its computed style, retained (contents_free()); NULL none */
  size_t tree, tree2; /* as an Elem's */
  size_t parent_box;  /* the parent of its last piece made (boxes_make()) */
} Contents;

/** An initial letter (CSS Inline 3, 7): a ::first-letter with `initial-letter`, laid out as its own one-line paragraph at
    the size layout-inline gives, an object of its margin box's advance and no height in the first line, and kept clear
    of by the lines its margin box reaches. Or an atomic initial letter (Initial Letter Layout), an atomic inline laid
    out by its block container, placed so. Lengths px; block positions below the top of the first line box. */
typedef struct Letter {
  bool on;
  bool atomic;           /* an atomic initial letter: its span is `span`, its box laid out as an atomic inline's */
  size_t elem;           /* an inline initial letter's Elem */
  size_t span;           /* an atomic initial letter's span */
  struct Holder * h;     /* its paragraph, laid out */
  struct Para * para;    /* an inline initial letter's paragraph, its boxes' (glay__inline_paragraph_make()); its holder is `h` */
  double size;           /* the font size it is set at */
  double ascent, descent; /* its content area about its baseline, its font's */
  double baseline;
  double top, bottom;    /* its margin box */
  double lowered;        /* how much of the places here is glay__inline_letter_lowered()'s */
  double text_width;     /* its glyphs' advance */
  /* An inline initial letter's border box (glay__inline_initial_make()): its inline and block sizes, and its top below the top of the
     first line box. */
  double box_width, box_height, box_top;
  double advance;        /* its margin box's inline size, its object's advance */
  GLAYINLINE_InitialLetterWrapOptions wrap;
  /* Its `shape-outside` where its `initial-letter-wrap` reads one (letter_shape()): a space that holds its margin box as one
     exclusion with the shape, the line's start edge being the position 0 and `top` and `bottom` as here, on the line's right
     where `shape_right`. NULL: its glyph outline or its margin box. `shape_steps`: the most work one search takes. */
  GLAY_ExclusionSpace * shape;
  bool shape_right;
  uint64_t shape_steps;
  double justify;        /* under `wrap: grid`, where `justify-self` puts the letter in its room: 0 start, 1 end */
  /* The letter's fragment last placed (glay__inline_letter_on_line()): where in its line, where the letter's line begins along it,
     and its width. */
  GLAY_LogicalOffset placed;
  double placed_dx, placed_width;
  /* An inline initial letter's atomic inlines, `atom_count` of its block container's from `atom_first` (glay__inline_collect_run()),
     which its own paragraph lays out. */
  size_t atom_first, atom_count;
  /* A multi-line initial letter (CSS Inline 3, Multi-line Initial Letters; letter_lines()): `lines` of them, 1 for a
     letter on one line. The lines before the last are `wrap_para`'s, each on a line box of its own, the next line box
     `step` px below the one before; the last is `h`'s one line, on the first line of the normal text, which everything
     above describes. `start_on`: its inline-start edges are drawn on that line (the first, or under
     `box-decoration-break: clone`). `auto_inline`: its preferred inline size is automatic, so each line's box fits its
     own content. `line_left` and `line_room`: the line box each line is broken in, as if it were the first, px. `need`:
     the most room a line before the last needs, as line_need() counts it (measured). */
  size_t lines;
  struct Para * wrap_para;
  double step;
  /* A raised letter's size past its sink, in whole lines' height (px); 0 for a letter no taller than it sinks. */
  double raised;
  bool start_on, auto_inline;
  double line_left, line_room;
  double need;
  double start_edges; /* its inline-start margin, border and padding where they are on its last line, else 0 */
  double bearing_low, bearing_high; /* what its glyphs' advances take beside their outlines on that line, at each end of it
                         (letter_bearings()): not in its box; 0 where its inline size is its own */
  bool start_far;     /* that line starts at the far end of the axis layout-inline's positions grow along */
  size_t last_line;   /* the line of `h`'s layout that is its line on the first line of the normal text (0 but where
                         that line is empty, letter_lines()) */
  /* The line boxes of its lines before the last (glay__inline_letter_only_make()): the block container's paragraph laid out from its
     start to the letter's end (`only[0]`, the first's) and from the letter's start (`only[1]`, the others'; the same
     holder where nothing is before the letter), one line each; the paragraph's lines then begin at the letter (`from`). */
  struct Holder * only[2];
  size_t from;
  /* A block overflow ellipsis on one of those line boxes (glay__inline_letter_mark()): 1 + that line (0: none). Of the letter the
     line box is laid out for: `mark_para`, the block container's paragraph made again with the mark in, its holder laid
     out to that one line (owned). Of that paragraph's own letter: `mark_cut`, the letter's line there as the mark left
     it where it displaced the end of it (one line of `wrap_para`'s, held; NULL: the whole line stays), and
     `mark_drops`, where it displaced the whole of it, so that no fragment of the letter is on that line. */
  size_t mark_on;
  struct Para * mark_para;
  struct Holder * mark_cut;
  bool mark_drops;
} Letter;

/** How far a letter on the first line moves every line down (px, never negative): as far as its margin box reaches over that
    line's top, and no less than the lines it is raised by, so that lines a line height apart stay where they would be. */
static inline double glay__inline_letter_over(const Letter * L) {
  const double over = L->top < 0 ? -L->top : 0;
  return over > L->raised ? over : L->raised;
}

/** CSS Overflow 4's block overflow ellipsis laid out as content (glay__inline_ellipsis_make()): its text put into the paragraph at byte
    `at` of the text without it, an inline box of its own whose parent is the root inline box, in the style `style` (the
    ordinary root inline box's, never the ::first-line's). `text` NULL: no mark, only `stable`. `stable`: the paragraph is
    broken as `text-wrap-style: stable`, as the lines a block overflow ellipsis goes on are. */
typedef struct Mark {
  const char * text;
  size_t length;
  size_t at;
  const GMARK_CSS_Computed_Style * style;
  bool stable;
  size_t clamp_end;  /* with no text: the end of the last line a clamp keeps, which `balance` rebalances up to; or 0 */
  size_t line_start; /* the first byte of the line it goes on, in the text without it */
  bool in_first;     /* that line is the first line's paragraph's (Para), not the ordinary one's */
  /* The bytes right after it that end its line as they would have without it: collapsible white space that ended the
     content kept on the line, which phase 2 removes there (mark_at()), and a forced break that ended the line. Its
     inline box takes them in, and the line ends after it. */
  size_t spaces;
  /* The line box of a multi-line initial letter's line before its last that it goes on (glay__inline_letter_mark()): the letter's
     object is that line's margin box, `letter_advance` px, not the last line's exclusion. */
  bool letter_line;
  double letter_advance;
} Mark;

/** An absolutely or fixed positioned box among a paragraph's inline boxes: it is no part of the paragraph (absolute.c),
    which is only asked where it would have stood (CSS Positioned Layout 3, 3.1). */
typedef struct OofAnchor {
  const GLAY_Box * box;
  size_t at;              /* byte offset in the paragraph's text */
  size_t owner;           /* the innermost inline box, SIZE_MAX the root */
  bool letter;            /* it is in an inline initial letter, whose own paragraph says where it would have stood */
  size_t elems;           /* how many of the paragraph's inline boxes (Build::elems) begin before it */
} OofAnchor;

/* What Build::letter_size is, in px, for a letter whose used size is 0: far below the 1/64px lengths are in, and set as 0. */
#define GLAY_LETTER_NO_SIZE 1e-9

/** The size text and boxes are set at in an initial letter's own paragraph whose Build::letter_size is `letter_size`. */
static inline double glay__letter_set_size(double letter_size) {
  return letter_size > GLAY_LETTER_NO_SIZE ? letter_size : 0;
}

typedef struct Build {
  GLAY_InlineEnv * env;
  const GLAY_Allocator * a;
  const GMARK_CSS_Flow * flow;
  GLAY_Unit content_inline;
  bool * clamped;
  /* While an inter-character annotation's content is made, whose writing mode is vertical-rl (CSS Ruby 1, 4.1), `flow`
     is that column's and `block_flow` the block container's, which its atomic inlines' margins are in; NULL otherwise. */
  const GMARK_CSS_Flow * block_flow;
  GMARK_CSS_Flow column;
  /* An inline initial letter's own paragraph (glay__inline_initial_make()) when above zero: the font size every box and run in it is
     set at, the letter's used one (CSS Inline 3, 7.2); its first Elem is the letter, whose edges are its fragment's. */
  double letter_size;
  const GLAYINLINE_TextStyle * tabs; /* that letter's block container's strut (ParaLetter::tabs); NULL in any other */
  /* In that paragraph made to be broken into the letter's lines (letter_lines()): the letter's own inline-axis margin,
     border and padding are its first box's, as any inline box's are. */
  bool letter_edges;
  /* In a block container's paragraph: how long the lines of its initial letter may be, px (INFINITY: no limit), and what
     a text-indent percentage resolves against (NULL: 0). */
  double letter_room;
  const GLAY_Unit * indent_basis;
  double frag_dx, frag_dy; /* where its line's origin is in the letter's fragment, px (glay__inline_letter_on_line()) */
  /* What an inline initial letter's percentage width and height resolve against, its containing block's inline and
     block sizes (glay__inline_initial_make()): indefinite while the block is measured (CSS Sizing 3, 5.2.1, the cyclic case). */
  GLAY_Size letter_basis[2];
  char * text;
  size_t length, cap;
  SpanInfo * info;
  size_t count, scap;
  Elem * elems;
  size_t ecount, ecap;
  double root_size; /* the block container's font size, px */
  OofAnchor * oofs; /* in the order of the text */
  size_t oof_count, oof_cap;
  const GMARK_CSS_Computed_Style * root_style;
  const GLAY_InlineAtom * atoms;
  size_t atom_count, atom_next;
  /* The atomic inlines in the annotations of the rubies being collected (glay__inline_ruby_collect()), and their twins restyled for the
     first line: among the block container's in tree order, but laid out in their annotations, not met by glay__inline_collect_run(),
     which passes over them (glay__inline_atom_pass()). */
  const GLAY_Box ** ann_atoms;
  size_t ann_atom_count, ann_atom_cap;
  int pass; /* 0: laid out; 1, 2: measured, each atomic inline its min-content or max-content contribution long */
  Letter letter;
  const struct FirstLine * first; /* the first formatted line's ::first-line, when this is its paragraph; NULL otherwise */
  const GLAY_Box * root_box;      /* the block container */
  RubyAnn * ruby;                 /* the ruby annotations, in the order their rubies are met */
  size_t ruby_count, ruby_cap;
  /* In an inter-character annotation's column: what a percentage margin or padding of a box in it resolves against, its
     content box's height (0: not yet known, the cyclic case), and the annotation's own style, whose own edges are of
     the block container's width. */
  GLAY_Unit column_basis;
  const GMARK_CSS_Computed_Style * column_own;
  /* The anonymous ruby boxes given layout-inline's tree (glay__inline_ruby_collect()), in document order, a parent before its
     children. */
  struct AnonBox * anon;
  size_t anon_count, anon_cap;
  size_t anon_open;               /* the last put that may still be being filled, and 1; 0 none */
  size_t * tree_elem;             /* each of layout-inline's inline boxes' Elem (boxes_make()); NULL none */
  const GMARK_CSS_Computed_Style ** tree_style; /* each of those boxes' style (boxes_make()) */
  size_t tree_count;
  /* What glay__inline_boxes_on_line() keeps from line to line, all 0 between two: LineView::piece_first, and after it
     room for the Elems on the line. */
  size_t * line_room;
  const Mark * mark;              /* the block overflow ellipsis to put in the text; NULL none */
  size_t mark_span;               /* its span once it is put there; SIZE_MAX not yet */
  size_t mark_split;              /* the first half of the span it split, SIZE_MAX none (mark_finish()) */
  size_t mark_box;                /* its inline box's index among layout-inline's (boxes_make()) */
  size_t mark_end;                /* where that box ends: past the white space and forced break it took in (boxes_make()) */
  size_t space_split;             /* the first half of the span split where Mark::spaces end, SIZE_MAX none */
  Contents * contents;            /* the `display: contents` elements, in the order they begin */
  size_t ccount, ccap;
  size_t * open;                  /* those whose content is being collected, innermost last */
  size_t ocount, ocap;
  size_t * tree_contents;         /* each of layout-inline's inline boxes' Contents, SIZE_MAX none (boxes_make()) */
  /* The paragraph is bidirectional (boxes_make()): a right-to-left direction on its block container or an inline box in
     it, or a character the bidirectional algorithm reorders by in its text (bidi_text()). */
  bool bidi;
} Build;

/** An anonymous ruby box (CSS Ruby 1, 2.2): a ruby container, base container or base that the box tree has no box for.
    layout-inline places an annotation against its base's
    box and gives the annotations of one level over the bases of one box one track (GLAYINLINE_Annotation::base_box), so
    each base, each segment's base container and each ruby container is a box there: an anonymous one has no edges, no
    strut and no vertical-align of its own, in its parent's style (anonymous boxes inherit, CSS 2 §9.2.1.1), and no
    fragment. It holds spans [sf, se); its parent is Elem `parent_elem` (SIZE_MAX: the root inline box), inside that
    Elem's Contents `in` (SIZE_MAX none), or the anonymous box `parent_anon` where that is not SIZE_MAX. */
typedef struct AnonBox {
  size_t parent_elem, parent_anon, in;
  size_t sf, se;
  bool closed; /* all it holds is in it: it has its end, which is its start where it holds no span */
  const GMARK_CSS_Computed_Style * style;
  size_t tree, tree2; /* as Elem's */
  size_t parent_box;  /* the parent of its last piece made (boxes_make()) */
  size_t open_before; /* the one put before it that may still be being filled, and 1 (Build::anon_open) */
  size_t elems;       /* how many Elems began before it */
  /* The furthest end of those up to it and the least start of those from it on (boxes_make()): the ones round a span
     are found without a look at every one. */
  size_t furthest, least;
  unsigned trim;      /* not a ruby box but one round an atomic inline with `white-space-trim` (atom_wrap()): its bits */
  bool first_line;    /* not a ruby box but the `::first-line` round all of a first line, for its shift (collect()) */
} AnonBox;

/** Where the runs of a line are, by span: what the edges at a run's two ends are made of. */
typedef struct LineView {
  const GLAYINLINE_Line * line;
  const SpanInfo * info;
  const GLAYINLINE_TextSpan * spans; /* the spans the line was laid out from (an object's own shift) */
  const char * text;                 /* the text they were laid out from */
  bool phantom; /* CSS 2 §9.4.2: the line is zero height, and so is every inline box on it */
  double resolution; /* the paragraph's grid step, glayinline_paragraph_resolution() */
  double scale;      /* the line's text-fit factor: 1, or the scale its text was laid again at */
  /* How far the line's baseline is above the origin of the root inline box's glyphs (its layout's
     GLAYINLINE_Layout::dominant_baseline_height): 0 under an alphabetic dominant baseline, but in a face that moves that one. */
  double dbh;
  /* The line's box pieces by box, so that finding one box's takes no walk over every piece: `piece_first[box]` is one
     more than the index of layout-inline box `box`'s first piece on the line, 0 none, and `piece_next[k]` the same of
     the next piece of piece k's box, in the line's order. Made by glay__inline_boxes_on_line(); NULL in other views. */
  const size_t * piece_first;
  const size_t * piece_next;
  const struct ColumnCuts * cuts; /* the same function's, for glay__inline_column_cut(); NULL in other views */
  const struct HungRuns * hung;   /* the same function's: the spaces that hang on the line; NULL in other views */
} LineView;

/** The inter-character columns on a line, in order along it: the left edge and the right one of each. */
typedef struct ColumnCuts {
  struct ColumnCut {
    double left, right;
  } * at;
  size_t count;
} ColumnCuts;

/** The runs of a line that are spaces that hang, in order along it: each one's ends, and the furthest end up to it. */
typedef struct HungRuns {
  struct HungRun {
    double lo, hi, furthest;
  } * at;
  size_t count;
} HungRuns;

/** An inline box's inline-axis margins, border and padding, and its block-axis border and padding, in its own writing mode
    and direction (CSS 2 §8.6), px; percentages of the block container's content box's inline size, as glay__inline_enter() reads
    them. */
typedef struct AnnEdges {
  double ms, me;   /* inline-start and inline-end margins */
  double bps, bpe; /* border and padding at the inline start and end */
  double before, after; /* border and padding at the block start and end */
  double mbs, mbe;      /* block-start and block-end margins */
} AnnEdges;

/** The ::first-line on an inline formatting context's first line: of those box generation kept of the boxes whose first
    formatted line it is (CSS Pseudo 4, 2.3), up the chain glay__inline_first_line_child() walks down, the innermost, `of`
    (both pinned browsers: the others do nothing). It is inside the innermost block, `inner` (the formatting context's box
    or the block it is anonymous in). `decorates`: whether it does. */
typedef struct FirstLine {
  const GMARK_CSS_Computed_Style * style; /* NULL: none */
  const GLAY_Box * inner, * of;
  bool decorates;
} FirstLine;

/** A paragraph made from a block container's inline formatting context: what was collected from its boxes, and the
    layout-inline paragraph made from that. */
typedef struct Para {
  Build b;
  Holder * h;
  GLAYINLINE_ParagraphOptions po;
  WhiteSpace ws;
  /* CSS Text 5 `text-fit` (glay__inline_fit_lines()): each line's factor and, where it is not 1, the line laid again at it (one line,
     its holder's). NULL: no line is scaled. */
  double * factor;
  Holder ** fit;
  size_t fit_count;
  /* For each line what is before it, where lines scaled are on a line grid (glay__inline_fit_snap()). NULL: as they were laid. */
  GLAY_Unit * gaps;
  /* The flow it was laid out in (glay__inline_lay_paragraphs()): from `start_byte` to `end_byte` (0: its end), its first line the
     block's line `line_base`, from `top`; `after_break`: the line before that one ended at a forced break. */
  size_t start_byte, end_byte, line_base;
  bool after_break;
  double top;
  /* Of the lines the calls it continues placed, how many ended at hyphenation points, one after another, up to its first
     (GLAYINLINE_FlowOptions::hyphenated_lines_before: where `hyphenate-limit-lines` counts from). */
  size_t hyph_before;
  /* CSS Overflow 4 `block-ellipsis` (glay__inline_ellipsis_make()): its lines from `tail_after` on are what the block overflow
     ellipsis displaced and the rest, after the ellipsis's line, all visually suppressed. SIZE_MAX: none. And the line
     the ellipsis is on (SIZE_MAX: none), with its block size as it was laid without it (Emit::top_pre). */
  size_t tail_after;
  size_t ellipsis_line;
  double ellipsis_pre;
} Para;

/** What glay__inline_paragraph_make() is told of initial letters: for a block container's paragraph, how long its letter's lines may be
    (`room`, px; INFINITY: no limit); for an initial letter's own (`size` above zero), the size its content is set at, and
    whether the letter's own inline-axis edges take room on its lines (`edges`: it is made to be broken into them). */
typedef struct ParaLetter {
  double size;
  bool edges;
  double room;
  const GMARK_CSS_Computed_Style * block; /* with `edges`: the block container's style, whose alignment its lines take */
  const GLAYINLINE_TextStyle * tabs; /* with `size`: the block container's strut, whose spaces the stops of its tabs are counted in */
  bool every_break; /* the paragraph is laid in no room, to be broken at every opportunity */
} ParaLetter;

/** A paragraph's float once it has a place: its margin box in the block formatting context, and the floats before it. */
typedef struct LineFloat {
  GLAY_LogicalRect box;
  GLAY_ExclusionSpace * before; /* a reference */
} LineFloat;

/** A forced break with `clear`: its bytes, and the sides it clears (GLAY_EXCLUSION_SIDE_*). */
typedef struct BreakClear {
  size_t start, end;
  unsigned sides;
} BreakClear;

/** The floats round a paragraph and in it, while its lines are laid (inline_float.c). Positions in px are the flow's, whose
    top is `lift` below the content box's: what `text-box-trim` takes off the first line. */
/** How a line ended: the byte it ended at (SIZE_MAX: none has yet), its bottom, and where the next one starts. */
typedef struct LineEnd {
  size_t at;
  double bottom, next;
  unsigned sides;                  /* what a break that ended it clears */
  bool clearing;                   /* whether one did */
  size_t under;                    /* the first float that it sent below it, SIZE_MAX for none */
  size_t placed;  /* how many floats had been placed when it ended */
} LineEnd;

typedef struct LineFloats {
  GLAY_InlineFloats * io;
  const GLAY_Allocator * a;
  const GMARK_CSS_Flow * flow;
  GLAY_ExclusionSpace * space;     /* those before it, and its own that have a place; a reference */
  GLAYINLINE_FlowAnchor * anchors; /* where the text meets its own */
  LineFloat * places;
  size_t placed;                   /* how many of its own have a place, here or in a fragment before: the first ones */
  size_t met;                      /* how many the lines so far have met, with or without a place */
  size_t lead;                     /* those of them that the first line met with nothing before them, or that are above it */
  /* The next one, which has none here, is put off to the next fragmentainer, as all after it are then (CSS 2 §9.5.1, rule 5).
     Of these, those up to `asked` were looked at for a break that clears them, and are at `put_sides`. */
  bool put_off;
  size_t asked;
  unsigned put_sides;
  bool shut;                       /* so is every one here: one before the paragraph is */
  size_t gone[2];                  /* how many of its own on each side have a place and go on in the next fragmentainer */
  /* The byte from which on no line may be in this fragment, since it clears one put off (SIZE_MAX: none), and what it clears. */
  size_t barred;
  unsigned owed;
  unsigned clear;                  /* what the lines clear before the first of them: owed by the fragment before */
  GLAY_Unit cleared;               /* how far down the content box that is */
  size_t first;                    /* how many are in fragments before this one */
  size_t above;                    /* how many are above the lines, before a multi-line initial letter or from before the break the lines go on
                                      after, and those in fragments before: layout-inline is not told of them */
  BreakClear * clears;             /* in the order of the text */
  size_t clear_count;
  double lift;
  bool far;                        /* glay__inline_far_start() */
  /* The last line that ended: the byte it ended at (SIZE_MAX: none yet), its bottom, and where the next one starts. */
  size_t ended;
  double bottom, next;
  unsigned sides;                  /* what a break that ended it clears */
  bool clearing;                   /* whether one did */
  /* The first of its own that that line sent below it, and the first that the line in progress has: SIZE_MAX for none. */
  size_t under, under_now;
  size_t ended_placed;             /* and how many floats were placed by then */
  LineEnd before;                  /* how the line before the last one ended */
  bool * clamped;
  GLAY_Error * error;
  GLAY_Result failed;              /* why glay__inline_floats_event() stopped the layout */
  /* The block container's text does not wrap: its lines are not moved down where they do not fit beside a float. CSS 2 §9.5
     shifts a line box "too small to contain any content"; csswg-drafts issue 3038 (open) would except these, whose start is no
     place to break, as both pinned browsers do. */
  bool stays;
  /* The byte a line starts at that is not moved down either: the block overflow ellipsis's (glay__inline_ellipsis_make());
     SIZE_MAX: none. And the byte the lines start at. */
  size_t hold, start;
  /* The paragraph's initial letter (NULL: none), which floats and lines keep clear of below its first line. `letter_rtl`: it starts its
     line at the far side. Of that line: whether it has ended, its top, and how far the floats beside it moved its start. */
  const Letter * letter;
  bool letter_rtl, letter_ended;
  double letter_top, letter_at, letter_indent, text_indent;
  GLAY_WrapRoom wrapped;           /* what glay__inline_floats_pieces() found last */
  struct InlinePart * parts;       /* the inline boxes with exclusions of their own (inline_float.c) */
  GLAY_WrapPart * part;            /* and where on the line asked about each is */
  size_t part_count;
} LineFloats;

/** Where the lines of a paragraph stop short of its text (inline_break.c), counted as they are laid. */
typedef struct LineStop {
  size_t exact;     /* after this many lines; 0: once enough is known to choose, as the rest says */
  double limit;     /* px in the flow: a line that ends lower does not fit */
  size_t least;     /* lay at least that many */
  size_t widows;    /* of the lines after the last that fits, how many are asked about */
  size_t more;      /* that many of them, whatever is asked */
  double full;      /* a whole fragmentainer, px */
  size_t length;    /* of the text */
  size_t base;      /* lines of the flow before this one (the ::first-line's) */
  size_t fits;      /* how many so far fit, and where the last of them ends */
  double fits_end;
  size_t start;     /* where this flow starts, */
  size_t began;     /* and the line in progress */
  bool stopped;
} LineStop;

/** The line boxes a paragraph is laid into: the content box's inline size, less what floats take of it, or an initial
    letter's exclusion beside the lines its margin box reaches after the first (the first holds the letter itself). Block positions are layout-inline's,
    the first line box's top being `first_top`. */
typedef struct Room {
  double width;
  const Letter * letter; /* NULL: none */
  double text_indent;    /* the first line's, with a letter */
  double letter_indent;  /* how far that and the line's alignment move the letter in from the line's start */
  LineFloats * floats;   /* NULL: none, nor any break that clears */
  double first_top;
  bool started; /* the first line box has been asked for, and `first_top` is its top as layout-inline holds it */
  bool rtl;
  size_t from; /* where the paragraphs' lines begin: a multi-line initial letter's start (Letter::from), where the fragment before
                  this one ended, else 0 */
  size_t lines_before, hyphens_before; /* of the lines in fragments before: how many, and how many of the last end at hyphenation points */
  bool after_break;                    /* the last of them ended at a forced break */
  LineStop * stop;                     /* NULL: the lines go on to the text's end */
  GLAYINLINE_FragmentBreak fragment;   /* with LineStop::exact: the break after them */
  double fit;                          /* the factor `text-fit: consistent` has for all lines, once it is found; -1: the block's lines are not scaled; else 0 */
  const size_t * ends;                 /* where the lines end, chosen before (GLAYINLINE_FlowOptions::line_ends); NULL: anywhere */
  size_t end_count;
  /* What lines give up at their line-right side to have their alignment character on their column's axis
     (glay__inline_character_shifts()): the lines at block positions from `top` to `bottom`. In order; freed with
     glay__inline_character_free(). */
  struct LineShift * shifts;
  size_t shift_count;
  bool upward; /* sideways-lr, whose lines read upward: their right is where positions are low */
} Room;

typedef struct LineShift {
  double top, bottom, by;
} LineShift;

/** The lines of a block container's inline formatting context, as layout-inline laid them out: one paragraph, or with a
    ::first-line the first line's (`first`, its one line) and the ordinary one's from where it stopped. */
typedef struct Laid {
  Para * first;       /* NULL: none */
  Para * rest;        /* NULL: none (the first line's paragraph held all the text) */
} Laid;

/** A line clamp counted through an inline formatting context's lines: what is left of the space's `lines` and `skip`
    (GLAY_LineClamp), the opportunities met before the clamp point, whether it was found, and whether a line has been met. Clamp
    opportunities lie "between consecutive line boxes" (CSS Overflow 4, "clamp opportunities"); a phantom line is not
    there (CSS 2 §9.4.2, "as if it did not exist"), so it is never met. */
typedef struct ClampCount {
  uint32_t lines, skip, passed;
  bool found, have_prev;
} ClampCount;

enum { CLAMP_LINE, CLAMP_PASSED, CLAMP_FOUND };

/** What glay__inline_emit_lines() does besides placing the lines: the clamp count and what it measures, and `text-overflow`. */
typedef struct Emit {
  bool clamping;
  ClampCount count;
  GLAY_Unit top_pre;      /* the running block position with each line as laid before a block overflow ellipsis */
  GLAY_Unit prev_end;     /* the block-end edge of the last line met, as placed */
  GLAY_Unit prev_end_pre; /* and before its ellipsis (which may shrink it, and "must not cause a reevaluation") */
  GLAY_Unit reach;        /* at the clamp point: prev_end_pre, and prev_end */
  GLAY_Unit clamp_end;
  /* Whether glay__inline_clamp_plan() found the clamp point among these lines; and, where it did not, the block position at which the
     lines of content a block overflow ellipsis displaced begin, where the content ends (`tail_cut`). */
  bool plan_found, tail_cut;
  GLAY_Unit tail_top;
  /* Whether a line is suppressed, and the byte the first of them starts at. */
  bool cut;
  size_t cut_from;
  /* `text-overflow` of the box whose lines these are (CSS Overflow 4: an anonymous block's is its block container's): the
     mark of each slot (GLAY_OverflowMarkSlot), where that box clips, laid out left to right ([0]) and right to left
     ([1]), the direction of the line it marks (held; NULL: none, or not made, as a line of that direction is not laid
     out); `marked`, whether any slot has one. */
  OverflowMark * marks[GLAY_OVERFLOW_MARK_SLOTS][2];
  bool marked;
  /* Out-of-flow boxes: where they go (NULL: nowhere), which the paragraphs before have placed, and whether the ordinary
     paragraph's lines follow the first line's (which then leaves what is past its own lines to it). */
  GLAY_OofList * oofs;
  bool * oof_claimed;
  bool rest_follows;
  /* What of the text this fragment has: from byte `begins_at` to `goes_on_at` (SIZE_MAX: its end). A box anchored before it or
     after it goes with its line, in another fragment. */
  size_t begins_at, goes_on_at;
  bool own_floats; /* the floats among the out-of-flow boxes are placed by the paragraph (LineFloats) */
} Emit;

/** What the block overflow ellipsis's layout needs of the inline layout: the inputs glay__inline_paragraphs_make() takes again, and
    what glay__inline_lay_paragraphs() gave. */
typedef struct Relay {
  GLAY_InlineEnv * env;
  const GLAY_Box * box;
  const GMARK_CSS_Flow * flow;
  GLAY_Unit content_inline;
  const GLAY_Size * letter_basis;
  const GLAY_InlineAtom * atoms;
  size_t atom_count;
  const GLAY_Allocator * a;
  FirstLine * fl;
  Room * room;
  double top;
  bool begins; /* the first line is among these: no fragment is before them */
  bool relaid; /* the paragraphs were made again (relay()) */
} Relay;

/** Where one of a paragraph's out-of-flow boxes is: on line `line` (the count of lines: below the last), `pos` px from
    the content box's inline start. */
typedef struct OofPlace {
  size_t line; /* SIZE_MAX: not these lines' */
  double pos;
  bool in_annotation;    /* in a ruby annotation's text: `rect` is its static-position rectangle, from its line */
  bool in_letter;        /* in the initial letter on line `line`: glay__inline_oof_in_letter() says where once the letter is placed */
  GLAY_LogicalRect rect;
} OofPlace;

/* ---- inline.c ---- */

static inline GLAY_Result glay__inline_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

const GMARK_CSS_Value * glay__inline_get(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id);

/** The faces `style` is set in, from the cache or the table, their line metrics as the style's `font-size-adjust` has them used.
    `*out` NULL: no face matches. */
GLAY_Result glay__inline_fonts_for(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out,
    GLAY_Error * error);

/** glay__inline_fonts_for() for an initial letter or what is in it: "used font size calculations" set its size (CSS Inline 3,
    Font Sizing of Initial Letters), so `font-size-adjust` does not change it again, and the metrics are of that size. */
GLAY_Result glay__inline_letter_fonts_for(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out,
    GLAY_Error * error);

Verdict glay__inline_ok_verdict(void);

Verdict glay__inline_impossible(const char * message, const char * field);

bool glay__inline_taken(Verdict v);

/** A verdict delivered: ::GLAY_ERR_INTERNAL for an impossible value, else the refusal's answer. */
GLAY_Result glay__inline_deliver(Verdict v, GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error);

/** `font-size`: a length of zero or more. Its computed value is an absolute length (CSS Fonts 4, `font-size`), which
    markup gives in px, and never negative. A size of zero is taken: its text takes no room and draws nothing, while its
    letter-spacing and word-spacing still add and a line-height given as a length still counts (CSS 2 §10.8: its
    content area is zero tall and the whole line-height is leading). */
Verdict glay__inline_read_size(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double * out, bool * clamped);

/** `letter-spacing` and `word-spacing`: `normal` or a length-percentage. CSS Text 4 computes either to "an absolute
    length and/or a percentage", the percentage of the used font size: resolved here against `size`, the box's used
    font size, px (so an inherited percentage is of each box's own size). */
Verdict glay__inline_read_spacing(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id,
    double size, double * out, bool * clamped);

Verdict glay__inline_read_white_space(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, WhiteSpace * out);

Verdict glay__inline_read_shift(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, Shift * out);

bool glay__inline_shift_moves(const Shift * s);

/** `dominant-baseline` (CSS Inline 3, 4.1), its computed keyword as layout-inline's value: which baseline a box's text,
    and the boxes and atomic inlines in it that `vertical-align` does not say otherwise of, are aligned by, and for a
    block container the baseline of its root inline box and of each line (GLAYINLINE_Line::baseline). `auto` is resolved
    by layout-inline from the writing mode and the box's own text-orientation (3.1). Every keyword is laid out; a value
    that is none is markup's fault, refused where the style is checked (read_dominant()). */
GLAYINLINE_DominantBaseline glay__inline_dominant_of(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s);

/** `text-align-all` and `text-align-last` of a block container. */
Verdict glay__inline_read_align(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_Align * align,
    GLAYINLINE_AlignLast * last);

/** `text-indent`: a length-percentage (against the content box's inline size), `hanging`, `each-line`. */
Verdict glay__inline_read_indent(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_Unit * basis,
    double * out, bool * hanging, bool * each_line, bool * clamped);

/** `text-box-trim` (CSS Inline 3, 6.1) of a block container: whether its first line box is trimmed at its start and its
    last at its end. */
void glay__inline_read_trim(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool * start, bool * end);

/** `line-fit-edge` (CSS Inline 3, 4.1): `leading`, or a <text-edge> with both edges. */
Verdict glay__inline_line_fit(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextEdge * over,
    GLAYINLINE_TextEdge * under);

bool glay__inline_style_cloned(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s);

/** Whether a flow's lines are columns (CSS Writing Modes 4, 3.1: the inline axis is vertical). */
bool glay__inline_vertical_flow(const GMARK_CSS_Flow * f);

/** Whether a flow's inline-start side is its right or its bottom side, against the physical axis layout-inline's
    positions grow along (x in a row, y in a column): right to left in a row, bottom to top in a column. */
bool glay__inline_far_start(const GMARK_CSS_Flow * f);

/** glay__inline_far_start() of line `l` of a paragraph made with `po` in flow `f`: a line's inline base direction is the paragraph's
    but under `unicode-bidi: plaintext`, where it is its bidi paragraph's (CSS Text 3, 7.3; GLAYINLINE_Line::rtl), and the
    other direction has its start on the other side. */
bool glay__inline_line_far(const GMARK_CSS_Flow * f, const GLAYINLINE_ParagraphOptions * po, const GLAYINLINE_Line * l);

/** Whether the dominant baseline of vertical text in `f` is central (CSS Inline 3, 3.1: `dominant-baseline: auto` is
    central in vertical-rl and vertical-lr under mixed or upright, and alphabetic under sideways and in the sideways
    modes). */
bool glay__inline_central_flow(const GMARK_CSS_Flow * f);

/** `dominant-baseline: auto` resolved in a flow of writing mode `wm` and text orientation `to` (CSS Inline 3, 4.1:
    central in a vertical writing mode under mixed and upright, alphabetic in a horizontal one and under sideways, which
    the sideways modes are); `middle` is the central baseline under upright. Any other kind is itself. */
GLAYINLINE_DominantBaseline glay__inline_resolved_kind(GLAYINLINE_DominantBaseline kind, const GMARK_CSS_Flow * f);

/** Whether a column's line-over side is its right one: in every vertical writing mode but sideways-lr, whose line-over
    side is its left (CSS Writing Modes 4, 6.4). layout-inline's ascents are toward it: a column's GLAYINLINE_Line::ascent
    is to its right, and an object's or box piece's ascent toward the line's (sideways-lr is laid out as sideways-rl and
    turned half a turn). */
bool glay__inline_over_right(const GMARK_CSS_Flow * f);

/** Whether the line-over side is the block-start side: in a row, and in every column but vertical-lr's (CSS Writing
    Modes 4, 6.4), whose line-over side (the right) faces its block end. */
bool glay__inline_over_at_block_start(const GMARK_CSS_Flow * f);

/** `text-box-trim` on an inline box of style `s` (CSS Inline 3, 6.1): the sides of its content area trimmed to its
    `text-box-edge`, layout-inline's line-over and line-under ones. Block-start is over unless the flow's lines face the
    other way (glay__inline_over_at_block_start()). Under `none`, and on a side not trimmed, the content edges stay the text's. */
void glay__inline_box_trim(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    GLAYINLINE_InlineBox * x);

GLAYINLINE_WritingMode glay__inline_writing_mode(const GMARK_CSS_Flow * f);

/** A block container's or span's `text-orientation` as layout-inline's paragraph value (CSS Writing Modes 4, 5.1). */
GLAYINLINE_TextOrientation glay__inline_text_orientation_of(const GMARK_CSS_Flow * f);

/** A computed `unicode-bidi` as layout-inline's span value (CSS Writing Modes 4, 2.2): an inline box's in layout-inline's
    tree (box_fill(); a ruby box's is glay__inline_ruby_bidi()'s), an initial letter's on its spans, and the block container's. */
GLAYINLINE_UnicodeBidi glay__inline_bidi_kind(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s);

/** A box's `unicode-bidi` in layout-inline's tree: glay__inline_bidi_kind()'s, but for a ruby box (CSS Ruby 1, 3.5), on which isolation
    is forced: `isolate` or `isolate-override` (or `plaintext`, which isolates too), read here so that it is one whatever
    markup gave. In a paragraph that is not bidirectional (`bidi` false: Build::bidi) an isolate orders nothing
    differently (UAX #9: every level stays even and every run left to right) and a ruby box's is `normal`: layout-inline
    lets an annotation overhang text beside its ruby only at the ruby's embedding level, and its overhang is the UA's to
    decide (CSS Ruby 1, 5.1), which is kept where isolation changes no order. */
GLAYINLINE_UnicodeBidi glay__inline_ruby_bidi(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool bidi);

/** The direction a box's embedding, override or isolate opens in: its used direction (`ltr` under upright). */
GLAYINLINE_SpanDirection glay__inline_span_direction(const GMARK_CSS_Computed_Style * s);

void glay__inline_holder_release(void * p);
/** A layout another holder took, kept when the holder that laid it gives it up. */
typedef struct OldLines {
  GLAYINLINE_Layout layout;
  struct OldLines * next;
} OldLines;

/** Give up `h`'s lines, to be laid again or not at all. */
void glay__inline_lines_drop(Holder * h);
/** Give `h` the lines another holder of its paragraph laid from the top for this width and direction; false: there are none. */
bool glay__inline_lines_take(GLAY_InlineEnv * env, Holder * h, double width, bool rtl);
/** `h` has just laid its lines from the top for this width and direction: the next of its paragraph may take them. */
void glay__inline_lines_offer(GLAY_InlineEnv * env, Holder * h, double width, bool rtl);

/* inline_share.c: give `h`, whose text and `spans` spans are made and whose paragraph is not, the paragraph of a kept
   holder that was made from input alike; false when there is none. */
bool glay__inline_shaped_take(GLAY_InlineEnv * env, Holder * h, size_t spans, const GLAYINLINE_ParagraphOptions * po);
/* Keep `h`, whose paragraph has been made with `po`, for the ones after it; false when out of memory. */
bool glay__inline_shaped_keep(GLAY_InlineEnv * env, Holder * h, size_t spans, const GLAYINLINE_ParagraphOptions * po);

/** `p` grown to hold `need` items of `size` (doubling), or `p` unchanged with `*r` set when it cannot be. */
void * glay__inline_grow(const GLAY_Allocator * a, void * p, size_t * cap, size_t need, size_t size, GLAY_Result * r,
    GLAY_Error * error);

/** A span of the paragraph's text, with the block overflow ellipsis put in before it or, at its byte, inside it, where it
    is due. An object's character (U+FFFC) is never divided: the ellipsis goes after it. */
GLAY_Result glay__inline_add_span(Build * b, const char * text, size_t length, const GMARK_CSS_Computed_Style * style, size_t owner,
    GLAY_Error * error);

/** How far text of `size` px in the first face of `f` reaches over its alphabetic baseline (`over`) or under it. */
double glay__inline_line_side(const GLAY_FontEntry * f, double size, double dpr, bool over);

/** The faces of a style in paragraph `b`: glay__inline_letter_fonts_for() in an initial letter's own, else glay__inline_fonts_for(). */
GLAY_Result glay__inline_fonts_in(const Build * b, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out, GLAY_Error * error);

/** The used line height, px (CSS 2 §10.8.1; `normal` is the first face's ascent, descent and line gap), saturated
    (design.md §2). */
double glay__inline_used_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_FontEntry * f,
    double size, bool * clamped);

GLAY_Result glay__inline_enter(Build * b, const GLAY_Box * box, size_t parent, GLAY_Error * error);

GLAY_Result glay__inline_leave(Build * b, size_t i, GLAY_Error * error);

GLAY_Result glay__inline_note_oof(Build * b, const GLAY_Box * box, size_t cur, GLAY_Error * error);

/** Every inline-level box of the run of siblings `k` to `last` (to the end when NULL), in inline box `cur`, and inside
    them, in tree order, as spans. `plain`: a ruby base box laid out as the inline box it is, which a misparented one
    would otherwise begin its own anonymous ruby again (glay__inline_ruby_collect()). */
GLAY_Result glay__inline_collect_run(Build * b, const GLAY_Box * k, const GLAY_Box * last, size_t cur, const GLAY_Box * plain,
    GLAY_Error * error);

/** How text in `style` is set, without what depends on its place in the paragraph (edges, shift, features). */
GLAY_Result glay__inline_text_style(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextStyle * out,
    bool * clamped, GLAY_Error * error);

/** How far the first face of style `ts` has its baseline of kind `kind` above the origin of its glyphs, px (negative below
    it), in a paragraph of writing mode `wm` and text orientation `to`: layout-inline's reading of the face's baseline
    table and Appendix A.2's stand-ins (CSS Inline 3, 3.1), taken from it, not made again here. It is the
    GLAYINLINE_Layout::dominant_baseline_height of a one-character paragraph in that style with that dominant baseline,
    which is how far a line's baseline is above the origin of the root inline box's glyphs. */
GLAY_Result glay__inline_baseline_height(const GLAY_Allocator * a, const GLAYINLINE_TextStyle * ts, GLAYINLINE_WritingMode wm,
    GLAYINLINE_TextOrientation to, GLAYINLINE_DominantBaseline kind, double * out, GLAY_Error * error);

/** The text properties of a span style `ts` set by glay__inline_text_style() from `s`, for text in `lang` (text.c): its features (with
    `font-variant-numeric`, and the alternates `@font-feature-values` names), language, locations, capitals, transform and
    spacing, pointing into `store`. */
GLAY_Result glay__inline_text_props(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAY_Lang lang, GLAYINLINE_TextStyle * ts,
    GLAY_TextStore * store, GLAY_Error * error);

/** A shift's alignment, selector and value for layout-inline: a length or percentage (of the shifted box's line height,
    CSS Inline 3, 4.3) resolved here. */
double glay__inline_parent_size(const Build * b, const Elem * e);

/** `parent`: the font size of the box it is in, px (glay__inline_parent_size()). */
void glay__inline_shift_to(const Elem * e, double parent, GLAYINLINE_Alignment * align, GLAYINLINE_BaselineShift * kind,
    double * value, bool * clamped);

GLAY_Result glay__inline_to_glay(GLAYINLINE_Result r, const GLAYINLINE_Error * e, GLAY_Error * error);

void glay__inline_first_line_of(const GLAY_InlineEnv * env, const GLAY_Box * x, FirstLine * out);

Holder * glay__inline_holder_new(const GLAY_Allocator * a);

/** Make the paragraph of `box`'s inline formatting context: inline box edge percentages resolve against `edge_basis` and
    text-indent ones against `indent_basis` (NULL: none, which is 0). `first` is the ::first-line whose styles are in
    effect when this is the first line's paragraph, NULL otherwise. glay__inline_paragraph_free() it, whether this succeeds or not. */
GLAY_Result glay__inline_paragraph_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const FirstLine * first, const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, Para * p, bool * clamped,
    GLAY_Error * error);

void glay__inline_paragraph_free(const GLAY_Allocator * a, Para * p);

/** The paragraphs of `box`'s inline formatting context: the ordinary one, `o`, and when a ::first-line styles its first
    line, that line's, `f` (`*twin` then true). Both glay__inline_paragraph_free() whatever this returns. */
GLAY_Result glay__inline_paragraphs_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, FirstLine * fl, Para * o, Para * f, bool * twin, bool * clamped,
    GLAY_Error * error);

/* ---- inline_float.c ---- */

/** Make ready to lay `p` beside the floats of `io` and with its own. glay__inline_floats_free() after it, whatever it answers. */
GLAY_Result glay__inline_floats_begin(LineFloats * f, GLAY_InlineFloats * io, const Para * p, const GMARK_CSS_Flow * flow,
    const GLAY_Allocator * a, bool * clamped, GLAY_Error * error);
/** Make ready again, for `p` made again with other text (relay()). */
GLAY_Result glay__inline_floats_again(LineFloats * f, const Para * p, GLAY_Error * error);
void glay__inline_floats_free(LineFloats * f);

/** The room of a line `height` high at `top`: from `*start`, along the line as layout-inline measures it, `*width` long; and
    where below it there is another room, 0 for nowhere (just below, beside a shape). Whether floats of the two sides cross
    there, which is less than no room. */
bool glay__inline_floats_room(LineFloats * f, double top, double height, double * start, double * width, double * below);
/** The same of a line at `top` that is to be in the next fragmentainer, whose first line is the one at `begins` here: beside what goes on there
    of the floats. Unchanged where nothing is beside it. */
void glay__inline_floats_next_room(LineFloats * f, double top, double begins, double * start, double * width, double * below);

/** Where a line goes, below `top`, whose `width` and `height` do not fit there (glay__exclusions_line_fit()), `taken` of the content
    box being the initial letter's at the lines' start: `*next_top`,
    untouched when it fits nowhere better. GLAYINLINE_ERR_LIMIT, with the reason in `f->failed`, when that took too much
    work to find. */
GLAYINLINE_Result glay__inline_floats_lower(LineFloats * f, double top, double height, double width, double taken, double * next_top);

/** With GLAY_InlineFloats::snap: `*next_top`, which is `top`, moved down to where a line with its dominant baseline at `baseline` from
    its top is on the line grid. */
GLAYINLINE_Result glay__inline_floats_snap(LineFloats * f, double top, double baseline, double * next_top);

/** With GLAY_InlineFloats::wrap: the pieces it leaves, over the whole band, of the room of a line that is `width` from `start` (both as
    glay__inline_floats_room() gives them), in layout-inline's order. More than `capacity` is an error, and so is running out of
    `max_shape_steps`; LineFloats::failed then says which. */
GLAYINLINE_Result glay__inline_floats_pieces(LineFloats * f, double top, double height, double start, double width, GLAYINLINE_Segment * segments,
    size_t capacity, size_t * count);

/** The piece at `top` that a line set right to left (`rtl`) or left to right begins in; false for none. */
bool glay__inline_floats_first_piece(LineFloats * f, double top, double start, double width, bool rtl, GLAYINLINE_Segment * piece);

/** The room of the line the paragraph's initial letter is on, as glay__inline_floats_room(): the whole of the letter's margin box
    "must not overlap the margin boxes of any floats" (CSS Inline 3, "Interaction with floats"), and the line's start moves with it.
    False where it fits only below, at `*below`. */
bool glay__inline_floats_letter_room(LineFloats * f, double top, double height, double * start, double * width, double * below);

/** The initial letter among the exclusions that the blocks after the paragraph have (GLAY_InlineFloats::after), after the floats. */
GLAY_Result glay__inline_floats_letter(LineFloats * f, GLAY_Error * error);

/** Take every float's place back, and give those above the lines theirs again. */
GLAY_Result glay__inline_floats_restart(LineFloats * f, GLAY_Error * error);

/** The lines go on after a break before which they met `met` floats: those of them that have no place yet are above the lines, which
    clear the floats at `clear` first. (Which floats those are is layout-inline's to say: one at the byte of the break may be on
    either side of it.) */
void glay__inline_floats_resume(LineFloats * f, size_t met, unsigned clear);

/** Whether the lines just laid have the content of an inline box with exclusions of its own elsewhere than they were laid for, and are to be laid
    again; `round` from 0. */
bool glay__inline_floats_parts(LineFloats * f, const Laid * laid, int round);

/** Where the first line starts, at `top` but for what it clears, once those above it have a place. */
double glay__inline_floats_first(LineFloats * f, double top);

/** No line is in this fragment. The floats stay that are above the first line, which would be at `first` (`kept`), or none. */
void glay__inline_floats_alone(LineFloats * f, bool kept, double first);
/** Place the floats before the character at byte `from`, where a multi-line initial letter's lines `height` high begin: `*down` is how far
    below the first line's place those lines go to be clear of every float. */
GLAY_Result glay__inline_floats_above_letter(LineFloats * f, size_t from, double top, double height, double * down, GLAY_Error * error);

/** GLAYINLINE_FlowOptions::on_event, its context the Room. */
GLAYINLINE_Result glay__inline_floats_event(void * ctx, const GLAYINLINE_FlowEvent * event, GLAYINLINE_FlowAnswer * answer);

/** Whether a float ends below the top of the lines, or the paragraph has one of its own. */
bool glay__inline_floats_below(LineFloats * f);

/** Where a break that clears and ends the text puts what is after it, as a block offset in the content box; glay_unit_min()
    where none does. */
/** The last line's end is `trim` higher (`text-box-trim`): the floats that wait below it are below that. */
GLAY_Result glay__inline_floats_trim_end(LineFloats * f, double trim);

/** The last line that ended is no line box (glay__inline_phantom()): the lines end as the one before it did. */
void glay__inline_floats_last_phantom(LineFloats * f);

GLAY_Unit glay__inline_floats_cleared(const LineFloats * f);

/** The floats of `p`, all placed, as the next children of `builder`, and the answers of GLAY_InlineFloats. */
GLAY_Result glay__inline_floats_emit(const Para * p, LineFloats * f, bool clamped, size_t cut, GLAY_FragmentBuilder * builder,
    GLAY_Error * error);

struct GLAY_InlineEnv;

/* CSS Text 4, "Character-based Alignment in a Table Column" (inline_character.c). */

/** The string of `text-align` in style `s`, or NULL where it is a keyword. */
const char * glay__inline_character(const struct GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, size_t * length);

/** Half the length of that string alone on a line of style `s`, which is what it has to each side of its center; 0 with none. */
GLAY_Result glay__inline_character_half(struct GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/** What the lines `laid` of a cell of style `s`, each as long as its text between two forced breaks, have to the two sides of the
    alignment axis: their most in `*out`. */
GLAY_Result glay__inline_character_sides(struct GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    const Laid * laid, GLAY_CharacterSides * out, bool * clamped, GLAY_Error * error);

/** Find Room::shifts for the lines `laid`, set to the right in it. None (`shift_count` 0) where every line stands right. */
GLAY_Result glay__inline_character_shifts(struct GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    const Laid * laid, Room * room, bool * clamped, GLAY_Error * error);
void glay__inline_character_free(const GLAY_Allocator * a, Room * room);

/** The lines of one fragment being chosen (inline_break.c). */
/** What `text-box-trim` takes off the lines of a paragraph: the first one's over side, the last one's under side, to these edges. */
typedef struct Trim {
  bool start, end;
  GLAYINLINE_TextEdge over, under;
} Trim;

typedef struct LineBreaking {
  const GLAY_Allocator * a;
  GLAY_LineBreaks * io;
  GLAY_LinesData moved; /* `io->from` with its byte found, where that was GLAY_LINES_MOVED */
  LineStop stop;
  size_t orphans, widows;
  size_t beside;         /* the first lines, beside an initial letter */
  bool cut;              /* a clamp point is among the lines laid, after `count` of them */
  bool clamping;         /* a clamp is counted, from `clamp` on: no break is after the clamp point */
  ClampCount clamp;
  int32_t width;         /* the content box's inline size */
  bool chosen, followed; /* `text-wrap` chooses the lines together; they were chosen with those before the break */
  size_t * set;          /* where those chosen together end, in the flow from byte `set_byte` */
  size_t set_count, set_byte;
  bool settled;          /* where they end is known */
  bool gap;              /* floats keep the first line off the start of its box */
  GLAY_Unit first;       /* where it is */
  bool sliced;           /* the one line that stays is higher than the page, and goes on on the next */
  bool none;             /* no line stays, but the box does: with the floats before the first line where there is a gap */
  size_t count;          /* of the lines laid: where each ends, in the text and in the content box */
  size_t * ends;
  size_t * places;       /* and how many are laid up to it, those that count for nothing (glay__inline_phantom()) with them */
  GLAY_Unit * bottoms;
  GLAY_Unit * cuts;      /* what each loses at its under side where a break is after it; NULL: nothing */
  GLAY_Unit * heads;     /* and at its over side where one is before it */
  const Trim * trim;     /* by this; NULL: none does */
  bool starts, parted;   /* the first line after a break, and the last one before it */
  size_t end_cap, place_cap, bottom_cap, cut_cap, head_cap;
  size_t stay;           /* how many stay */
  size_t next;           /* where the last one that stays ended when it was chosen */
} LineBreaking;

/** What `tr` takes off the under side of line `eli` of `ep`, or of the last of `laid` where that is NULL. */
GLAY_Result glay__inline_trim_last(const Trim * tr, const Laid * laid, const Para * ep, size_t eli, double * out, GLAY_Error * error);
/** And off both sides of line `li` of `p`. */
GLAY_Result glay__inline_trim_line(const Trim * tr, const Para * p, size_t li, double * over, double * under, GLAY_Error * error);
/** Set `room` to lay lines from where they go on. `clamp`: the clamp they count, NULL for none. `whole`: they are scaled by one factor,
    which the lines to the text's end say, where the token has none. */
GLAY_Result glay__inline_breaking_begin(LineBreaking * k, GLAY_LineBreaks * io, Para * p, Room * room, GLAY_Unit content_inline,
    const ClampCount * clamp, bool whole, const GLAY_Allocator * a, GLAY_Error * error);
/** Of the lines laid from `top`, and scaled, choose those that stay; `trim_end` is what the last loses at its end, or the last before
    a clamp point among them. `*again`: they are to be laid once more, in `room` as it now is. */
GLAY_Result glay__inline_breaking_choose(LineBreaking * k, const Laid * laid, const GMARK_CSS_Flow * flow, Room * room, GLAY_Unit top,
    GLAY_Unit trim_end, bool * again, bool * clamped, GLAY_Error * error);
/** Those that stay are laid: say where the rest goes on. */
GLAY_Result glay__inline_breaking_end(LineBreaking * k, const Laid * laid, const Room * room, GLAY_Error * error);
void glay__inline_breaking_free(LineBreaking * k);

/** The paragraph `box` was laid out from in the last fragment, as glay__inline_paragraphs_make() would make it; or `*taken` false. */
GLAY_Result glay__inline_kept_take(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, const GLAY_Unit * content_inline,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, FirstLine * first, Para * p,
    Para * q, bool * twin, LineBreaking * lines, bool * taken, bool * clamped, GLAY_Error * error);
/** Keep it, where it can be: the paragraphs are then empty. */
void glay__inline_kept_put(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, const FirstLine * first,
    Para * p, Para * q, bool twin, LineBreaking * lines, bool clamped);

/** Drop the one kept of `box`, which is to be freed. */
void glay__inline_kept_forget(GLAY_InlineEnv * env, const GLAY_Box * box);

/** Whether line `n` is the last to lay. */
bool glay__inline_stops(const LineStop * s, size_t n, double end);
/** How many successive lines of `l`, its last and those before it, end at hyphenation points. */
size_t glay__inline_hyphen_run(const GLAYINLINE_Layout * l);
/** Take back the lines of `laid`. */
void glay__inline_unlay(const Laid * laid);

/* ---- inline_room.c ---- */

/** Lay `o` (and `f`, the first line's twin, when given) out into `room` from `top`; the first line's paragraph's line ends
    at byte `stop` when that is not 0 (the block overflow ellipsis on it, glay__inline_ellipsis_make()). */
GLAY_Result glay__inline_lay_paragraphs(Para * o, Para * f, Room * room, double top, Laid * out, GLAY_Error * error);

/** Give up the lines `text-fit` laid again. */
void glay__inline_unfit(const GLAY_Allocator * a, Para * p);
/** CSS Text 5 `text-fit` on the block container `cs` of the lines `laid` holds: its first line's paragraph, when it has a
    ::first-line, and the ordinary one. The two are one block's lines: under `consistent` "all lines in the container are
    scaled with a single scaling factor", the smallest of both; under `per-line` the first line is not scaled where it is
    the block's last or ends at a forced break, which layout-inline reads from its line, laid to where the ordinary
    paragraph goes on. */
GLAY_Result glay__inline_fit_lines(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * cs, const Laid * laid, Room * room,
    GLAY_Error * error);

/** With GLAY_InlineFloats::snap: where the lines of `laid` go now that `text-fit` has scaled one of them, the first from `top` in the
    content box. Nothing is broken again for it: no room depends on the block position where lines are scaled. */
GLAY_Result glay__inline_fit_snap(const GMARK_CSS_Flow * flow, const Laid * laid, LineFloats * f, GLAY_Unit top, GLAY_Error * error);

/* ---- inline_lines.c ---- */

void glay__inline_overflow_mark_release(OverflowMark * m);

void glay__inline_lineref_release(void * p);

/** A line box's block size: its height in a row, its width in a column. */
double glay__inline_line_thickness(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l);

/** Where line `l` of holder `h` has the baseline its block container exports (CSS Align 3, 9.1: a block container's first
    and last baselines are its first and last line boxes'), as a distance from the line's block-start edge. Layout keeps
    one baseline of a box, the one a parent aligns it by under `dominant-baseline: auto` in the box's own writing mode
    (atom_box(), glay__inline_atom_object()): the root inline box's alphabetic baseline in a row and in a sideways column, its central
    one in a column of mixed or upright text (CSS Inline 3, 4.1). The line's own baseline is the paragraph's dominant
    one (glay__inline_line_axis()), which may be another: the origin of the root's glyphs is GLAYINLINE_Layout::dominant_baseline_height
    from it toward the glyphs' feet (the line-under side: down in a row, away from glay__inline_over_right()'s side in a column), and
    the wanted one that far from the origin as layout-inline measures the strut's face (glay__inline_baseline_height()), kept
    in `*memo` for the holder `*memo_of` (a holder is shared and not written here). */
GLAY_Result glay__inline_export_axis(const GLAY_Allocator * a, const GMARK_CSS_Flow * flow, const Holder * h, const GLAYINLINE_Line * l,
    const Holder ** memo_of, double * memo, double * out, GLAY_Error * error);

/** Where line `l` of `lay` begins in the block axis, in the block positions layout-inline was given
    (GLAYINLINE_FlowOptions::top, and those GLAYINLINE_LineBoxFn is asked of): its top in a row; in a column, its left
    where the block start is the left, and where it is the right, how far its right is from the right of the stack of
    lines, which is the layout's width (layout-inline puts the first box's right edge that far from it). */
double glay__inline_line_block_pos(const GMARK_CSS_Flow * flow, const GLAYINLINE_Layout * lay, const GLAYINLINE_Line * l);

/** Where a line's dominant baseline is, as a distance from its block-start edge (layout-inline's `baseline`, its y in
    a row and its x in a column): with `dominant-baseline: auto`, the alphabetic baseline of a row, the central axis of a
    column of mixed or upright text, and the alphabetic baseline of a sideways column (CSS Inline 3, 3.1). */
double glay__inline_line_axis(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l);

/** Whether a line is phantom (CSS 2 §9.4.2): no text but collapsible white space, no preserved white space, no inline
    box with a nonzero margin, border or padding, no other content. Such a line box is treated as zero height, and as
    not there for margin collapsing. */
bool glay__inline_phantom(const Build * b, const Holder * h, const GLAYINLINE_Line * l);

/** Whether a line holds formulas, and would be phantom without them. */
bool glay__inline_only_math(const Build * b, const Holder * h, const GLAYINLINE_Line * l);

/** Whether inline box `e`'s inline-start side is at the far end of the line (right in a row, bottom in a column): its own
    direction names the side (CSS 2 §8.6), as layout-inline places its edges (GLAYINLINE_InlineBox::direction). */
bool glay__inline_box_far_start(const Elem * e);

/** The inter-character columns on line `l`, `out->at` to be freed. */
GLAY_Result glay__inline_column_cuts(const Build * b, const GLAYINLINE_Line * l, ColumnCuts * out, GLAY_Error * error);

/** Where a stretch from `lo` to `hi` along a horizontal line of columns `cuts` ends before the first inter-character annotation
    column layout-inline spliced into it; and (inter_character_cut()) where a piece of inline box `e` there does. CSS Ruby 1,
    "Inter-character Ruby Layout": each such annotation "is placed immediately to the right of the relevant ruby base",
    into the base level, so a ruby container and a base container hold it, and a base and the boxes in it do not;
    layout-inline puts the column after its base's rightmost unit, in that unit's room, which the boxes of that unit take
    in. */
double glay__inline_column_cut(const ColumnCuts * cuts, double lo, double hi);

/** Give the builder of the fragment of inline box `box` its used padding, and get its used margins (CSS 2 §10.3.1: an
    `auto` one is 0; percentages of the containing block's inline size), by physical side. */
GLAY_Result glay__inline_used(Build * b, const GLAY_Box * box, GLAY_FragmentBuilder * fb, GLAY_Unit margin[4],
    GLAY_Error * error);

/** Record on the last child of `line_builder`, atomic inline `at`, the margins it was placed with. */
void glay__inline_atom_used(const Build * b, const GLAY_InlineAtom * at, GLAY_FragmentBuilder * line_builder);

/** One fragment of `box` on a line: `left` to `right` along it, `top` to `bottom` across it (from `origin`). */
GLAY_Result glay__inline_frag_of(Build * b, const GLAY_Box * box, double left, double right, double top, double bottom, double origin,
    double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

/** The fragments of the inline boxes on line `v` of paragraph `b` (held by `h`), from Elem `from` on, added to
    `line_builder`: for each, its logically first and last runs, and the boxes with a piece on it and those they are in
    (an empty box has no run). An initial letter's are its own (glay__inline_letter_on_line()). */
GLAY_Result glay__inline_boxes_on_line(Build * b, const LineView * v, size_t from, double content_px,
    GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

/** The fragments `fb` holds that `position: relative` moves (CSS Positioned Layout 3, 3.3): each by its box's insets and
    those of the inline boxes it is in, up to `stop`. The text of a moved inline box goes with it. */
GLAY_Result glay__inline_move_child(const Build * b, const GLAY_Box * stop, GLAY_FragmentBuilder * fb, size_t i, uint64_t * pass,
    GLAY_Error * error);
GLAY_Result glay__inline_move_relative(const Build * b, const GLAY_Box * stop, GLAY_FragmentBuilder * fb, GLAY_Error * error);

/** The offsets `position: relative` gives the text of line `ref` (CSS Positioned Layout 3, 3.3), up to `stop`. */
GLAY_Result glay__inline_move_runs(const Build * b, const GLAY_Box * stop, LineRef * ref, GLAY_Error * error);

/** The box of layout-inline's array an out-of-flow box is in: its innermost inline box's piece, 0 none. */
size_t glay__inline_oof_tree_box(const Para * p, const OofAnchor * an);

/** Out-of-flow boxes of a paragraph whose places its layout is asked for in one question, as layout-inline reads a line
    once for all of them that are on it. */
typedef struct {
  GLAYINLINE_FlowAnchor * places;
  GLAYINLINE_Anchor * found; /**< the answers */
  size_t * of;               /**< each one's index in Build.oofs */
  size_t count;
} OofQuery;

/** Make `q` hold up to all of `p`'s out-of-flow boxes, none yet. Free it, a failure included. */
GLAY_Result glay__inline_oof_query_make(const Para * p, OofQuery * q, GLAY_Error * error);
void glay__inline_oof_query_free(const Para * p, OofQuery * q);

/** Add out-of-flow box `k` of `p`. */
void glay__inline_oof_query_add(const Para * p, OofQuery * q, size_t k);

/** Ask `h`'s layout for those of `q` from `from`, `count` of them. */
GLAY_Result glay__inline_oof_query_ask(const Holder * h, OofQuery * q, size_t from, size_t count, GLAY_Error * error);

/** How many of the paragraph's boxes begin before out-of-flow box `an`, which box `box` of them (1 + its index; 0:
    none) holds: what places the empty ones where `an` is (glayinline_layout_anchor()). The boxes are in document order,
    and only an empty element's edges can be on either side of it there. */
size_t glay__inline_oof_boxes_before(const Para * p, const OofAnchor * an, size_t box);

/** The static-position rectangle of out-of-flow box `an` in a ruby annotation's text, where `an` is in one: its line in
    `out->line`, the rectangle from that line in `out->rect`: where it would stand along the annotation's text, between the
    line-over and line-under sides of the annotation's track (CSS Positioned Layout 3, the static-position rectangle of
    inline layout: those of the line box that would have held it; both pinned browsers put its top at the annotation's
    baseline instead). A block-level box's is the same, as ruby inlinifies what its annotations hold (CSS Ruby 1,
    box fix-up). `out` is unchanged where `an` is in no annotation, or its annotation is on no line. */
GLAY_Result glay__inline_oof_in_annotation(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, double width,
    OofPlace * out, bool * clamped, GLAY_Error * error);

/** Which of the out-of-flow boxes are sent, made when first asked for. */
GLAY_Result glay__inline_oofs_claims(const Para * p, Emit * em, GLAY_Error * error);

/** Send out-of-flow box `an` on its way, its static-position rectangle `rect` from child `child` of the block container's
    builder, or from its border box after `after` children. The relative insets of the inline boxes it is in move it. */
GLAY_Result glay__inline_oof_send(const Para * p, Emit * em, const OofAnchor * an, const GMARK_CSS_Flow * flow,
    size_t child, size_t after, GLAY_LogicalRect rect, bool * clamped, GLAY_Error * error);

/** The static-position rectangle of `an` on a line `height` tall: of an inline-level box, across the line at `pos`; of a
    block-level one, across the content box, at the line's top, or its bottom where something precedes it there
    (`below`), the line it would have broken. */
GLAY_LogicalRect glay__inline_oof_rect(const OofAnchor * an, double pos, GLAY_Unit content_inline, GLAY_Unit height, bool below,
    bool * clamped);

/** Note at each of the paragraph's inline boxes the last ones up to it that Elem::edged and Elem::bare are of. */
void glay__inline_note_boxes(Build * b);

/** Where the first content of line `l` in the text begins: a run with an advance, or an atomic inline. SIZE_MAX: it has none.
    A pass over the line, for every out-of-flow box on it. */
size_t glay__inline_line_content(const Para * p, const GLAYINLINE_Line * l);

/** Whether something of line `l` comes before `an`, which stands at `pos` on it, so that a block there would start below the
    line: content, which begins at `content` (glay__inline_line_content()), or an inline box's edge that is not zero. */
bool glay__inline_oof_preceded(const Para * p, const GLAYINLINE_Line * l, const GMARK_CSS_Flow * flow, double width,
    const OofAnchor * an, double pos, size_t content);

/** Each line of `p`'s layout a fragment, a child of `builder` at `*top` below `origin`, on from there. Under a line clamp
    (`em`), the lines after the clamp point are laid out and marked visually suppressed, and what the clamp needs measured
    is (Emit). */
/** Whether line `li` is in one line box with the one before it, in another piece of the room the box has: at one block position, as tall,
    and one line to whatever counts lines. */
bool glay__inline_line_beside(const GLAYINLINE_Layout * lay, size_t li);

/** How many line boxes `lay` has, each of whose segments is a line in it. */
size_t glay__inline_line_boxes(const GLAYINLINE_Layout * lay);

/** What the lines of `p` are stacked with before line `li`: a line beside a float or an initial letter that left it no room was moved
    past it toward the block end (room_box()), and one after a break that clears is below what it clears. A phantom line is nowhere,
    and takes none. False: not a number. */
bool glay__inline_line_gap(const Para * p, const GMARK_CSS_Flow * flow, const Room * room, size_t li, bool phantom, GLAY_Unit * gap,
    bool * clamped);
GLAY_Result glay__inline_emit_lines(Para * p, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, GLAY_LogicalOffset origin,
    const Room * room, GLAY_FragmentBuilder * builder, const GLAY_Allocator * a, GLAY_Unit * top, Emit * em, GLAY_InlineOut * out,
    bool * clamped, GLAY_Error * error);

/* ---- line_grid.c ---- */

/** What of `snap` the lines of a paragraph in `style`, whose root inline box is `strut`, say. */
GLAY_Result glay__line_grid_line(struct GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_TextStyle * strut,
    const GMARK_CSS_Flow * flow, GLAY_LineSnap * snap, bool * clamped, GLAY_Error * error);

/** How far a line with its dominant baseline at `baseline` in the context is moved down. */
GLAY_Unit glay__line_grid_line_shift(const GLAY_LineSnap * snap, GLAY_Unit baseline, bool * clamped);
/** The same of a line whose text is scaled by `factor`. */
GLAY_Unit glay__line_grid_scaled_shift(const GLAY_LineSnap * snap, GLAY_Unit baseline, double factor, bool * clamped);

/* ---- inline_clamp.c ---- */

/** A line that is not phantom, met in order: CLAMP_FOUND when the clamp point is the opportunity before it (or before
    an earlier line: it and every line after it are suppressed), CLAMP_PASSED when there is one and it was passed (once
    the lines are counted out, an opportunity is the clamp point unless `skip` passes it), else CLAMP_LINE; the line then
    counts. The one predicate glay__inline_clamp_plan() and glay__inline_emit_lines() both count with, so the line the ellipsis goes on is the one
    before the line emission suppresses first; block.c counts the opportunities between boxes the same way. */
int glay__inline_clamp_meet(ClampCount * c);

/** Where the clamp count puts the clamp point among the lines of `laid` and which line the block overflow ellipsis goes
    on (`*ep` and `*eli`; NULL: none). CSS Overflow 4, `block-ellipsis`: it affects "a line box that immediately precedes
    ... a clamp point when both participate in the same independent formatting context", "ignoring any intervening ...
    element closing boundaries": the line before a clamp point between two lines, or the last line here when the clamp
    point is the next opportunity after this formatting context (`follows`: an in-flow box comes after it in the line-clamp
    container, nothing in flow lies between, and the count is spent). */
void glay__inline_clamp_plan(const Laid * laid, ClampCount c, bool follows, Para ** ep, size_t * eli, bool * found);

/** The block overflow ellipsis of `style` (CSS Overflow 4, `block-ellipsis`), its text as mark_text() gives it. */
GLAY_Result glay__inline_ellipsis_text(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAYINLINE_WhiteSpaceCollapse ws,
    GLAYINLINE_ContentLanguage lang, char ** out, size_t * length, GLAY_Error * error);

/** A paragraph's options `po` made those of a string laid out alone, unbroken: none of the block's. */
void glay__inline_alone_options(GLAYINLINE_ParagraphOptions * po);

/** `text` as a paragraph of its own in the style `strut` under `options`, as wide as its content, in `*para` and
    `*layout` (one line, `*advance` long; the caller frees both, whatever this returns). */
GLAY_Result glay__inline_lay_alone(const GLAY_Allocator * a, GLAYINLINE_TextStyle strut,
    const GLAYINLINE_ParagraphOptions * options, const char * text, size_t length, GLAYINLINE_Paragraph ** para,
    GLAYINLINE_Layout * layout, double * advance, GLAY_Error * error);

/** The advance of the block overflow ellipsis `text` (CSS Overflow 4, `block-ellipsis`), laid out by mark_lay() with its
    line height zero. */
GLAY_Result glay__inline_mark_advance(const GLAY_Allocator * a, const Para * o, GFNT_BidiDirection dir, const char * text, size_t length,
    double * advance, GLAY_Error * error);

GLAY_Result glay__inline_cut_at(const Para * lp, size_t li, double reserve, size_t * at, GLAY_Error * error);

/** The block overflow ellipsis (CSS Overflow 4, `block-ellipsis`) on line `li` of `lp` (the paragraph `o`, or its first
    line's `f`), laid out as content: the text laid out as `stable` without it (its lines made again so where they were
    not: "layout must first be computed as if 'text-wrap-style' were set to 'stable'"), layout-inline gives the byte of
    "the last soft wrap opportunity that would still allow the entire block overflow ellipsis to fit" on that line
    (glayinline_layout_block_ellipsis_cut(): those of `overflow-wrap` and `nowrap` set aside; with none that does, between
    any two typographic character units), the ellipsis's text is put
    in at that byte as an inline box of its own, a child of the root inline box in its style, isolated and of line height
    zero (Mark, boxes_make()), and the paragraphs are laid out again with it: the line ends after it, and what it
    displaced and the rest are on lines after it, "as if wrapping", which glay__inline_emit_lines() suppresses (Para::tail_after).
    Alignment, justification, hanging punctuation, a text-fit factor and an initial letter take it as the content it is.
    `*lpp` and `*lip` are where it went. A ruby base is broken only by a forced line break in it (ruby_desc()), and the
    ellipsis on the line that break ends goes inside the base, which layout-inline lays its annotation out without
    (the mark takes none of the base's width, alignment room or share of the annotation's division); its runs are no
    base's here either (ann_on_line()). */
GLAY_Result glay__inline_ellipsis_make(Relay * x, Para * o, Para * f, bool * twin, Laid * laid, ClampCount count, bool follows,
    Para ** lpp, size_t * lip, bool * found, bool * clamped, GLAY_Error * error);

/** CSS Overflow 4, `text-overflow`, on line `idx` of `lh` (line `li` of `p`), whose fragment carries `ref`: where the box
    clips (`em` holds a mark), the mark at an edge the line's content overflows, beside what is left of it, and the clusters
    it hides, from layout-inline (glayinline_layout_text_overflow()), recorded in `ref`. "Ellipsing only affects rendering
    and must not affect layout": nothing moves. The visible area is the line box ("inline content overflows its line box
    edge"); the start edge is the low one unless the inline base direction runs against the axis positions grow along. */
GLAY_Result glay__inline_overflow_line(const Para * p, const Emit * em, const GMARK_CSS_Flow * flow, size_t li, const Holder * lh, size_t idx,
    LineRef * ref, GLAY_FragmentBuilder * line, GLAY_Error * error);

/** `text-overflow` of the lines of `box` (Emit), whose ordinary paragraph is `o`: an anonymous block's is its block
    container's ("anonymous block boxes ... take their value from their non-anonymous block container", CSS Overflow 4),
    and it applies "to block containers" that clip ("overflow other than visible"). Its marks are laid out once for every
    line of its direction: the block's, and under `unicode-bidi: plaintext`, where a line takes its bidi paragraph's (CSS
    Text 3, 7.3), the other too. */
GLAY_Result glay__inline_overflow_marks(const GLAY_InlineEnv * env, const GLAY_Box * box, const Para * o, const GLAY_Allocator * a,
    Emit * em, GLAY_Error * error);

/* ---- inline_ruby.c ---- */

/** Releases what annotation `x` owns (its text, its nested annotations, its spans and boxes), leaving it empty. */
void glay__inline_ruby_ann_free(const GLAY_Allocator * a, RubyAnn * x);

/** The character of UTF-8 text `t` that ends at `end` (0 at its start). */
uint32_t glay__inline_char_before(const char * t, size_t end);

const GMARK_CSS_Computed_Style * glay__inline_box_style(const GLAY_Box * b);

GLAY_Result glay__inline_anon_put(Build * b, size_t parent_elem, size_t parent_anon, const GMARK_CSS_Computed_Style * style,
    size_t * out, GLAY_Error * error);

/** Past the atomic inlines next in tree order that are in the annotations of the ruby being collected (b->ann_atoms). */
void glay__inline_atom_pass(Build * b);

/** A ruby as layout-inline's ruby (CSS Ruby 1, 3): its container `ruby`, or (`ruby` NULL) the anonymous one around the run
    that `first` begins, in inline box `cur`. Its base level is the paragraph's spans, inside the container's inline box
    and its base containers' as the plan has them (an anonymous empty base an object of no advance), and its annotations
    are kept (b->ruby) for glay__inline_ruby_make(). `*laid` false: box generation refused it (glay__inline_ruby_check(), whose
    verdict this is), and it is laid out as the inline boxes it is made of. `*end`: the last box it took. */
GLAY_Result glay__inline_ruby_collect(Build * b, const GLAY_Box * ruby, const GLAY_Box * first, size_t cur, bool * laid,
    const GLAY_Box ** end, GLAY_Error * error);

/** Box `s`'s edges as its annotation's line has them: in an inter-character annotation (`column`) vertical-rl's sides,
    which is every element's writing mode there but one directly in its annotation container, which keeps the container's
    (CSS Ruby 1, 4.1, the `rtc` note) and whose physical sides are the same ones. */
GLAY_Result glay__inline_ann_box_edges(Build * b, const GMARK_CSS_Computed_Style * s, bool column, AnnEdges * out,
    GLAY_Error * error);

/** The fragments of the ruby annotation boxes and annotation container boxes on line `v` (CSS Ruby 1, 3.1): an
    annotation box spans its column, the extent along the line of its bases' runs there (which hold the room its text
    takes past them, layout-inline's reservation) and of its text, and across the line its text's content area; an
    annotation container box holds its annotations' boxes, and the rubies nested in them ("an annotation container
    contains the base and annotation containers of descendant ruby containers", CSS Ruby 1, "Block-axis Interlinear
    Layout"). */
GLAY_Result glay__inline_ruby_on_line(Build * b, const Holder * h, const LineView * v, double content_px, GLAY_FragmentBuilder * lb,
    GLAY_Error * error);

/** The object of an empty ruby base (CSS Ruby 1, 2.3.2): no advance of its own (its column is its annotation's, which
    layout-inline reserves), and otherwise text of its span's style with nothing in it, which its annotation stands
    against (3.1.2: an empty base container is sized as if it held one empty base). It takes no part in breaking. */
void glay__inline_empty_base_object(GLAYINLINE_InlineObject * ob);

/** The column of annotation box `box` in `columns`; NULL none. */
GLAY_InlineColumn * glay__inline_column_find(const GLAY_InlineColumns * columns, const GLAY_Box * box);

/** The text rules of style `s` in paragraph `p`: `auto` hyphenation is manual where no span has patterns. */
const GLAYINLINE_TextStyle * glay__inline_tab_strut(const Para * p);
void glay__inline_rules_of(const Para * p, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextRules * out);

/** The text of spans [sf, se): where there are none (`<ruby><b></b></ruby>`, an empty `display: contents` element),
    an empty range where the next span starts, or at the end of the text. */
void glay__inline_spans_text(const Build * b, size_t sf, size_t se, size_t * start, size_t * end);

/** The paragraph's ruby annotations (CSS Ruby 1, 3) as layout-inline's, after its emphasis marks (emphasis_make()), all
    in order of their base ranges (the levels on one base in their order, which a stable sort keeps): each over the bytes
    of its bases' spans, in its own style but for the line height, which does not apply to an annotation (CSS Ruby 1,
    3.3), so its track is its content area. A base is broken across lines where its annotations can be broken too, or a forced
    line break in it breaks it (ruby_desc()). */
GLAY_Result glay__inline_ruby_make(Para * p, bool * clamped, GLAY_Error * error);

/** Where the text of annotation `anns[i]` begins in its level's; `from` is not after the first annotation of its ruby. */
size_t glay__inline_ruby_merged_start(const RubyAnn * anns, size_t from, size_t i);

/* ---- inline_ruby_text.c ---- */

/** The text of annotation `anns[i]` and of those nested in it, by the boxes it is in, into `*out`, which is `index`th of its list. */
GLAY_Result glay__inline_ann_text_make(Para * p, const RubyAnn * anns, size_t i, size_t index, AnnText * out, GLAY_Error * error);

/** A run of the text of a ruby annotation on a line. */
typedef struct AnnRun {
  const GLAYINLINE_LineAnnotation * track; /* the annotation it is in: the one asked of, or one nested in it */
  const GLAYINLINE_LineRun * run;
  const AnnText * text;   /* whose text it is: in a merged track, the sibling's */
  const AnnPiece * piece; /* and the stretch of it; NULL none */
  size_t from;            /* where that text begins in the track's */
} AnnRun;

/** How many runs the text of ruby annotation `la` has, those of the annotations nested in it after its own. */
size_t glay__inline_ann_run_count(const GLAYINLINE_LineAnnotation * la);

/** And of all the ruby annotations of line `l`. */
size_t glay__inline_line_ann_runs(const GLAYINLINE_Line * l);

/** Run `index` of them; false past the last. `h` is the holder with the annotations' boxes. */
bool glay__inline_ann_run(const Holder * h, const GLAYINLINE_LineAnnotation * la, size_t index, AnnRun * out);

/* ---- inline_letter.c ---- */

/** Whether a style's initial letter is laid out as one: set, and each of its values taken. One that box generation
    refused is laid out as an ordinary ::first-letter, which is what the reporting form gives. */
bool glay__inline_initial_taken(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s);

/** Whether style `s`'s initial letter is a sunken one, whose sink is more than 1: "collapsible white space between a sunken
    initial and subsequent content on its originating line is collapsed away" (CSS Inline 3, 7.8.1). */
bool glay__inline_letter_sinks(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s);

/** How far an initial letter's exclusion reaches from the start of a line beside the band [top, top + height) below the
    first line box's top, on the first line or another (CSS Inline 3, `initial-letter-wrap`). An inline initial letter's
    is layout-inline's, from its own layout. An atomic initial letter's is its margin box (`none`), on the first line
    moved by a length, which "behaves the same as first except that the adjustment to the first line is given
    explicitly", so not where a space follows the letter, where `first` "behaves as none". `all`, and `first` where no
    space follows, fit the lines to "the initial letter's glyph outline", which the text does not define for an atomic
    inline: the reading built takes its margin box as that outline, as Sizing the Initial Letter Box counts "the margin
    boxes of any atomic inlines it contains" with "the glyph outlines of all the glyphs it contains". `shape-margin`
    expands it and "the resulting outline is clipped by the initial letter's margin edges", so both are the margin box,
    as `none` is. Where `shape-outside` is not `none`, either letter's shape "is used instead of the glyph outline". */
GLAYINLINE_Result glay__inline_letter_exclusion(const Letter * L, double top, double height, bool first_line, double * width,
    GLAYINLINE_Error * ie);

/** Whether how far the exclusion of an initial letter reaches changes from band to band: `all`, of an outline or a shape. */
bool glay__inline_letter_varies(const Letter * L);
/** Initial letter `L` placed `by` px below the top of its first line box, not from the top itself: the room that line's ruby and
    emphasis marks take before it, which the line and the letter move down by together. */
void glay__inline_letter_lowered(Letter * L, double by);

/** For a letter with a shape, where a line `height` tall goes that needs `width` of the `room` there is without the letter and
    does not fit at `top`, as glay__inline_floats_lower() finds it for a float. */
GLAYINLINE_Result glay__inline_letter_lower(const Letter * L, double top, double height, double width, double room, double * next_top);

/** Where text aligned by `align` (for a line that ends at a forced break: `last`, CSS Text 3, `text-align-last`) puts
    something `free` px short of its line, from the line's left, in a line whose start is its right where `rtl`. A
    justified line with nothing to stretch is aligned to its start. */
double glay__inline_align_offset(GLAYINLINE_Align align, GLAYINLINE_AlignLast last, bool rtl, double free);

/** The initial letter of a paragraph (Build::letter, found by glay__inline_enter()): its size and place from layout-inline, against
    the body's line pitch and first baseline, which are its root inline box's (CSS Inline 3, 7.2: the lines are the
    containing block's); its own paragraph laid out; its margin box; and its advance in its line. `border-box` alignment
    (7.3) is layout's: the letter's border box spans the body's cap height on the first line to the baseline of the last
    it spans, and its font size is what makes its content area fill the rest. */
GLAY_Result glay__inline_initial_make(Para * p, const GMARK_CSS_Computed_Style * cs, const GLAYINLINE_TextStyle * body, bool * clamped,
    GLAY_Error * error);

/** An atomic initial letter (CSS Inline 3, Initial Letter Layout: "the sizing of the box ... and layout of the contents
    within the box follows the usual rules: it is primarily the positioning of the box which is special"), its span
    b->letter.span: its block container laid it out (block_place.c), its automatic block size the letter's
    (glay__inline_letter_block()). Its alignment points are "its over and under content-box edges", or under `border-box`
    its border edges (7.3), and it is "positioned to satisfy its under alignment, and then shifted by (sink - 1) x
    'line-height' of containing block" (Block-axis Positioning): its under point on the body's under point for its
    `initial-letter-align` on the first line, `sink - 1` lines lower (letter_points()). In its line it is an object as wide as its exclusion on the first line, of no height, as an inline initial
    letter is. Measured (pass 1 or 2), its advance is its contribution, and its block size the automatic one: a measure
    reads only the advance and whether it reaches past its line. */
GLAY_Result glay__inline_atomic_letter_make(Para * p, const GMARK_CSS_Computed_Style * cs, const GLAYINLINE_TextStyle * body,
    bool * clamped, GLAY_Error * error);

/** The fragment of an initial letter's line `k` (its lines, Letter::lines; the last is on the first line of the normal
    text, its object run `run` there; the others are each on a line box of their own, letter_only_lines()), on a line
    whose block position is `line_pos` (glay__inline_line_block_pos()) and whose letter's lines begin at `line_top`: its border box,
    where its baseline was put on that line as on the first, carrying its own paragraph's line. */
GLAY_Result glay__inline_letter_on_line(Build * b, const GLAYINLINE_LineRun * run, size_t k, double content_px,
    double line_top, double line_pos, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

/** The fragment of an atomic initial letter (its object run `run` on the first line, whose block position is `line_pos`,
    glay__inline_line_block_pos()): its border box where glay__inline_atomic_letter_make() put it, its start margin on the side the line's direction names, as glay__inline_atom_on_line() places an
    atomic inline. */
GLAY_Result glay__inline_atomic_letter_on_line(Build * b, const GLAYINLINE_LineRun * run, double content_px,
    double first_top, double line_pos, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

/** The line boxes of a multi-line initial letter's lines before its last (letter_lines()), in `p`, the paragraph whose first
    line holds the letter: each is laid out "exactly as if it were the first line" (CSS Inline 3, Multi-line Initial
    Letters) and holds the letter's line and nothing after it, "the initial letter too long to fit any subsequent normal
    text". The first is the paragraph from its start to the letter's end, so what is before the letter (an outside
    marker, the start of an inline box it is in) is on it; the others, and the paragraph's own lines, begin at the
    letter, the last of them being the first line of the normal text, as if it were the first line. Each is a line of
    layout-inline's, its block size what its content and strut make it. The next is below the margin box of the letter's
    line on the one before, a line beside it having no room (as a line beside a float that leaves none goes below it,
    CSS 2 §9.5), and at least a line box's height below: `L->step` px. A raised letter moves each line down as it does
    the first (7.4). */
GLAY_Result glay__inline_letter_only_make(Para * p, double width, GLAY_Error * error);

/** Whether the block overflow ellipsis of `p` is before its initial letter: the letter's (last) line does not fit beside it, so
    the ellipsis displaced the letter from the line. */
bool glay__inline_letter_displaced(const Para * p);

/** CSS Overflow 4's block overflow ellipsis on line box `j` of a multi-line initial letter's lines before its last
    (glay__inline_letter_only_make()), whose only content is the letter's line `j` (nothing but collapsible spaces can be before a
    letter, and a line's start drops them): the line before a clamp point among them. The paragraph is `lp` (the first line's where `twin`, else the ordinary `o`).
    The mark is "wrapped in an anonymous inline whose parent is the block container's root inline box", in the ordinary
    root inline box's style, "placed after any remaining content": after the letter's fragment, outside the letter and
    the inline boxes it is in, which are split there as at any ellipsis (boxes_make()). The user agent "makes room as
    necessary ... by displacing content from the end of the line as if wrapping, until the last soft wrap opportunity
    that would still allow the entire block overflow ellipsis to fit": the letter's line is the line's content, broken
    by the usual rules (Multi-line Initial Letters), so it is its text that is displaced. In order, the first that fits
    the line box: the whole of the letter's line; the letter's line to layout-inline's cut in it (a letter of a definite
    width is that wide whatever its text, so its cut fits only where the whole did); and none of it, the
    line then holding "a strut styled according to the root inline box" and the mark. The block container's paragraph
    is made again with the mark in (Mark::letter_line: the letter's object is that line's margin box) and laid out from
    the line box's start to the mark's end (`L->mark_para`). */
GLAY_Result glay__inline_letter_mark(Relay * x, Para * o, Para * lp, bool twin, size_t j, bool * clamped, GLAY_Error * error);

/** Where out-of-flow box `an`, in the inline initial letter of `p`, would have stood: the hypothetical box in the
    letter's own inline formatting (CSS Positioned Layout 3, 3.1; neither pinned browser makes an initial letter of
    content that holds one). The letter's line it is on in `*line`, its static-position rectangle in `*rect`, from the
    line that holds the letter's fragment (Letter::placed). */
GLAY_Result glay__inline_oof_in_letter(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, size_t * line,
    GLAY_LogicalRect * rect, bool * clamped, GLAY_Error * error);

/** The line boxes of a multi-line initial letter's lines before its last (glay__inline_letter_only_make()), from `*top`, each a line
    fragment holding its line of the letter (glay__inline_letter_on_line()) and what is before the letter on the first, each `step` px
    below the one before; the lines of `p`, the paragraph whose first line holds the letter, follow (glay__inline_emit_lines()). They
    are line boxes as any are: a clamp opportunity is between two of them, they give the first baseline, and a line clamp
    suppresses those after its clamp point. */
GLAY_Result glay__inline_emit_letter_lines(Para * p, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, GLAY_LogicalOffset origin,
    GLAY_FragmentBuilder * builder, const GLAY_Allocator * a, GLAY_Unit * top, Emit * em, GLAY_InlineOut * out, bool * clamped,
    GLAY_Error * error);

/* ---- inline_atoms.c ---- */

/** The style of the box span `span` is in: its innermost inline box's, or the root inline box's. */
const GMARK_CSS_Computed_Style * glay__inline_span_parent(const Build * b, size_t span);

/** The font size of the box span `span` is in, px. */
double glay__inline_span_parent_size(const Build * b, size_t span);

/** `wrap-before` or `wrap-after` of `s` (CSS Text 4, #wrap-before). */
GLAYINLINE_WrapBreak glay__inline_wrap_break(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id);

/** The object atomic inline `at` is in its paragraph (or annotation), in span style `ts` (the style of the box it is in,
    `ps`, of font size `psize` px, already shifted as that box is): its advance, ascent and descent (none negative, as
    layout-inline takes them), its shift, and the letter spacing that carries an advance below zero. `*own_shift` is set
    when it is set off the baseline of the box it is in. */
GLAY_Result glay__inline_atom_object(Build * b, const GLAY_InlineAtom * at, const GMARK_CSS_Computed_Style * ps, double psize,
    bool * own_shift, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob, GLAY_Error * error);

/** A leader() (CSS Generated Content 3, leaders) as layout-inline's leader object: it "takes part in the line's height"
    as the text of its box would, so its extent is its font's content area with the half-leading (CSS 2 §10.8.1), from
    the baseline its box's text stands on; its advance, one copy of its string, is leaders_shape()'s. */
GLAY_Result glay__inline_leader_object(Build * b, size_t span, const GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    bool * clamped, GLAY_Error * error);

/** The object an outside ::marker is in its list item's first line box (collect()): no advance, no part in line breaking,
    and the extent of the marker's own line box, which is its text's in its own style: its first face's ascent and
    descent with the half-leading of its used line height on each side (CSS 2 §10.8.1), on the baseline. A line height
    below the content area makes the extent start or end on the wrong side of the baseline (a negative descent):
    layout-inline takes the object at an edge, shifted back to where it is (object_extent()). A marker image (an
    anonymous replaced element in the marker, on its baseline with its bottom margin edge, CSS 2 §10.8.1) is in that
    line box too: its height raises the extent above the baseline to it. */
GLAY_Result glay__inline_marker_object(Build * b, size_t span, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    GLAY_Error * error);

/** Add the fragment of atomic inline `at`, whose object `ob` is run `run` of line `l` (or of an annotation on it), to
    `line_builder`, where layout-inline put it. */
GLAY_Result glay__inline_atom_place(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

/** glay__inline_atom_place() for an atomic inline in an inter-character annotation, a vertical-rl column across row `l`: its run
    starts at its margin box's top, and its pen is across the column at the point it is aligned at, its ascent toward the
    right. `b->flow` is the row's. */
GLAY_Result glay__inline_atom_place_column(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob,
    const GLAYINLINE_Line * l, const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder,
    GLAY_Error * error);

/** What a paragraph just made of `b`'s spans had to clamp: an object longer than layout-inline's grid holds is laid out at the most
    it does, as any other length past its range is, and the build is flagged. */
void glay__inline_paragraph_made(Build * b, const GLAYINLINE_Paragraph * paragraph);

/** glayinline_paragraph_layout() and glayinline_paragraph_layout_boxes(), the build flagged where the lines go past the end of the
    paragraph's grid and are put at it. */
GLAYINLINE_Result glay__inline_lay(const Build * b, GLAYINLINE_Paragraph * paragraph, double width, GLAYINLINE_Layout * out,
    GLAYINLINE_Error * error);
GLAYINLINE_Result glay__inline_lay_boxes(const Build * b, GLAYINLINE_Paragraph * paragraph, const GLAYINLINE_FlowOptions * options,
    GLAYINLINE_Layout * out, GLAYINLINE_Error * error);

/** Add the fragment of the atomic inline whose object run `run` is to `line_builder`, where layout-inline put it. */
GLAY_Result glay__inline_atom_on_line(Build * b, const GLAYINLINE_TextSpan * spans, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

#endif /* GHOTI_IO_GLAY_PARAGRAPH_INTERNAL_H */
