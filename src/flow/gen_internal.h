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
 * Box generation as its files share it (design.md §12): the layout context, the frames of the walk of the styled tree
 * and what a box is made from. context.c walks the tree and makes the boxes; gen_letter.c, gen_line.c, gen_marker.c and
 * gen_scroll.c generate what its pseudo-elements ask for; restyle.c keeps the boxes through a change of style.
 */

#ifndef GHOTI_IO_GLAY_GEN_INTERNAL_H
#define GHOTI_IO_GLAY_GEN_INTERNAL_H

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/font_metrics.h>
#include <ghoti.io/layout/refusal.h>
#include <ghoti.io/layout/run.h>

#include <ghoti.io/markup/css/css_container.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "frameset_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "gen_fragments.h"
#include "gen_region.h"
#include "multicol_internal.h"
#include "column_notes.h"
#include "page_internal.h"
#include "table_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct MapSlot {
  GLAY_Node node;
  GLAY_Box * box;
} MapSlot;

typedef struct Map {
  MapSlot * slots;
  size_t cap; /* a power of two, or 0 */
  size_t count;
} Map;

typedef struct SeenSlot {
  GLAY_Node node;
  unsigned bits;
} SeenSlot;

typedef struct Seen {
  SeenSlot * slots;
  size_t cap; /* a power of two, or 0 */
  size_t count;
} Seen;

/** What one container's box answered (CSS px), by its element: its content box when it is a size container whose box is
    a block container layout laid out, its scroll state when it is a scroll-state container. */
typedef struct CQEntry {
  GLAY_Node node;
  GMARK_CSS_Container_Pseudo pseudo; /* its element's own box, or a details' ::details-content */
  bool has_box;
  double width, height;
  bool has_state;
  GMARK_CSS_Container_Scroll_State state;
  bool has_anchored;
  GLAY_AnchoredOption anchored;
} CQEntry;

/** The answers, sorted by node. */
typedef struct CQSnap {
  CQEntry * e;
  size_t n, cap;
} CQSnap;

/** What a box is to its children where it is of a formula (gen_math.c). */
typedef enum GenMath {
  GEN_MATH_NONE = 0,
  GEN_MATH_ROW,  /* its children are boxes: text in it makes none; an `mtd`'s are in its anonymous row */
  GEN_MATH_TOKEN /* a block container, in which nothing floats */
} GenMath;

/** Where a box would go: the inline formatting context its inline content would join. */
typedef struct Place {
  const GMARK_CSS_Computed_Style * container; /* the block container's style; NULL for the root */
  const GMARK_CSS_Computed_Style * parent;    /* the inline box it would be in; NULL for the root inline box */
  size_t block;                               /* the block container's frame, or SIZE_MAX when the caller checked it */
  const GMARK_CSS_Computed_Style * shifted;   /* the nearest inline box it would be in whose vertical-align moves it */
  bool ruby; /* it would be in a ruby box (CSS Ruby 1, 2.1), at any depth inside its block container */
  bool annotation; /* ... in a ruby annotation or annotation container, whose text is set in a track of its own */
  bool item;       /* it would be a flex item: the box it goes into is a flex container */
  bool legacy;     /* ... a legacy `-webkit-box`, which makes items of block-level boxes alone */
  GenMath math;    /* the box it goes into is of a formula */
  bool inlinifies; /* it would be in a ruby box or a run-in one, at any depth of inline boxes, which inlinify what is in flow */
} Place;

/* A text node of white space alone, and the style it is set in (a reference). */
typedef struct TextSpace {
  GLAY_Node node;
  GMARK_CSS_Computed_Style * style;
} TextSpace;

/** One question box generation asked the view source (GLAY_Context::asked). */
typedef struct ViewAsk {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  bool remembered;      /* asked for its last remembered size; else whether it is relevant to the user */
  bool answer;          /* relevant, or has a remembered size */
  GLAY_Unit width, height; /* that size */
} ViewAsk;

typedef struct GLAY_PageName GLAY_PageName; /* page_strings.c */
typedef struct GLAY_PageRef GLAY_PageRef;   /* page_refs.c */
typedef struct GLAY_PageUses GLAY_PageUses; /* page_uses.c */

/** How what is made out of the document's boxes is shown: a footnote in its area, or a page float (page_float.c), which floats beside in a box of its own. */
typedef enum GLAY_NoteDisplay { GLAY_NOTE_NONE = 0, GLAY_NOTE_BLOCK, GLAY_NOTE_INLINE, GLAY_NOTE_FLOAT } GLAY_NoteDisplay;

/** How many columns page `page` has of the container that is element `node`, or in `slot` 1 its ::details-content. */
typedef struct GLAY_ColumnsOnPage {
  GLAY_Node node;
  int slot;
  uint32_t page;
  uint64_t columns;
} GLAY_ColumnsOnPage;

struct GLAY_Context {
  const GLAY_StyledTree * tree;
  const GMARK_CSS_Registry * registry;
  const GLAY_Allocator * a;
  GLAY_Limits limits;
  bool strict;
  GLAY_DocumentMode mode;
  GLAY_RefusedFn refused;
  void * refused_user;
  GLAY_FlowProps props;
  GLAY_RefusalCheck * check;
  /* The block modes, by fill quirk and by kind: a block box, one that establishes an independent formatting context,
     and the root's (independent, in the principal writing mode). */
  GLAY_BlockModeData block_data[3][3];
  GLAY_Mode block_modes[3][3], viewport_mode;
  /* The flex containers' modes, as the block ones: a block box whose content is laid out by flex.c. */
  GLAY_BlockModeData flex_data[3][3];
  GLAY_Mode flex_modes[3][3];
  /* And the grid containers', whose content grid.c lays out. */
  GLAY_BlockModeData grid_data[3][3];
  GLAY_Mode grid_modes[3][3];
  /* Those of tables, multi-column containers, framesets and pages, each its own file's to set up. */
  GLAY_TableModes table;
  GLAY_MathModes math;
  GLAY_MulticolModes multicol;
  GLAY_FramesetModes frameset;
  GLAY_PageModes page;
  GLAY_ColumnNoteHook column_notes;
  /* The page floats of the page being laid out (page_float.c), while its document is: those at a side are wrapped around. */
  const struct GLAY_FloatLaid * side_floats;
  size_t side_float_count;
  GLAY_ViewportData viewport_data; /* the viewport mode's: whose overflow it takes (CSS Overflow 3, 3.3) */
  /* A list item's outside ::marker box (CSS Lists 3, 3.5): a block container its list item lays out and places beside
     itself; an inside one is an inline box. */
  GLAY_BlockModeData marker_data;
  GLAY_Mode marker_mode;
  /* The root of a layout in a fixed containing block (glay_context_layout_embedded()): whether the box tree is one, and
     the rectangle's size. */
  GLAY_BlockModeData embedded_data;
  GLAY_Mode embedded_mode;
  bool embedded;
  GLAY_Unit embed_width, embed_height;
  GLAY_BlockModeData anon_data; /* an anonymous block box's (CSS 2 §9.2.1.1) */
  GLAY_BlockModeData run_data, run_flex_data, run_grid_data;
  GLAY_Mode anon_mode;
  GLAY_Regions regions; /* the named flows of the box tree (gen_region.h) */
  GLAY_FragmentSearch fragments; /* how many boxes the elements with `continue: fragments` have */
  /* How many ::column::scroll-markers the multi-column containers have, those of the elements and those of the ::details-contents:
     `boxes` were made, or are to be; `many` is whether this box tree has them; `few` counts the columns there are. */
  GLAY_FragmentSearch marks[2];
  bool marked; /* `many` is set somewhere */
  /* The states of the ::column::scroll-markers the last layout found, which box generation gives their boxes
     (scroll_state.h), and those of the marker being made. */
  /* The columns that each page has of each multi-column container whose columns have scroll markers
     (glay__gen_column_markers_paged()). */
  GLAY_ColumnsOnPage * column_pages;
  size_t column_pages_count, column_pages_cap;
  GLAY_ScrollControl * column_states;
  size_t column_states_count, column_states_cap;
  uint32_t marker_states;
  /* The fragment box being made: `fragment_node` its element, NULL for none, and its number, from 1. */
  GLAY_Node fragment_node;
  uint64_t fragment_number;
  bool fragment_last; /* its style makes it the last */
  GLAY_GenWithin * within; /* styles are asked for in it (gen_within.h); NULL: what is made is in none whose contents have styles of their own */
  bool walked_again; /* the walk is in the content of an element for boxes of it after the first (GLAY_NamedFlow::trees) */
  GLAY_Mode run_mode; /* an anonymous item that holds blocks (Frame::run): an item is an independent formatting context */
  GLAY_Mode run_flex_mode, run_grid_mode; /* the content of a flex or grid container that fragment boxes divide */
  GLAY_LangTable langs;
  struct GLAY_PaintKept * paint_kept; /* what paint lists keep of the boxes until they are changed (paint.c) */
  GLAY_InlineEnv inl;       /* inline layout's: the fonts, the modes of inline-level boxes, the parts of split inline boxes */
  /* The white space of text nodes dropped at the start of a child text sequence of flex container `lead_box`, whose
     sequence may go on (glay__gen_leads_take()): each with a reference to the style it is set in. */
  TextSpace * leads;
  size_t lead_count, lead_cap;
  const GLAY_Box * lead_box;
  const GLAY_Box * split_host; /* the inline box the next block-level box breaks (glay__gen_block_target()); NULL: none */
  const GLAY_FontMetrics * metrics; /* the font-metric callbacks' record, or NULL */
  GLAY_Counters * counters; /* box generation's counters and quote depth (counters.c) */
  /* The pseudo-element whose content is being generated: where its images and text runs go (gen_image(), gen_segment()). */
  GLAY_Box * gen_box;
  GLAY_Node gen_node;
  GLAY_Pseudo gen_pseudo;
  const GMARK_CSS_Computed_Style * gen_style;
  uint64_t gen_version;
  size_t gen_images; /* the images of its content met so far */
  bool gen_flex;      /* gen_box is a flex or grid container: its text is in anonymous items */
  bool gen_split;     /* ... and an image is an item of its own, not a legacy box's, whose one item holds all */
  GLAY_Box * gen_anon; /* ... the anonymous item open now, or NULL */
  size_t gen_frame;   /* a `display: contents` one among a flex or grid container's children: the frame it is in, else SIZE_MAX */
  bool quiet;               /* box generation is only asking what an element would generate: refusals are not kept */
  bool region_asked;        /* it is asking whether a pseudo-element may be a region, which one without content makes a box to be */
  const GLAY_Box ** twin_blocks; /* the block containers whose atomic inlines get line twins once the boxes are checked */
  size_t twin_count, twin_cap;
  GMARK_CSS_Property_Id * inherited; /* the inherited properties layout or layout-inline reads (the ledger's) */
  size_t inherited_count;

  GLAY_BoxTree * boxes; /* NULL until built, and after a failed build */
  /* The page being laid out, NULL for a layout that is not in pages; and the boxes of pages, by number less 1 (NULL: not laid out
     since the boxes were made): a page's is kept, so that a page laid out again is the same box. */
  GLAY_Paging * paging;
  /** The page area of page 1, a width and a height, where the last layout was in pages: what viewport units are of (styled.h, `viewport`). */
  GLAY_Unit units[2];
  bool in_page_units;
  uint64_t units_version;
  GLAY_BoxTree * page_tree;
  GLAY_Box ** page_boxes;
  struct GLAY_PageRecord * page_records; /* as many (page_internal.h) */
  size_t page_box_count;
  /* `counter(pages)`: what the layout before found there to be, and whether this one has read it and found otherwise. */
  uint32_t page_total;
  bool page_total_read, page_total_off;
  GLAY_Counters * page_counters; /* a page's or a margin box's while it is made */
  /* The named strings and the running elements of the document in tree order (page_strings.c), when it is in pages; the first box on the page last
     asked about; the counters of a named string while its text is made; whether a running element was met; and the running element whose boxes
     are being made for a margin box, NULL for none. */
  GLAY_PageName * page_names;
  size_t page_name_count, page_name_cap;
  size_t page_name_moved; /* those that are not strings */
  const GLAY_Box * page_name_first;
  /* The texts of the ::before, ::after and ::marker pseudo-elements that are not in a box of their element (page_strings.c); `said_sorted`: by element. */
  GLAY_PseudoText ** said;
  size_t said_count, said_cap;
  bool said_sorted;
  GLAY_Counters * name_counters;
  /* What the cross-references lead to, by element, with what they show (page_refs.c); and once the last page is laid out, whether one showed what is
     not so (`refs_off`), and whether that was in the document's boxes. */
  GLAY_PageRef * refs;
  size_t ref_count, ref_cap;
  bool ref_asked; /* the boxes hold a cross-reference, one that leads nowhere included */
  size_t * ref_at; /* a table by element of `ref_slots`, a power of 2: 1 + the index in `refs` */
  size_t ref_slots;
  bool refs_off, refs_told;
  GLAY_PageUses * uses; /* the string() uses in the document's content (page_uses.c), NULL: none */
  struct GLAY_PageStrings * strings_in; /* what string() is in the running element being made for a margin box */
  bool running;     /* (or a footnote) */
  bool paged_boxes; /* the boxes were made for pages */
  GLAY_Node running_node;
  GLAY_Pseudo running_pseudo; /* or its pseudo-element */
  size_t running_pseudos;     /* how many of `page_names` are pseudo-elements */
  /* While that is a footnote (page_notes.c), the way it is shown; and by element, sorted, what the `footnote` counter is before each footnote that a page begins to count again. */
  GLAY_NoteDisplay running_note;
  struct GLAY_NoteStart * note_starts;
  size_t note_start_count;
  /* The page floats that snap and have been found near enough to an edge (page_float.c), for pages of this size. */
  struct GLAY_Snapped * snaps;
  size_t snap_count, snap_cap;
  GLAY_Unit snap_size[2];
  /* The positioned boxes that begin on an earlier page than the one that found them: those the pages being laid out are told of, and those that
     these found; and page 1 of these, how old the document was, and the version of its style (page.c, "what the pages before told"). */
  GLAY_PlacedBoxes * page_told, * page_found;
  GLAY_LayoutResult * page_first;
  bool pages_changed; /* a change was reported since page 1 was last begun */
  uint64_t page_made, page_styled;
  bool root_is_html;    /* the root is an HTML html element, in quirks mode (§3.6 fills it) */
  GLAY_Node body;       /* the document's body element, in quirks mode (§3.7 fills it); NULL for none */
  GLAY_Node turned_body; /* the body whose writing mode is the root's used one and not its computed one; NULL for none */
  GMARK_CSS_Flow icb_flow;
  Map map;
  bool rebuild;
  /* A box of the tree holds a style made from parents layout gave (the styled tree's style_with_parents): it has no
     version of its own, so the boxes are generated again at every layout (design.md §4). */
  bool parented;
  GLAY_Node * restyled;
  size_t restyled_count, restyled_cap;
  bool restyles_reported, check_restyles; /* GLAY_ContextOptions, the two of the names */
  bool release_pages;                     /* GLAY_ContextOptions::release_pages */
  bool edited;      /* an edit was told since the last layout's check of the promise (gen_list.c) */
  GLAY_Node * listed; /* the elements an edit changed the text or the children of, to be generated alone (gen_list.c) */
  size_t listed_count, listed_cap;
  uint64_t list_builds; /* GLAY_ContextStats::list_builds */
  GLAY_Counters * list_counters; /* what one element's content is counted with when it is generated alone, or NULL */
  GLAY_Node * edited_at;         /* the nodes glay__gen_lists_add() was given since the last generation of them */
  size_t edited_count, edited_cap;
  GLAY_Box ** aside;             /* the boxes of the children kept while their parent's content is generated again */
  size_t aside_count, aside_cap, aside_met;
  size_t restyled_were;          /* how many of `restyled` this layout was told of */
  bool marker_custom;            /* the marker just made has a `content` of its own */
  bool kept_lost;                /* a kept box counted otherwise than it was looked at to */
  bool points_stale;             /* some boxes' places in the counters' record are of another walk (glay__box_point()) */
  bool restyle_all; /* every style may be another than it was for a reason that is no edit's: nothing to check */
  /* The top layer at the last generation (the tree's top_layer), by node (top_read()). */
  struct TopElement * top;
  size_t top_count, top_cap;
  struct Frame * frames; /* box generation's walk: one per element whose children are being walked */
  size_t frame_cap;
  GLAY_Refusal * refusals; /* the reporting form's, of the current box tree */
  size_t refusal_count, refusal_cap;
  /* The refusals one layout has reported (report()), so that each is reported once however many sites found it: an open
     addressing table, at most half full, of which an empty slot has no feature. */
  GLAY_Refusal * reported;
  size_t reported_count, reported_cap;

  /* A run-in sequence waiting for the block box it goes into (CSS Display 3, 5): its run-in elements, in tree order,
     and that block's node; the run-in being generated there now. */
  GLAY_Node * runin;
  const GMARK_CSS_Computed_Style ** runin_text; /* for each: NULL for a run-in, the style of white space between two */
  GLAY_Pseudo * runin_before;                   /* for each: the run-in is that element's ::before, or its slot's; NONE */
  size_t runin_count, runin_cap;
  size_t runin_frame; /* the frame whose children the last of them are */
  size_t runin_top;   /* and that of the first, which is round it */
  GLAY_Node runin_target, runin_emitting;
  GLAY_Pseudo runin_target_pseudo; /* the block box's: its node's own, or a details' ::details-content */

  bool strict_diagnostics; /* GLAY_ContextOptions::strict_diagnostics */
  bool lay_out_skipped;    /* GLAY_ContextOptions::lay_out_skipped_contents */
  /* The default summary's text (GLAY_ContextOptions::details_summary), owned. */
  char * summary_text;
  size_t summary_length;
  GLAY_Box * made_box;  /* the box the last glay__gen_generated_for() made, NULL for none */
  bool group_following; /* glay__gen_generated_for() makes a marker group whose counter properties take effect later */
  /* prescan()'s stack: one entry per box whose children it is in. */
  struct Scan * scan;
  size_t scan_cap;
  /* White space among the children of the frame being walked (gen_table.c). */
  TextSpace * spaces;
  size_t space_count, space_cap;
  bool spaces_out; /* it is being given to its box now */
  GLAY_TableBoxPart gen_part; /* gen_box is this part of a table: its content is in an anonymous cell, gen_anon */

  /* A ::first-letter waiting for the first text of its element's first formatted line (CSS Pseudo 4, 3.1): its style
     (a reference; NULL for none), its element, and the frame of the block container that line is now looked for in
     (its element's, or a block box that is the first in-flow child of one it was looked for in, `fl_moved`). */
  GMARK_CSS_Computed_Style * fl_style;
  const GMARK_CSS_Computed_Style * fl_origin; /* its element's style, which its frame's box holds */
  uint64_t fl_version;
  GLAY_Node fl_node;
  GLAY_Pseudo fl_pseudo; /* ::first-letter, or the slot's ::details-content::first-letter */
  size_t fl_frame;
  bool fl_moved;
  /* Punctuation that would begin the first-letter text, a whole text run's after its white space, waiting for the text
     node after it (glay__gen_first_letter()): the run (NULL for none), how much white space is before it, and where its
     box is. */
  GLAY_Box * fl_punct;
  size_t fl_punct_skip;
  Place fl_punct_place;
  /* The text node whose data text_given() is making boxes of, and that data: a box made of a slice of it says where it is
     (glay_box_text_source()). NULL while no text node's is. */
  GLAY_Node text_node;
  const char * text_base;
  size_t text_base_length;
  Seen typo; /* the elements of the current box tree with boxes a restyle of them cannot find from their own: a
                ::first-line or ::first-letter that sets anything, or a ::scroll-marker, ::scroll-marker-group or
                ::scroll-button() */
  bool typo_scroll; /* one of those is a scroll marker, a group or a button */

  uint64_t box_builds;
  GLAY_BoxCounts retired; /* the counts of box trees already freed */

  /* Container queries (design.md §12, "Container queries"): whether the tree has the container callbacks, the source
     its styles read layout's answers from, and the answers, by node: those the styles were computed with (`cq_now`), the
     ones before them (`cq_prev`, to find a cycle) and those the last layout found (`cq_next`). */
  bool cq;
  GLAY_ContainerSource cq_source;
  CQSnap cq_now, cq_prev, cq_next;
  size_t cq_boxes; /* boxes of size and scroll-state containers in the box tree (build()) */
  bool cq_prev_valid; /* `cq_prev` holds the answers of the pass before this layout call's last */
  uint64_t cq_passes; /* layouts done again because a container answered differently */
  /* In pages (cq_page()): the answers found since page 1, `cq_whole` once the last page is among them; whether one of them is not what the
     styles were computed with, so that the pages are to be laid out again; to find a cycle, the answers the styles had when that was last done and
     those they were given; how often it has been, for pages of the size `cq_size`; and the first thing the strict form is to fail on if these pages stand. */
  CQSnap cq_found, cq_before, cq_given;
  bool cq_whole, cq_off, cq_before_valid, cq_told; /* (`cq_told`: a change of the document was reported since) */
  uint64_t cq_again;
  GLAY_Unit cq_size[2];
  GLAY_Node page_refused_node;
  const char * page_refused;

  /* What box generation asked the environment's view source (GLAY_ViewSource; `view`, the one of the layout call), and
     its answers, while `asking` (build()): asked again at each layout, an answer that changed generates the boxes again
     (view_changed()). */
  const GLAY_ViewSource * view;
  ViewAsk * asked;
  size_t asked_n, asked_cap;
  bool asking;
  /* The environment's device pixel ratio (glay__device_pixel_ratio()): the layout call's, and the one the boxes were
     made with. Every length a box keeps is in device pixels, so boxes are made again when it changes. */
  double dpr, dpr_built;
  /* The last remembered sizes the last layout found (glay_context_remembered_sizes()). */
  GLAY_RememberedSize * remember;
  size_t remember_n, remember_cap;
  /* The remembered scroll offsets the last layout used (glay_context_remembered_scrolls()). */
  GLAY_AnchorScrolls scrolls;
  /* The position options the last layout used (glay_context_position_choices()). */
  GLAY_PositionChoice * choices;
  size_t choice_count, choice_capacity;
  /* The `@position-try` names anchored() answers hold (cq_intern()). */
  char ** names;
  size_t name_count;
};

enum { LEDGER_LAYOUT = 1, LEDGER_INLINE = 2 };

typedef struct TopElement {
  GLAY_Node node;
  uint32_t index; /* in the tree's order */
} TopElement;

/** inline layout's checks refuse through here */
typedef struct InlineRefusal {
  GLAY_Context * c;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
} InlineRefusal;

typedef struct Made {
  bool makes_box;
  bool contents; /* `display: contents`: no box, and its children (a pseudo-element's content) stand in its place */
  bool list_item; /* the box is a list item (CSS Lists 3, 2) */
  bool run_in;    /* its outer display is run-in (CSS Display 3, 5): inline-level, unless it joins the block after it */
  bool inline_level; /* an inline box or an atomic inline */
  bool atomic; /* an atomic inline (CSS 2 §9.2.2): inline-level, and a block container of its own content */
  bool br;     /* an HTML `br` that is inline-level: a forced line break (forced_break()), and no box of its own */
  bool wbr;    /* an HTML `wbr` that is inline-level: a line break opportunity (break_opportunity()), and no box of its own */
  const GLAY_Mode * mode;
  GMARK_CSS_Computed_Style * style; /* a reference, when a box is made or for contents */
  uint64_t version;
  uint64_t content; /* the box's content version (a text run's text) */
  bool replaced;    /* a replaced element (design.md §12): `rep` is what its content measures, and nothing inside it is walked */
  GLAY_BoxReplaced rep;
  GLAY_HtmlRendering html; /* what the HTML rendering rules ask of the element (zero for a pseudo-element) */
  bool skips;          /* it skips its contents (CSS Containment 2, 4): they generate no boxes */
  GLAY_BoxSkip skip;   /* that, for the box (with its last remembered size), whether or not it has contents to skip */
  bool style_contain;  /* style containment (3.4): counters inside are scoped to it */
  GLAY_OutOfFlowBox oof; /* a float; or absolutely or fixed positioned, and what it was in flow */
  uint32_t top;          /* a box of the top layer: its rank in painting it (glay__box_top()); 0 for one that is not */
  bool flex;       /* a flex container: the boxes in it are its items */
  bool fieldset;   /* an HTML fieldset's box, and its rendered legend (box_internal.h) */
  bool textarea;   /* a `textarea` element's box, never a line-clamp container (box_internal.h) */
  bool compressible; /* a compressible form control's box (box_internal.h) */
  bool slider;       /* and a slider's */
  bool legend;
  GLAY_TableBoxPart part; /* what it is of a table; a table's element is the WRAPPER, whose grid is made with it */
  GenMath math;           /* a box of a formula, of the element `math_box` says */
  GLAY_BoxMath math_box;
  bool math_table; /* the table wrapper box of an `mtable`, which `math_box` says; `math` is a table's children's: none */
  bool math_cell;  /* a cell that is an `mtd`'s: its children are in an anonymous row */
  bool frameset;   /* an HTML frameset's (glay__gen_frameset_boxes()) */
  bool columns;    /* a multi-column container: its content goes into a box of its own in it (glay__gen_columns_box()) */
  bool running;    /* a running element of a document in pages: no box where it is */
  bool footnote;   /* a footnote of one: no box where it is but its ::footnote-call's */
  bool floated;    /* a page float of one: no box where it is */
} Made;

/** One element whose children the walk is in. A block container's frame is where its inline content's inline
    formatting context is kept: its own box, or, when it also has block-level children (it is "mixed"), the anonymous
    block box open now (CSS 2 §9.2.1.1). An inline box's frame holds its part in the open one; a `display: contents`
    element's has no box, and its children go where its parent's would. */
typedef enum FrameKind { FRAME_BLOCK = 0, FRAME_INLINE, FRAME_CONTENTS } FrameKind;

/** A frame that is of no element's box, pushed where what the walk meets goes into a named flow, or makes no box (gen_region.h). */
typedef enum FrameAside {
  FRAME_HERE = 0,
  FRAME_FLOW,   /* the flow root of `flow`, for one element or for one element's content */
  FRAME_FLOWED, /* on that: the element whose content it is, in place of which that stands, as `display: contents` has it */
  FRAME_ROOTS,  /* the box round the fragment boxes of the root element, which is all it is for */
  FRAME_UNSEEN  /* the subtree of `node` makes no box, but what is in it and goes into a flow does */
} FrameAside;

/** What box generation keeps between two items of one block container, set aside while the walk is in a named flow. */
typedef struct GenPending {
  TextSpace * leads;
  size_t lead_count, lead_cap;
  const GLAY_Box * lead_box;
  TextSpace * spaces;
  size_t space_count, space_cap;
  GLAY_Node * runin;
  const GMARK_CSS_Computed_Style ** runin_text;
  GLAY_Pseudo * runin_before;
  size_t runin_count, runin_cap, runin_frame, runin_top;
  GLAY_Node runin_target;
  GLAY_Pseudo runin_target_pseudo;
  /* Where the flow is of fragment boxes: what the context is `within` outside it, and the counters to go back to. */
  bool of_boxes;
  GLAY_GenWithin * within;
  GLAY_CounterMark * mark;
} GenPending;

typedef struct Frame {
  GLAY_Node node;
  FrameKind kind;
  GLAY_Box * box;                        /* block: its box, or the column flow in it; inline: its part open now; contents: NULL */
  GMARK_CSS_Computed_Style * contents;   /* contents: its style, a reference */
  const GMARK_CSS_Computed_Style * style; /* the style text directly in it is set in */
  bool list_item;                        /* the element is a list item, so it has a ::marker (CSS Lists 3, 3.1) */
  size_t block;                          /* the index of its block container's frame (a block frame's own) */
  uint32_t gen;                          /* inline: the anonymous block its part is in */
  bool split;                            /* inline: a block-level box has broken it */
  /* a block frame's */
  bool flex;           /* its box is a flex container, whose children are its items */
  bool legacy;         /* ... a legacy `-webkit-box`, whose inline-level content goes into anonymous items */
  GenMath math;        /* its box is of a formula (Made::math) */
  bool mixed;          /* it has block-level children: its inline content goes into anonymous block boxes */
  GLAY_Box * anon;     /* the anonymous block box open now, or NULL */
  GLAY_Box * run;      /* a legacy box's: the anonymous item open now, where a block-level box inside an inline box has made it
                          hold blocks (glay__gen_block_target()): the anonymous blocks of its inline content go into it; else NULL */
  uint32_t anon_gen;   /* how many it has opened */
  int ifc;             /* its inline formatting context: 0 not yet asked, 1 settable, 2 refused */
  bool any_inline;     /* an inline-level box has gone into it (or the open anonymous block) */
  /* a contents frame's: its style asked about as the style of text (0 not yet, 1 settable, 2 refused) */
  int text_ok;
  /* the "align descendants" of the HTML rendering rules in force for its children (glay__box_html()) */
  GLAY_HtmlAlign align;
  bool skips;         /* its contents are skipped (Made) */
  bool style_contain; /* it has style containment (Made) */
  /* The box of an HTML details' shadow tree it is (Kids): its node's own (NONE), the ::details-content or the default
     summary. */
  GLAY_Pseudo pseudo;
  bool details;      /* its element is an HTML details, whose children are its summary and its ::details-content */
  GLAY_Node summary; /* a details', or its ::details-content's: the details' first summary child, or NULL */
  /* What being directly in this frame says of a box (glay__gen_place_of()): made from the frame under it as it is pushed, so that
     asking takes no walk down the stack. */
  const GMARK_CSS_Computed_Style * inline_in; /* the nearest inline box's style, or NULL for the root inline box */
  const GMARK_CSS_Computed_Style * shifted;   /* Place::shifted */
  bool ruby, annotation;                      /* Place::ruby, Place::annotation */
  bool inlinifies; /* what being in it says of an in-flow box (Place::inlinifies) */
  struct FlState * fl_saved; /* an out-of-flow box's: the ::first-letter pending outside it, or NULL */
  /* CSS Overflow 5. A scroll container's frame: its ::scroll-marker-group box, NULL for none, to which the markers of
     what it scrolls go, with what that box's own frame would keep between them. */
  bool scroller;    /* its box is a scroll container */
  /* marker_scroller()'s answer for a box below this frame, by the box's position (static, absolute, fixed); unset 0,
     otherwise 2 more than the index, or 1 for none. */
  size_t marker[3];
  bool group_after; /* the group follows it, so its counter properties take effect as the frame is left */
  GLAY_Pseudo group_pseudo;
  GLAY_Box * group, * group_anon;
  uint32_t group_anon_gen;
  int group_ifc;
  bool group_any_inline;
  /* Tables (gen_table.c). A box that only parts of a table may be children of (a grid, a row group, a row, a column
     group) has two frames, one on the other: its own, with `part`, and its slot, a block container's, whose box is the
     anonymous cell open now, where everything that is no part goes. Both are of the same children, and are pushed and
     left together. What follows is of the slot, or of a block or inline frame. */
  GLAY_TableBoxPart part;
  size_t base;       /* the nearest frame from this one down that is no `display: contents` element's */
  bool slot;
  bool cell;         /* a slot's: the anonymous cell is open, and is its box; else its box is the one it is the slot of */
  GLAY_Box * row;    /* a slot's: the anonymous row open in the grid or the row group, or NULL */
  GLAY_Box * grid;   /* the grid of the anonymous table open among its children, or NULL */
  GLAY_Box * grid_row; /* and the anonymous row open in that */
  unsigned groups;   /* a grid's frame: the table has a header group (1), a footer group (2); of its own children */
  unsigned grid_groups; /* and of the anonymous table's */
  bool item;         /* a child of it has made a box, or is text that is not white space */
  bool after_part;   /* and the last such is a part of a table */
  FrameAside aside;
  size_t flow;          /* a FRAME_FLOW's: which */
  size_t flow_was_at;   /* and GLAY_NamedFlow::at before it */
  bool aside_last;      /* a FRAME_FLOW's or FRAME_UNSEEN's: it stands for all the children of the frame under it; else for one */
  GenPending * pending; /* a FRAME_FLOW's: what was set aside */
  GenPending * waiting; /* a run-in sequence waiting for a box this element is not, set aside while the walk is in it */
  /* An element that goes into the flow its inline boxes are in comes after them (CSS Regions 1, "flow-into"): what of it makes a block waits
     until the outermost of those, just above the flow's root, is left. */
  GLAY_Box * held;      /* that inline frame's: an anonymous box, not in the tree's boxes, with what waits; else NULL */
  GLAY_Box * held_anon; /* and the anonymous block open at its end, or NULL, */
  bool held_any_inline; /* Frame::any_inline */
  uint32_t held_gen;    /* and Frame::anon_gen for what comes after it */
  size_t held_by;       /* a FRAME_FLOW's: 1 more than the index of that inline frame; 0 for none */
  GLAY_Box * held_mark; /* and the last child the root had before it */
  uint64_t fragment;    /* a fragment box's: its number */
  bool fragment_more;   /* and there is one after it */
  bool own_content;     /* a FRAME_FLOWED's: of the element's own flow, so its ::before and ::after are in it */
  /* What the element's content does to counters and quotes (frame_closed()): the element's box, and where the walk stood
     before the element's own counter properties and after them. */
  GLAY_Box * element;
  uint64_t entered;
  GLAY_CounterStand inside;
  bool inside_set;
  uint64_t births, absent, quoted; /* and before its own counter properties */
} Frame;

/** What a box's children are, in the order its boxes are generated (CSS Display 3's box tree, over the flat tree): an
    element's, its children; an HTML details' (the HTML Standard's rendering, "The details and summary elements": "an
    internal shadow tree with three child elements"), the first slot, which "is expected to take the details element's
    first summary element child" or holds "the default summary" when it has none, then the second, the
    ::details-content, which "is expected to take the details element's remaining descendants" (the third, a style
    sheet, makes no box); the ::details-content's, those children but the summary, in tree order; the default
    summary's, its text alone (the layout context's), which the walk gives when it enters it. A slot element is
    `display: contents` (the Standard's `slot { display: contents; }`), so the summary is a child of the details' box;
    the ::details-content's display is its own style's. An item is a node and the pseudo-element of it: an element or
    text node (NONE), or the details' DETAILS_CONTENT or DEFAULT_SUMMARY. */
typedef struct Kids {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  bool details;
  GLAY_Node summary;
  bool bare;   /* there is no ::before or ::after round them */
  bool all;    /* those that go into a named flow are among them, and those of a region */
  size_t flow; /* 1 more than the named flow whose content they are: its elements, those of others with `flow-into: content` too */
} Kids;

/** A pending ::first-letter set aside while the walk is in an out-of-flow box, whose text is on no line of the box the
    letter waits for (CSS Pseudo 4, 2.3: its first formatted line is of its in-flow content). */
typedef struct FlState {
  GMARK_CSS_Computed_Style * style;
  const GMARK_CSS_Computed_Style * origin;
  uint64_t version;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  size_t frame;
  bool moved;
  GLAY_Box * punct;
  size_t punct_skip;
  Place punct_place;
} FlState;

/** One box prescan() is in: its kids and the item it is at. */
typedef struct Scan {
  Kids kids;
  GLAY_Node at;
  GLAY_Pseudo at_pseudo;
  int stage;      /* at its ::before, its kids, its ::after, or past them (glay__gen_run_mixed()) */
  bool in_inline; /* an inline box is around the kids */
  bool inlinifies; /* as Place::inlinifies, by the inline boxes the scan has entered */
} Scan;

/* ---- context.c ---- */

GLAY_Box * glay__gen_map_get(const Map * m, GLAY_Node node);

unsigned glay__gen_seen_get(const Seen * m, GLAY_Node node);
bool glay__gen_seen_add(const GLAY_Allocator * a, Seen * m, GLAY_Node node, unsigned bits);
void glay__gen_seen_clear(const GLAY_Allocator * a, Seen * m);
void glay__gen_seen_delete(const GLAY_Allocator * a, Seen * m, GLAY_Node node);
/** GLAY_ContextOptions::check_restyles: ::GLAY_ERR_INVALID where an element box's style version moved unreported (gen_list.c). */
GLAY_Result glay__gen_restyles_check(GLAY_Context * c, GLAY_Error * error);
/** Walk the counters past kept box `box`, met where it goes; `*stays` false where it cannot stay, and it is freed. */
GLAY_Result glay__gen_kept_counts(GLAY_Context * c, GLAY_Box * box, bool * stays, GLAY_Error * error);
/** Keep that `node`'s text or child list changed; false where it cannot be kept, so that all boxes are to be made. */
bool glay__gen_lists_add(GLAY_Context * c, GLAY_Node node, bool text);
/** Make `listed` the elements whose boxes' content is to be generated again, or set `rebuild` where all boxes are. */
GLAY_Result glay__gen_lists_plan(GLAY_Context * c, GLAY_Error * error);
/** Whether the restyle of `node` needs nothing: it is generated again with a list, or is no longer in the document. */
bool glay__gen_lists_hold(const GLAY_Context * c, GLAY_Node node);
/** Generate what glay__gen_lists_plan() left, or set `rebuild` where all boxes are to be made after all. */
GLAY_Result glay__gen_lists_build(GLAY_Context * c, GLAY_Error * error);
void glay__gen_map_delete(Map * m, GLAY_Node node);
/** The walk below box `root_box` of element `root`: the root element's, or with `list_flow`, the box's own flow, that of
 *  an element whose content is generated again alone. */
GLAY_Result glay__gen_walk(GLAY_Context * c, GLAY_Node root, GLAY_Box * root_box, const Made * root_made, const GMARK_CSS_Flow * list_flow,
    GLAY_Error * error);

static inline GLAY_Result glay__gen_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/** One refusal: the strict form fails with it; the reporting form keeps it (reported at each layout). */
GLAY_Result glay__gen_refuse(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error);

/** The index of `n` in the top layer, from 1; 0 for one that is not in it. */
uint32_t glay__gen_top_index(const GLAY_Context * c, GLAY_Node n);

GLAY_Result glay__gen_ledger(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, int roles,
    GLAY_Error * error);

GLAY_Result glay__gen_inline_refuse(void * user, const char * feature, const char * step, GLAY_Error * error);

/** `hyphens: auto` on the style of element `node` (or a pseudo-element of it), in a language the context has no
    hyphenation patterns for (text.c). An anonymous box's language is its parent element's, which is checked there. */
GLAY_Lang glay__gen_node_lang(const GLAY_Context * c, GLAY_Node node);

/** A block container's style set as an inline formatting context's root inline box: its inline properties and what
    its paragraph takes. `*settable` false: its inline content cannot be set (refused). */
GLAY_Result glay__gen_container_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, bool * settable, GLAY_Error * error);

/** A box's used flow: the root's is the principal writing mode (CSS Writing Modes 4, 8), every other box's its own. */
GMARK_CSS_Flow glay__gen_box_flow(const GLAY_Context * c, const GLAY_Box * box);

/** An inline box: its content is set in the inline formatting context of `place`. */
GLAY_Result glay__gen_inline_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * parent_flow, const Place * place, bool * ok, GLAY_Error * error);

/** Whether a box of `style` (n's) is a scroll container laid out here: one whose overflow did not go to the viewport. */
bool glay__gen_scrolls_here(const GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style);

/** What the caller measured, checked and kept whole, with the default object size of CSS Images 3, 4.3 (300px by 150px, the
    size CSS 2 §10.3.2 and §10.6.2 end on). */
GLAY_Result glay__gen_take_replaced(const GLAY_Replaced * given,
    bool anonymous, GLAY_BoxReplaced * out, GLAY_Error * error);

/** Whether a keyword of `v`, a display value, is `word`. */
bool glay__gen_display_has(const GMARK_CSS_Value * v, const char * word);

/** element_in(), a failure of which is about the element. */
GLAY_Result glay__gen_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Flow * parent_flow,
    bool is_root, GLAY_FillQuirk fill, const Place * place, Made * out, GLAY_Error * error);

/** The same for the floated ::first-letter `pseudo` of `n`, in `style` and not in the one the styled tree gives it alone (it
    inherits from the box its text is in). */
GLAY_Result glay__gen_float(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style, uint64_t version,
    const GMARK_CSS_Flow * parent_flow, const Place * place, Made * out, GLAY_Error * error);

/* ---- gen_table.c ---- */

/** What the `display` of a table or one of its parts makes of an element or pseudo-element, `display->table` being its
    role: `display->kind` and `out->part` are set. The kind stays ::GLAY_DISPLAY_REFUSED after a refusal that was
    reported, and then there is no box. `replaced`: it is a replaced element. */
GLAY_Result glay__gen_table(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool replaced,
    const Place * place, GLAY_DisplayRead * display, Made * out);

/** Whether a box of `part` is laid out by its table, and what is in it are parts too: all but a cell's and a caption's. */
static inline bool glay__gen_tabular(GLAY_TableBoxPart part) {
  return part != GLAY_TABLE_BOX_NONE && part != GLAY_TABLE_BOX_CELL && part != GLAY_TABLE_BOX_CAPTION;
}

/** Whether a box of `part` is one of a table's rows, columns, groups and cells, which are not block-level. */
static inline bool glay__gen_table_inner(GLAY_TableBoxPart part) {
  return part >= GLAY_TABLE_BOX_ROW_GROUP && part != GLAY_TABLE_BOX_CAPTION;
}

/** Whether element `n` is a form control whose inner display type "is always 'flow-root'" (HTML, "Form controls"); `input` is
    its GLAY_HtmlRendering::input, for a checkbox, a radio button and an image button are none. */
bool glay__gen_control(const GLAY_Context * c, GLAY_Node n, GLAY_HtmlInput input);

/** Whether a `display` of `role` is a part of a table: not a table, nor none of one. */
bool glay__gen_table_part(GLAY_TableRole role);

/** Whether a box of `part` may be a child of one of `parent`: with a cell anywhere but in a row, it cannot. */
bool glay__gen_table_proper(GLAY_TableBoxPart parent, GLAY_TableBoxPart part);

/** The mode of a box of `part`. */
const GLAY_Mode * glay__gen_table_mode(const GLAY_Context * c, GLAY_TableBoxPart part);

/** Whether frame `fi`'s children are a column group's, of which only columns make boxes. */
bool glay__gen_table_columns_only(const GLAY_Context * c, size_t fi);

/** Where the scan of the children of a frame begins (glay__gen_run_mixed()). */
enum { SCAN_BEFORE = 0, SCAN_KIDS, SCAN_AFTER, SCAN_END };

/** A box is about to be made of `n` (`pseudo`), among the children of frame `fi`: the anonymous boxes of a table that go
    around it are opened, those it ends are closed, and the white space before it goes to its box or is dropped. For a
    part of a table `*parent` is the box it goes into, else NULL: its frame says where, as always. */
GLAY_Result glay__gen_table_item(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo pseudo, Made * made, GLAY_Box ** parent,
    GLAY_Error * error);

/** The local name of an element of the MathML namespace; NULL for any other, and where the tree names none (gen_math.c). */
const char * glay__gen_math_name(const GLAY_Context * c, GLAY_Node n);

/** The same as glay__gen_table() of an element with a math `display`: `display` becomes that of a block container, block-level or atomic, and `out` says what it is; or it is refused, and
    `display` stays ::GLAY_DISPLAY_REFUSED. */
GLAY_Result glay__gen_math(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_DisplayRead * display, Made * out, GLAY_Error * error);

/** `out` is a part of a table (glay__gen_table() has said so) and of element `n` of MathML: write in it what a formula has
    of the element beside CSS. `*ok` false: refused. */
GLAY_Result glay__gen_math_table(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, Made * out, bool * ok,
    GLAY_Error * error);

/** Box `b` is `made`'s, a box of a formula: that is written in it. `*in`: the box its children go into, an anonymous row
    where the element's children are in one. */
GLAY_Result glay__gen_math_box(GLAY_Context * c, const Made * made, GLAY_Box * b, GLAY_Box ** in, GLAY_Error * error);

/** The element makes no box of anything in it: an `mspace`, which "represents a blank space". */
bool glay__gen_math_empty(const Made * made);

/** What `b` is to its children. */
GenMath glay__gen_math_of(const GLAY_Box * b);

/** An anonymous `mrow` box in `parent`, which every child of the element goes into (MathML Core, "Anonymous <mrow> boxes"). */
GLAY_Result glay__gen_math_anonymous_row(GLAY_Context * c, GLAY_Box * parent, GLAY_Box ** out, GLAY_Error * error);

/** `b` is a box: where it is the outermost of a formula, find what the boxes in it are (embellish_internal.h). */
void glay__gen_math_embellish(GLAY_Box * b);

/* ---- elementary math (gen_math_stack.c) ---- */

/** What the element `name` is in the stack that `b`, a box of a formula that is in flow and is `made` as `element`, is in: a part of it, or
    `element`. */
GLAY_MathElement glay__gen_math_part(const GLAY_Box * parent, const char * name, GLAY_MathElement element);
/** The `decimal_point` of what is in `parent`: its own, or through the cells and rows of an `mtable`, the table's. */
const GLAY_Box * glay__gen_math_decimal_point_of(const GLAY_Box * parent);
/** And of the box `b` of a formula, which may give one. */
GLAY_Result glay__gen_math_decimal_point(GLAY_Context * c, const GLAY_Box * b, GLAY_BoxMath * math, GLAY_Error * error);
/** What of the `mlongdiv` `n` says which of its children are rows. */
GLAY_Result glay__gen_math_division(GLAY_Context * c, GLAY_Node n, GLAY_BoxMath * math, GLAY_Error * error);
/** Whether the contents of `b` make no boxes: it is an `msline` in a stack. */
bool glay__gen_math_line(const GLAY_Box * b);
/** Whether `b` is an `mn` whose text is split into digits. */
bool glay__gen_math_number(const GLAY_Box * b);
/** The digits of `s`, `len` bytes of text node `n`, as children of the number `b`: an anonymous token for each grapheme cluster that is no
    white space. */
GLAY_Result glay__gen_math_digits(GLAY_Context * c, GLAY_Box * b, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

/** The same of text: `*taken` when it makes no box, or waits for the one after it. */
GLAY_Result glay__gen_table_text(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, bool * taken, GLAY_Error * error);

/** The same of the content of a `display: contents` pseudo-element. */
GLAY_Result glay__gen_table_content(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_Error * error);

/** The children of frame `fi` are at their end. */
GLAY_Result glay__gen_table_end(GLAY_Context * c, size_t fi, GLAY_Error * error);

/** Box `b` is `made`'s: what it is of its table is written in it, and a table's grid is made in it. `*in`: the box its
    children go into. */
GLAY_Result glay__gen_table_box(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const Made * made, GLAY_Box * b,
    GLAY_Box ** in, GLAY_Error * error);

/** Make the box all the content of `b`, a multi-column container's box, goes into: its column flow (multicol.c), an anonymous box of
    `b`'s own style. `*in`: that box. */
GLAY_Result glay__gen_columns_box(GLAY_Context * c, GLAY_Box * b, GLAY_Box ** in, GLAY_Error * error);

/** An anonymous row or cell of a table, appended to its part `parent`. */
GLAY_Result glay__gen_table_anonymous(GLAY_Context * c, GLAY_Box * parent, GLAY_TableBoxPart part, GLAY_Box ** out,
    GLAY_Error * error);

/** The root's ::scroll-marker-group that follows its content, box `group`, moved after all of it. */
GLAY_Result glay__gen_scroll_group_last(GLAY_Context * c, GLAY_Box * group, GLAY_Error * error);

/** Push the slot of frame `count - 1`, a part's (Frame::slot). */
GLAY_Result glay__gen_table_slot(GLAY_Context * c, size_t count, GLAY_Error * error);

/** The anonymous cell for the content of a pseudo-element that is the part `gen_part` of a table. */
GLAY_Result glay__gen_table_gen_cell(GLAY_Context * c, GLAY_Box ** out, GLAY_Error * error);

/** Drop the white space that waits. */
void glay__gen_table_clear(GLAY_Context * c);

/** Whether the run of children of frame `fi` that go into one anonymous cell in a part `in`, from `stage` on (from `n`,
    with SCAN_KIDS), has a block-level box in it, by the predicate prescan() asks. Asked quietly. */
GLAY_Result glay__gen_run_mixed(GLAY_Context * c, size_t fi, int stage, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_TableBoxPart in,
    bool * mixed, GLAY_Error * error);

/** Text node `n` as text of frame `fi` in `style`. */
GLAY_Result glay__gen_text_styled(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error);

/** Whether an element is the HTML element of a local name. */
bool glay__gen_html_named(const GLAY_Context * c, GLAY_Node n, const char * name);

/** What an HTML `frameset` that is not in another generates (frameset.c), whatever its `display`: `out` takes the reference to
    `style` when a box is made. */
GLAY_Result glay__gen_frameset(GLAY_Context * c, GLAY_Node n, GMARK_CSS_Computed_Style * style, uint64_t version, bool is_root,
    const Place * place, Made * out, GLAY_Error * error);
/** Its boxes and those of all its frames, into `parent` (glay__gen_block_target()) from the walk's depth `count`. It takes
    the reference `made` holds. */
GLAY_Result glay__gen_frameset_boxes(GLAY_Context * c, size_t count, GLAY_Node n, const Made * made, GLAY_Box * parent, GLAY_Error * error);

/** Whether `n` is an HTML details, and its first summary child. */
bool glay__gen_details_of(const GLAY_Context * c, GLAY_Node n, GLAY_Node * summary);

/** The ::before, ::after or ::marker (`which`) of the box of pseudo-element `owner` of an element: the element's own
    (::GLAY_PSEUDO_NONE), a details' ::details-content, which takes the pseudo-elements an element does (CSS Pseudo 4,
    9.4: an element-backed pseudo-element), or a details' default summary, a list item with a ::marker; NONE where it
    has none. */
GLAY_Pseudo glay__gen_pseudo_of(GLAY_Pseudo owner, GLAY_Pseudo which);

GLAY_Result glay__gen_push(GLAY_Context * c, size_t count, const Frame * frame, GLAY_Error * error);

/** Whether `style` reads the size of its own block axis, or its parent's, in a way a definite size changes the answer to
    (glay__box_block_dependent()): a percentage or a calculation of one, or a stretch, in a size, a gap, a flex basis or an inset.
    Anything it cannot read is taken to. */
bool glay__gen_style_block_dependent(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style);

GLAY_Result glay__gen_append(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const Made * made,
    GLAY_Box ** out, GLAY_Error * error);

/** A box whose style is another's: an anonymous block box (its parent's), a text run's (its element's), the later part
    of a split inline box (its element's). It takes its own reference. */
GLAY_Result glay__gen_append_sharing(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const GLAY_Mode * mode,
    const GMARK_CSS_Computed_Style * style, uint64_t version, uint64_t content, GLAY_Box ** out, GLAY_Error * error);

/** The inline formatting context of block frame `block`, asked about once: its style as the root inline box's. */
GLAY_Result glay__gen_ensure_ifc(GLAY_Context * c, size_t block, bool * settable, GLAY_Error * error);

/** Where inline-level content of frame `fi` goes: the block container's box, or its anonymous block box (opened when none
    is), and inside it the inline boxes the frames above are, each continued in a new part when a block-level box has
    broken it since (CSS 2 §9.2.1.1). */
GLAY_Result glay__gen_inline_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error);

/** Where a block-level box of frame `fi` goes: its block container's box, after the anonymous block box open now, which
    it closes, breaking every inline box it is inside. In a legacy box a box inside an inline box ends no item: the item is
    the whole run, and holds the box between the anonymous blocks of what is before and after it, as a block container
    does (both pinned browsers). */
GLAY_Result glay__gen_block_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error);

/** Text of frame `fi` is about to be generated. In a flex container with no anonymous item open, the white space kept before
   it is of its child text sequence, which is not white space alone and so is rendered whole (CSS Flexbox 1, 4): it begins
   the item. */
GLAY_Result glay__gen_leads_take(GLAY_Context * c, size_t fi, GLAY_Error * error);

/** Forget the white space kept where an anonymous flex item might begin: something other than text has come after it, so that
    it was a text sequence of its own, which is not rendered. */
void glay__gen_leads_drop(GLAY_Context * c);

Place glay__gen_place_of(const GLAY_Context * c, size_t fi);

/** Whether the `content` of a pseudo-element of `style` is empty strings alone, which make no text. */
bool glay__gen_no_content(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style);

/** The style of `node` (`pseudo`) made from `parent` and `first_line_parent` (the styled tree's style_with_parents), for a
    box that does not inherit from its parent in the tree. The caller has checked that the tree has the callback. */
GLAY_Result glay__gen_parented_style(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, GLAY_Error * error);

/** Whether a pseudo-element's style sets anything: a declaration won in its cascade. One with no cascade (a style made
    from a block) is taken to. */
bool glay__gen_sets_anything(const GMARK_CSS_Computed_Style * s);

/** The ::first-line, and the ::first-letter, of a block container whose box is `pseudo`'s: its element's, or for a
    details' slot (::details-content) the slot's own, which CSS Pseudo 4, 9.4 gives an element-backed pseudo-element as
    it does an element. */
GLAY_Pseudo glay__gen_line_pseudo_of(GLAY_Pseudo pseudo);

/** Box `box`, whose text is the `len` bytes at `s`, says where in the text node being generated they are, when they are a
    slice of its data; else that they are not. */
void glay__gen_text_source(GLAY_Context * c, GLAY_Box * box, const char * s, size_t len);

/** The text of frame `fi` as a text run, in `style` (`*out`, when given, the run). */
GLAY_Result glay__gen_text_run(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box ** out, GLAY_Error * error);

GLAY_Result glay__gen_text_append(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

/** The same for the element `origin` of style `origin_style`, whose pseudo-element goes where frame `count - 1`'s children
    go: its own frame, or (`moved`) the block box its run-in ::before has moved into. */
GLAY_Result glay__gen_generated_for(GLAY_Context * c, size_t count, GLAY_Node origin, const GMARK_CSS_Computed_Style * origin_style,
    GLAY_Pseudo pseudo, bool moved, GLAY_Error * error);

GLAY_Result glay__gen_principal(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style, GMARK_CSS_Flow * out,
    GLAY_Error * error);

/** The checks box generation makes once every text is known, over box `top` and the boxes in it (the box tree's root's,
    and a line twin's, line_twin()): the inline boxes whose edges layout-inline would lose, and the rest. `count`: count
    the query containers. */
GLAY_Result glay__gen_check_boxes(GLAY_Context * c, GLAY_Box * top, bool count, GLAY_Error * error);

/** Lay the box tree out in the initial containing block; with `only_kept`, `*out` is NULL where nothing kept answers that. */
GLAY_Result glay__gen_lay_out(GLAY_Context * c, const GLAY_Environment * env, bool only_kept, GLAY_LayoutResult ** out, GLAY_Error * error);

/* ---- gen_letter.c ---- */

void glay__gen_fl_cancel(GLAY_Context * c);

/** Set the pending letter aside into `*out` (NULL where there is none). */
GLAY_Result glay__gen_fl_suspend(GLAY_Context * c, FlState ** out, GLAY_Error * error);

/** Take up again the letter `s` set aside (NULL: none), what is pending now being the box's own, which ends with it. */
void glay__gen_fl_resume(GLAY_Context * c, FlState * s);

GLAY_Result glay__gen_first_letter(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

/** Where the first-letter text of `s`, the text of element `n` of the style `style`, is; false where it has none. */
bool glay__gen_first_letter_in(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s, size_t length, size_t * start, size_t * end);
/** Text run `run` of generated content, in `*at`, while a ::first-letter waits: its text looked in as a text node's is
    (first_letter_in()). White space that collapses is passed over, as text_given() passes it. */
GLAY_Result glay__gen_first_letter_run(GLAY_Context * c, GLAY_Box * run, const Place * at, GLAY_Error * error);

/** Free the styles of `top` and of what is in it. */
void glay__gen_free_styles(GLAY_Box * top);
/** Free `tree` (NULL: nothing), a box tree beside the document's (of a margin box, or of footnotes), which goes while the document's stays: its
    styles, and all that the context keeps by the address of a box. */
void glay__gen_tree_drop(GLAY_Context * c, GLAY_BoxTree * tree);

/* ---- gen_line.c ---- */

/** The next box after `b` in a pre-order walk of the subtree of `top`, or NULL. */
const GLAY_Box * glay__gen_next_in(const GLAY_Box * b, const GLAY_Box * top);

/** The twins of the atomic inlines in the inline content of block container `a`, whose first formatted line a
    ::first-line styles (line_twin()). */
GLAY_Result glay__gen_line_twins(GLAY_Context * c, const GLAY_Box * a, GLAY_Error * error);

/** What a ::first-line kept for the layout cannot style, found once the boxes are known (CSS Pseudo 4, 2.3 and 2.4):
    a block on the line in another font, and on the line an atomic inline or a box that sets what it sets. The ::first-line
    of a block whose first formatted line is that of a block inside it with one of its own styles nothing. */
GLAY_Result glay__gen_first_line_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error);

/* ---- gen_marker.c ---- */

GLAY_Result glay__gen_content_refuse(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error);

/** The image symbols of a counter representation (glay__counters_finish()): "Images are rendered as inline replaced
    elements. The default object size of an image counter symbol is a 1em by 1em square" (CSS Counter Styles 3, symbols).
    Text run `run` keeps the text before the first image; after it come each image, an anonymous inline replaced element
    of the run's pseudo-element, and the text up to the next, a text run of its own. An image symbol's text is its
    `<image>` serialized, which is read back as the value of `list-style-image`, whose grammar is `<image>` or `none`; an
    invalid image makes none (CSS Images 3, 2.2). */
GLAY_Result glay__gen_counter_images(void * user, GLAY_Box * run, const GMARK_CSS_Counter_Text * text, GLAY_Error * error);

/** Make `g` the content of pseudo-element box `box`: where its images and text runs go. */
void glay__gen_begin(GLAY_Context * c, GLAY_GenContent * g, GLAY_Box * box, uint64_t version);

/** A ::before's or ::after's content while a ::first-letter waits: "if an element has in-flow ::before or ::after
    content, the first-letter text is selected from the content of the element including that generated content" (CSS
    Pseudo 4, 3.2). Its text went to text runs in `parent` after `prev` (glay__counters_pseudo() with `runs`, from target
    `from`), with its images between them; the text is set now (glay__counters_settle()), quotes and counters as they
    would be at the end of the walk, and each run is looked in as a text node is, in `*at`. An image before any letter is
    in-flow content before it: there is none (3.2). A text that reads a reversed counter whose starting value is not
    known yet is set at the end of the walk, and the box generation is done again with those values
    (glay__counters_again()), when it is set now. */
GLAY_Result glay__gen_first_letter_generated(GLAY_Context * c, GLAY_Box * parent, GLAY_Box * prev, size_t from, const Place * at,
    GLAY_Error * error);

/** The ::marker of a list item (CSS Lists 3, 3): the element of frame `fi` (`item` NULL), or that element's ::before or
    ::after box `item` (`pseudo` ::GLAY_PSEUDO_BEFORE_MARKER or ::GLAY_PSEUDO_AFTER_MARKER), whose style is `originating`.
    It is the list item's first child, before its ::before. Only text-combine-upright, unicode-bidi, direction, content
    and the animation and transition properties apply to a marker box (3.1.1), so neither its display nor its counter
    properties are read.
    - `list-style-position: inside` (and `outside` on an inline list item, which is the same, 3.5): an inline box at
      the start of the list item's inline content, checked as one is.
    - `outside`: a block container whose inline formatting context is its text, laid out and placed by its list item
      (block.c). It joins the list item's first line box when that is the list item's own (inline.c's hosted_marker()),
      making it when the list item has no other content, so the list item's inline formatting context is asked for. */
/** The content of `marker`, the outside marker of list item box `item` that is kept (gen_list.c), written from the
    counters as they now are, the item's own done. */
GLAY_Result glay__gen_marker_again(GLAY_Context * c, GLAY_Box * item, GLAY_Box * marker, GLAY_Error * error);
GLAY_Result glay__gen_marker(GLAY_Context * c, size_t fi, GLAY_Box * item, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * originating,
    GLAY_Error * error);

/* ---- gen_scroll.c ---- */

extern const GLAY_Pseudo glay__gen_scroll_boxes[5];

/** `scroll-marker-group` of a scroll container's style: 0 none, 1 before, 2 after. */
int glay__gen_group_wanted(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style);

/** Whether the box an element (`owner`: itself, or its ::details-content) makes is a scroll container, which has a
    ::scroll-marker-group and ::scroll-button()s. An inline box and a replaced element are none. */
bool glay__gen_scroll_container_made(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo owner, const Made * made);

/** Whether a box the scroll container `at` (of style `style`) puts beside its own, or inside it for the root, is a block
    box, which the box they go into then holds among its inline content. Asked quietly, of the predicate the walk uses. */
GLAY_Result glay__gen_scroll_boxes_block(GLAY_Context * c, GLAY_Node at, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, const Place * place, bool * mixed,
    GLAY_Error * error);

/** The boxes of the scroll container `origin` that precede its content: its ::scroll-marker-group, made now so that the
    markers of what it scrolls have somewhere to go whichever side of it the group is on, and its four
    ::scroll-button()s. They go where the children of frame `count - 1` go: the container's parent, or the container
    itself for the root. A group that precedes is first, as CSS Overflow 5 orders them; one that follows is `*group` for
    the caller to make after the container (group_following set). */
GLAY_Result glay__gen_scroll_group(GLAY_Context * c, size_t count, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, bool following, Frame * into, GLAY_Error * error);

GLAY_Result glay__gen_scroll_buttons(GLAY_Context * c, size_t count, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, GLAY_Error * error);

/** The counter properties of a marker group that follows its originating element, which take effect after it. */
GLAY_Result glay__gen_scroll_group_left(GLAY_Context * c, const Frame * f, GLAY_Error * error);

/** The ::scroll-marker of the element `origin` (of pseudo-element `owner`, style `style`, and position `position`, in
    the top layer with `top`), whose ancestors are the frames below `below`: a box of the marker group of its nearest
    scroll container, if that has one. The groups' boxes are filled in tree order, which is the walk's. `count` is the
    frames in use. */
GLAY_Result glay__gen_scroll_marker(GLAY_Context * c, size_t count, size_t below, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, GLAY_Position position, bool top, GLAY_Error * error);

/* ---- page_strings.c ---- */

/** The name in `position: running()`, NULL for any other position. */
const GMARK_CSS_Value * glay__page_running(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style);
/** Element `n`, of which `made` says what box it makes, is met in the walk, under the frames `in` (`depth` of them), before its counter properties:
    its named strings, or the running element it is, are noted. */
GLAY_Result glay__page_names_meet(GLAY_Context * c, const Frame * in, size_t depth, GLAY_Node n, const Made * made, GLAY_Error * error);
void glay__page_names_free(GLAY_Context * c);
/** Page float `n` is met as glay__page_names_meet() has it: it is noted, and what it does to the counters is done. */
GLAY_Result glay__page_float_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Error * error);
/** As that, of a ::before or an ::after, whose element is `n` and whose element's style is `of`. */
GLAY_Result glay__page_pseudo_float_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * of, GLAY_Error * error);
/** The floated ::first-letter `pseudo` of `n`, in `style`, is a page float: it is noted, with its text, and makes no box where it is. */
GLAY_Result glay__page_letter_float_meet(GLAY_Context * c, const GLAY_Box * around, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style,
    uint64_t version, const char * text, size_t length, GLAY_Error * error);
/** The boxes of such a float in `in`, the block container of the float (gen_letter.c): as its letter is floated in a line. */
GLAY_Result glay__gen_letter_float_boxes(GLAY_Context * c, GLAY_Box * in, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style, uint64_t version,
    const char * text, size_t length, GLAY_Error * error);
/** Whether an element of `style` is a page float of its page, by its style alone. */
bool glay__page_floats_itself(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style);
/** Whether `value`, of `float`, is one that snaps; and 0 where the box of `n` has not been found near an edge, else one more than the way it goes. */
bool glay__page_snaps(const GMARK_CSS_Value * value);
uint8_t glay__page_snapped(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo);
/** Whether a box of element `n` with `style` has the page, or a column it is in, for its float reference. */
bool glay__page_referenced(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style);
/** Whether a page float of the style `style`, on element `n` or its pseudo-element, is built (`*built`); what is not is refused by name (page_float.c). */
GLAY_Result glay__page_float_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool * built, GLAY_Error * error);
/** Whether `n` is in a multi-column container (page_float.c); a style that cannot be had is none. */
bool glay__gen_in_columns(GLAY_Context * c, GLAY_Node n);
/** Whether `position: running()` takes such a pseudo-element out of the flow. */
bool glay__page_runs(GLAY_Pseudo pseudo);
/** A pseudo-element of `n`, whose style is `of`, that is a running element is met in the walk: it is noted, and what it does to the counters is done. */
GLAY_Result glay__page_pseudo_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * of, GLAY_Error * error);
/** Keep the text of a pseudo-element of `n`, of the style `style`, once the walk is over: `*out`. `of`: the element's style. */
GLAY_Result glay__page_say(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Computed_Style * of, GLAY_PseudoText ** out,
    GLAY_Error * error);
/** Footnote `n`, of which `made` says so, is met as glay__page_names_meet() has it, or in the boxes of the footnote it is in: its call is made in its place, and what
    the rest of it does to the counters is done. */
GLAY_Result glay__page_note_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Error * error);
/** Whether an element of the style `style`, whose `float` is `footnote`, is one that can be shown. */
bool glay__page_note_able(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style);
/** The next element the context's counters are given is `n`: where that is the footnote whose boxes are being made, glay__counters_footnote(). */
void glay__page_note_counts(GLAY_Context * c, GLAY_Node n);
/** The last page is laid out: find where the pages begin the `footnote` counter again. */
GLAY_Result glay__page_notes_paged(GLAY_Context * c, GLAY_Error * error);
/** What the `footnote` counter is before the footnote `n`, where a page begins it again; NULL: what it was. */
const int64_t * glay__page_note_start(const GLAY_Context * c, GLAY_Node n);
/** An element whose boxes are made out of the document's; `note`: it is a footnote. */
typedef struct GLAY_RunningIn {
  GLAY_Node node;
  GLAY_NoteDisplay note;
  GLAY_Pseudo pseudo; /**< Its pseudo-element, and not itself; not of a footnote. */
} GLAY_RunningIn;
/** The `i`th is about to be made: set `page_counters` up for it. */
typedef GLAY_Result (*GLAY_RunningFn)(void * user, size_t i, GLAY_Error * error);
/** The boxes of `count` elements in `in`, which is a margin box's or a footnote area's, with the counters of `page_counters` (context.c). */
GLAY_Result glay__gen_running(GLAY_Context * c, GLAY_Box * in, const GLAY_RunningIn * list, size_t count, GLAY_RunningFn before, void * user, GLAY_Error * error);

/* ---- page_refs.c ---- */

void glay__page_refs_free(GLAY_Context * c);
/** The boxes are about to be made. */
void glay__page_refs_begin(GLAY_Context * c);
/** Element `n`, which makes no box, is met in the walk at the point `at`, in the block container `around`; `inside`: `display: contents`. */
void glay__page_refs_meet(GLAY_Context * c, GLAY_Node n, uint64_t at, const GLAY_Box * around, bool inside);
/** The boxes are made, for the first time in this layout or again: find what each reference shows. `*rebuild`: one in them shows something else. */
GLAY_Result glay__page_refs_built(GLAY_Context * c, bool first, bool * rebuild, GLAY_Error * error);
/** Page 1 is about to be laid out. */
void glay__page_refs_pages(GLAY_Context * c);
/** The last page is laid out. */
GLAY_Result glay__page_refs_paged(GLAY_Context * c, GLAY_Error * error);
/** The GLAY_CounterRefFn of the document's boxes, and that of a page's margin boxes; `user` is the context. */
GLAY_Result glay__page_ref(void * user, const GLAY_GenContent * g, const GMARK_CSS_Value * function, GLAY_RefValue * out, GLAY_Error * error);
GLAY_Result glay__page_ref_in_page(void * user, const GLAY_GenContent * g, const GMARK_CSS_Value * function, GLAY_RefValue * out, GLAY_Error * error);

/* ---- gen_scroll.c, the markers of columns ---- */

/** The ::column::scroll-markers of the multi-column container whose frame `count - 1` is, left: one for each column it had when it
    was last laid out, and one before it has been. They come after the markers of what is in the columns. */
GLAY_Result glay__gen_column_markers(GLAY_Context * c, size_t count, GLAY_Error * error);

/** A box tree is begun: it has none of them yet. */
void glay__gen_column_markers_begin(GLAY_Context * c);

/** Count the columns that page `number`, whose page area is `page`, has of the containers with markers. After the `last`
    page, where a container has another number of them than of markers, the document is not settled. */
GLAY_Result glay__gen_column_markers_paged(GLAY_Context * c, const GLAY_Fragment * page, uint32_t number, bool last, GLAY_Error * error);

/** Whether `*again`: a container has another number of columns in the layout `root` than of markers. The boxes are then made again.
    With `grow` none loses markers, so that a container whose columns depend on how many markers there are comes to an end. */
GLAY_Result glay__gen_column_markers_judge(GLAY_Context * c, const GLAY_Fragment * root, bool grow, bool * again, GLAY_Error * error);

/** Give `visit` every fragment of the tree of `root`; false for no memory. */
bool glay__gen_each_fragment(GLAY_Context * c, const GLAY_Fragment * root, void (*visit)(GLAY_Context *, const GLAY_Fragment *));

/* ---- page_uses.c ---- */

void glay__page_uses_free(GLAY_Context * c);
/** The boxes are about to be made; page 1 is about to be laid out; a style has changed. */
void glay__page_uses_begin(GLAY_Context * c);
void glay__page_uses_pages(GLAY_Context * c);
void glay__page_uses_restyled(GLAY_Context * c);

/* ---- restyle.c ---- */

/** Whether two computed values are the same value: kind, keyword or text, number, unit and parts. */
bool glay__gen_values_equal(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b);

/** A restyled element whose boxes are unchanged keeps its box with the new style; anything else rebuilds. */
GLAY_Result glay__gen_restyle(GLAY_Context * c, GLAY_Node n, bool * rebuild, GLAY_Error * error);

#endif /* GHOTI_IO_GLAY_GEN_INTERNAL_H */
