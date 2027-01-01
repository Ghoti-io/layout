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
 * What a mode keeps reachable from a fragment it made, and nobody outside reads: inline layout's line fragments hold
 * the laid-out paragraph whose glyphs they place (design.md §12). Not public, so the fragment's interface does not
 * promise it.
 */

#ifndef GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H
#define GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/gaps.h>
#include <ghoti.io/layout/math.h>
#include <ghoti.io/layout/table.h>
#include <ghoti.io/layout/frameset.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/markup/css/css_computed.h>

/* Give the fragment being built `attachment`, which `release` is called on once, when the fragment is freed (or the
   builder discarded). One reference moves to the builder. A second call releases the first. */
void glay__fragment_builder_attach(GLAY_FragmentBuilder * builder, void * attachment, void (*release)(void * attachment));

/* The fragment's attachment, or NULL. */
const void * glay__fragment_attachment(const GLAY_Fragment * fragment);

/* What the layout of a region (CSS Regions 1) tells the layout of its named flow (region.c): in the region's logical axes. */
typedef struct GLAY_FragmentRegion {
  bool limited;             /* its `height` or `max-height` limits its content box, */
  GLAY_Unit limit;          /* to this block size */
  GLAY_Size percent_block;  /* what a percentage height in it is of */
  GLAY_Scrollport scrollport; /* the nearest scroll container's, for what is in it */
  uint64_t columns;           /* its used `column-count`; 0: it is no multi-column container */
  bool definite;              /* its height is `limit` whatever is in it, */
  bool contained;             /* it has size containment in its block axis */
  bool imposed;               /* or is given by the flex or grid container it is an item of, for what is in its items; */
  GLAY_Unit least;            /* else it is this at the least */
} GLAY_FragmentRegion;

bool glay__fragment_within_same(const GLAY_FragmentWithin * a, const GLAY_FragmentWithin * b);
/* Give the fragment being built the record `region`, from the builder's allocator, which it owns from then on. */
void glay__fragment_builder_set_region(GLAY_FragmentBuilder * builder, GLAY_FragmentRegion * region);
/* The fragment's own; NULL: it is no region's. */
const GLAY_FragmentRegion * glay__fragment_region(const GLAY_Fragment * fragment);
/* Whether it has one, or a fragment in it has. */
bool glay__fragment_region_inside(const GLAY_Fragment * fragment);

/* What a child fragment placed at `at` in a parent of logical size `parent` laid out in `flow` adds to the parent's
   scrollable overflow (CSS Overflow 3, 2.2), in the parent's logical axes: a scroll container's border box (what
   overflows it is inside its scrolling area), any other fragment's own overflow rectangle (its border box and what its
   content adds, cut at its overflow clip edge where it clips), under the child's transform and the parent's
   `perspective` (NULL: none), as the smallest rectangle of whole units holding what they map it to. False when that has
   no area, or the transform puts all of it behind the viewer: it adds nothing. */
bool glay__fragment_contribution(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize parent, const GLAY_FragmentTransform * perspective, GLAY_LogicalRect * out, bool * clamped);

/* `acc` grown to hold `r`. */
void glay__logical_rect_union(GLAY_LogicalRect * acc, const GLAY_LogicalRect * r, bool * clamped);

/* The children added so far, for a mode that reads what it placed. */
size_t glay__fragment_builder_child_count(const GLAY_FragmentBuilder * builder);
const GLAY_Fragment * glay__fragment_builder_child(const GLAY_FragmentBuilder * builder, size_t index, GLAY_LogicalOffset * offset);

/* Child `index` of `from`, with all that is recorded of it, as the next child of `builder`; another fragment in a child's place; and the used
   margins recorded of one, zero where none are. */
GLAY_Result glay__fragment_builder_copy_child(GLAY_FragmentBuilder * builder, const GLAY_FragmentBuilder * from, size_t index, GLAY_Error * error);
void glay__fragment_builder_replace_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_Fragment * fragment);
void glay__fragment_builder_child_margins(const GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit margin[4]);

/* A grid container's used tracks, implicit ones included, the columns (axis 0) and then the rows: `size` holds the
   `count[0]` columns' sizes and then the `count[1]` rows', a collapsed track's 0. `before[x]` of them precede the explicit
   grid, and `listed[x]` from there on are the ones the track list names, its repetitions expanded. */
typedef struct GLAY_FragmentTracks {
  uint32_t count[2], before[2], listed[2];
  bool subgrid[2]; /* the axis is subgridded: its tracks are the parent's */
  GLAY_Unit * size; /* in the same block of memory */
} GLAY_FragmentTracks;

/* What a subgrid's items ask of the parent's tracks (flow/subgrid.h): along its inline axis on its measure, along its block
   axis on the fragment of the layout that was asked for them. A reference is taken over; read, they are borrowed. */
struct GLAY_SubgridAsks;
void glay__fragment_builder_set_asks(GLAY_FragmentBuilder * builder, struct GLAY_SubgridAsks * asks);
struct GLAY_SubgridAsks * glay__fragment_asks(const GLAY_Fragment * fragment);
/* The rows a subgrid shares that are in its fragment; NULL elsewhere. The builder takes the reference. */
struct GLAY_SubgridRows;
void glay__fragment_builder_set_rows(GLAY_FragmentBuilder * builder, struct GLAY_SubgridRows * rows);
const struct GLAY_SubgridRows * glay__fragment_rows(const GLAY_Fragment * fragment);
/* Before anything has read the key of `result` to keep: give it the key that the tree of `box` has for the same space, or
   give the tree its own. Once for a result; further calls do nothing. */
void glay__layout_result_share_key(GLAY_LayoutResult * result, const GLAY_Box * box);
void glay__measure_result_share_key(GLAY_MeasureResult * result, const GLAY_Box * box);
void glay__measure_result_set_asks(GLAY_MeasureResult * result, struct GLAY_SubgridAsks * asks);
struct GLAY_SubgridAsks * glay__measure_result_asks(const GLAY_MeasureResult * result);

/* What stands for a table's max-content size where its `width` is `auto` (flow_internal.h, GLAY_TableIntrinsic). */
void glay__measure_result_set_table_automatic(GLAY_MeasureResult * result, GLAY_Unit automatic);
GLAY_Unit glay__measure_result_table_automatic(const GLAY_MeasureResult * result);

/* The widest min-content contribution of its captions (CSS Tables 3, CAPMIN), which its layout is told (GLAY_ConstraintSpace::table_captions). */
void glay__measure_result_set_table_captions(GLAY_MeasureResult * result, GLAY_Unit captions);
GLAY_Unit glay__measure_result_table_captions(const GLAY_MeasureResult * result);

/** How far the lines of a cell whose `text-align` is a string reach to the two sides of the alignment axis, the most any does: its
    max-content size, split (CSS Text 4, "Character-based Alignment in a Table Column"). */
typedef struct GLAY_CharacterSides {
  bool aligned;           ///< False: no string, or no line of text.
  GLAY_Unit left, right;  ///< Of the content box, line-relative. `right` may be negative.
} GLAY_CharacterSides;
void glay__measure_result_set_character_sides(GLAY_MeasureResult * result, GLAY_CharacterSides sides);
GLAY_CharacterSides glay__measure_result_character_sides(const GLAY_MeasureResult * result);

/** What a table in the collapsed model has between its border box and its content box, in its own flow: its halves of the
    borders at its edges, which only its grid can tell, in place of its style's borders and padding. */
typedef struct GLAY_TableEdges {
  bool collapsed; ///< False: the style's.
  GLAY_Unit inline_edges, block_edges; ///< Of both sides together.
} GLAY_TableEdges;
void glay__measure_result_set_table_edges(GLAY_MeasureResult * result, GLAY_TableEdges edges);
GLAY_TableEdges glay__measure_result_table_edges(const GLAY_MeasureResult * result);

/* `tracks`, of the builder's allocator, is taken over. */
void glay__fragment_builder_set_tracks(GLAY_FragmentBuilder * builder, GLAY_FragmentTracks * tracks);
/* NULL for a box that is no grid container. */
const GLAY_FragmentTracks * glay__fragment_tracks(const GLAY_Fragment * fragment);

/* What a sticky box's offsets are computed from (CSS Positioned Layout 3, 3.4), but for its rectangle and its
   containing block's, which the fragment tree says. Sides are physical, by GMARK_CSS_Side. */
typedef struct GLAY_StickyMark {
  GLAY_Unit margin[4];    /* its used margins; an `auto` one 0 */
  bool end_right;         /* the containing block's end side in the horizontal axis is the right (else the left) */
  bool end_bottom;        /* and in the vertical axis the bottom (else the top) */
  const void * data;      /* what `insets` reads, owned by the mark; `release` frees it */
  void (*release)(const void * data);
  /* The insets as used against a scrollport of that size, less the scroll container's padding: `set` false for an `auto` one. */
  GLAY_Result (*insets)(const void * data, GLAY_Unit width, GLAY_Unit height, bool set[4], GLAY_Unit inset[4],
      bool * clamped, GLAY_Error * error);
} GLAY_StickyMark;

/* A stretch of scroll offsets, in units from the initial position, over which sticking holds a box where it is in the
   scrollport: by the end side's inset (the box is short of its place in the flow) or the start side's (past it). */
typedef struct GLAY_StickyRamp {
  int64_t from, to;
  bool holds_end;
} GLAY_StickyRamp;

/* How far glay_fragment_sticky_shifts() has `target`, a fragment below the scroll container `scroller`, moved toward the
   side `end` of it, as a function of how far it is scrolled toward that side: `*base` at every offset where nothing
   holds, and one unit more per unit of offset over each ramp, which come in order, those of the end side first. The
   caller frees `*ramps` with the fragment's allocator. */
GLAY_Result glay__fragment_sticky_ramps(const GLAY_Fragment * scroller, const GLAY_Fragment * target, GMARK_CSS_Side end,
    int64_t * base, GLAY_StickyRamp ** ramps, size_t * ramp_count, GLAY_Error * error);

/* Child `index` of the fragment being built is a sticky box's: `mark` is taken over, released on failure too. With
   `piece_of`, the box is that inline box, one of whose pieces the child is (a block that breaks it): it moves with the
   others, as one box. Marks of one child are given outermost first. */
GLAY_Result glay__fragment_builder_mark_sticky(GLAY_FragmentBuilder * builder, size_t index, const GLAY_StickyMark * mark,
    const GLAY_Box * piece_of, GLAY_Error * error);
/* Child `index` is in a sticky inline box whose own fragment is the earlier child `of`: it is shifted with it. */
GLAY_Result glay__fragment_builder_follow_sticky(GLAY_FragmentBuilder * builder, size_t index, size_t of,
    GLAY_Error * error);
/* Child `index`, added after the lines, goes with the sticky inline box `box` in them (an out-of-flow box whose
   containing block is an inline box in it). */
GLAY_Result glay__fragment_builder_follow_inline(GLAY_FragmentBuilder * builder, size_t index, const GLAY_Box * box,
    GLAY_Error * error);
/* The builder's box is a containing block for the sticky boxes among its descendants that have none yet: its content
   box, which glay__fragment_builder_set_content() gave. */
void glay__fragment_builder_set_sticky_containing(GLAY_FragmentBuilder * builder);

/* Moves child `index` of the fragment being built by `delta`. */
void glay__fragment_builder_move_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_LogicalOffset delta, bool * clamped);
bool glay__fragment_builder_child_suppressed(const GLAY_FragmentBuilder * builder, size_t index);
/* Whether it is fixed to the viewport (glay_fragment_builder_fix_child()). */
bool glay__fragment_builder_child_fixed(const GLAY_FragmentBuilder * builder, size_t index);

/* `acc` grown by the contribution of every child added to `builder` so far but a visually suppressed one, at the
   builder's size (set it first). Where the memory to walk a 3D rendering context is not to be had, the builder keeps
   that and finishing it fails with ::GLAY_ERR_OOM. */
/* Move every child `block_delta` along the block axis (content alignment, which moves the content once it is laid out). */
void glay__fragment_builder_shift_children(GLAY_FragmentBuilder * builder, GLAY_Unit block_delta, bool * clamped);
/* Move child `index` (one there) to `block_offset` in the block axis, its inline offset kept. */
void glay__fragment_builder_set_child_block_offset(GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit block_offset);
void glay__fragment_builder_children_overflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect * acc, bool * clamped);

/* Mark child `index` as one that does not scroll with the fragment (glay_fragment_child_unscrolled()), and record the
   fragment as a fieldset with a rendered legend (glay_fragment_fieldset()). */
void glay__fragment_builder_set_child_unscrolled(GLAY_FragmentBuilder * builder, size_t index);

/* Mark child `index` as a float in a line-clamp container (CSS Overflow 4: "visually clipped to the unshaped block-end
   content edge of the line-clamp container", and no part of "the scrollable overflow area"); and that edge, of the
   container's own fragment, from its border box's block-start edge. */
void glay__fragment_builder_set_child_clamped(GLAY_FragmentBuilder * builder, size_t index);
bool glay__fragment_child_clamped(const GLAY_Fragment * fragment, size_t index);
/* Whether `f` clips what is in it along the pages, which follow each other downward (`down`) or sideways: a clip in the other axis
   only, as `overflow-x: clip` of a box in horizontal text, lets what is in it go past a page. */
static inline bool glay__fragment_cuts_pages(const GLAY_Fragment * f, bool down) {
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
  const bool block = sc && gmark_css_flow_axis(glay_fragment_flow(f), true) == GMARK_CSS_AXIS_HORIZONTAL;
  return sc && (block == down ? sc->block_axis : sc->inline_axis) != GLAY_OVERFLOW_VISIBLE;
}

/* Mark child `index`, a box or a line that no break divides, as one that earlier pages show too: they had the slices before this page's, and
   each page has the whole of it (GLAY_PaintItem::again). Every place where such a child goes on has to. */
void glay__fragment_builder_set_child_again(GLAY_FragmentBuilder * builder, size_t index);
/* The child is what a page's end sliced, placed whole and as much higher as was shown: nothing of it is painted before the parent's start. */
void glay__fragment_builder_set_child_sliced(GLAY_FragmentBuilder * builder, size_t index);
bool glay__fragment_child_sliced(const GLAY_Fragment * fragment, size_t index);
bool glay__fragment_child_again(const GLAY_Fragment * fragment, size_t index);
/* The box the builder makes a fragment of, NULL for none, and its size so far. */
const GLAY_Box * glay__fragment_builder_holder(const GLAY_FragmentBuilder * builder, GLAY_LogicalSize * size);
/* How far relative positioning moves child `index` in the block axis, which is after the flow is broken; zero where it is not said. */
void glay__fragment_builder_set_child_shift(GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit shift);
GLAY_Unit glay__fragment_builder_child_shift(const GLAY_FragmentBuilder * builder, size_t index);
/* Child `index` is painted as if it were in the fragment of `box` in the same fragmentainer: its containing block's, which it began before. */
void glay__fragment_builder_set_child_within(GLAY_FragmentBuilder * builder, size_t index, const GLAY_Box * box);
const GLAY_Box * glay__fragment_child_within(const GLAY_Fragment * fragment, size_t index);
void glay__fragment_builder_set_clamp_edge(GLAY_FragmentBuilder * builder, GLAY_Unit edge);
bool glay__fragment_clamp_edge(const GLAY_Fragment * fragment, GLAY_Unit * edge);
void glay__fragment_builder_set_fieldset(GLAY_FragmentBuilder * builder, const GLAY_FragmentFieldset * fieldset);

/** Give the fragment its gaps (glay_fragment_gaps()): one allocation of the builder's allocator, which it takes, in place
    of any it had. NULL takes them away. */
void glay__fragment_builder_set_gaps(GLAY_FragmentBuilder * builder, GLAY_FragmentGaps * gaps);
/** The same for its table record (glay_fragment_table()). */
void glay__fragment_builder_set_table(GLAY_FragmentBuilder * builder, GLAY_FragmentTable * table);
/** The same for a frameset's (glay_fragment_frameset()). */
void glay__fragment_builder_set_frameset(GLAY_FragmentBuilder * builder, GLAY_FragmentFrameset * frameset);
/* The same of a math box's graphical items (flow/math_items.h makes them). */
void glay__fragment_builder_set_math(GLAY_FragmentBuilder * builder, GLAY_FragmentMath * math);
/* The same for a scroll container whose scroll origin is `origin`, in its logical coordinates: a child whose border box is
   wholly within its unreachable scrollable overflow region, before the origin in either axis, adds nothing (CSS Overflow
   3, 3.3). `end` (NULL: none) is where that region begins past the content in an axis whose origin is at its end: a
   box wholly past it adds nothing either. */
void glay__fragment_builder_children_scrollable(GLAY_FragmentBuilder * builder, GLAY_LogicalOffset origin,
    const GLAY_LogicalOffset * end, GLAY_LogicalRect * acc, bool * clamped);
/* Whether `child` at `at`, in a scroll container of flow `flow` and size `parent` whose scroll origin is `origin`, is so. */
bool glay__fragment_unreachable(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize parent, GLAY_LogicalOffset origin, bool * clamped);

/* The fragment's overflow as its layout placed it, before any transform in it (CSS Overflow 3, 2.2: the in-flow content
   a scroll container's end padding is added past is laid out, not projected): its own rectangle and its children's,
   each a scroll container's border box or another's own such overflow, at the place layout gave it. A fragment whose
   overflow was set has it as this unless a mode set this as well. */
GLAY_LogicalRect glay__fragment_inflow(const GLAY_Fragment * fragment);

/* The fragments of the tree from `fragment` down, itself among them, as `max_fragments` counts them (limits.h): a
   subtree shared between two places is counted in each. Saturates. */
uint64_t glay__fragment_count(const GLAY_Fragment * fragment);

/* Give a result just laid out its diagnostics, copied; false on no memory. One that has them keeps them. */
bool glay__layout_result_diagnose(GLAY_LayoutResult * result, const GLAY_Diagnostic * diagnostics, size_t count);

/* `acc` grown as glay__fragment_builder_children_overflow() grows it, with no transform or perspective. */
void glay__fragment_builder_children_inflow(const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * acc, bool * clamped);

/* Mark the fragment being built as a box whose used transform-style is preserve-3d (CSS Transforms 2): it establishes or
   extends a 3D rendering context, so what its children add to an ancestor's scrollable overflow is mapped by their
   accumulated 3D transformation matrices, not flattened into its plane at its own bound. */
void glay__fragment_builder_set_preserve_3d(GLAY_FragmentBuilder * builder, bool preserve_3d);

/* Where a fragment's first and last baseline sets (CSS Align 3, 9.1) were generated from: the style of the root inline
   box of the line box that gave each, its baselines' face and dominant baseline, from which every baseline of the set
   is found (CSS Inline 3, 3.3). GLAY_Baselines holds one baseline of each set, the one layout exports; NULL is a set
   not generated from a line box (a replaced element's, a scroll container's block-end margin edge), every baseline of
   which is that one. The styles live as long as the boxes, as the fragment's box does.

   What an inline-block of `baseline-source: auto` is aligned by is the last set but in three cases, which a flex item's or
   `last` alignment's baseline does not have. The last baseline of a table is none (CSS 2, 10.8.1, "the baseline of its last
   line box", which leaves tables out, as both pinned browsers do), and the one before it is taken. A flex or grid container
   gives its first and not its last, and a block container that scrolls its block-end margin edge, with a line in it or
   without, both as both pinned browsers have it (design.md, "Atomic inlines"). `auto_set` says so. */
typedef enum GLAY_BaselineAuto {
  GLAY_BASELINE_AUTO_LAST = 0, /* the last set, or none where there is none */
  GLAY_BASELINE_AUTO_APART,    /* at `auto_at`, generated from `auto_last`, whether or not there is a last set */
  GLAY_BASELINE_AUTO_NONE      /* none: the last is a table's and there is no other */
} GLAY_BaselineAuto;

typedef struct GLAY_BaselineSource {
  const GMARK_CSS_Computed_Style * first;
  const GMARK_CSS_Computed_Style * last;
  GLAY_BaselineAuto auto_set;
  GLAY_Unit auto_at; /* from the box's block-start edge, as GLAY_Baselines has its two */
  const GMARK_CSS_Computed_Style * auto_last;
} GLAY_BaselineSource;

void glay__fragment_builder_set_baseline_source(GLAY_FragmentBuilder * builder, GLAY_BaselineSource source);
GLAY_BaselineSource glay__fragment_baseline_source(const GLAY_Fragment * fragment);

/* Give a line fragment its own extent without its children's (its line box and its text), in its own logical
   coordinates: what it adds where the transformed boxes on it are mapped through the perspective of the box it is in. */
void glay__fragment_builder_set_bare(GLAY_FragmentBuilder * builder, GLAY_LogicalRect bare);
/* That extent, or the whole fragment where none was given. A page box has one too, its border box: its fragment is the page. */
GLAY_LogicalRect glay__fragment_bare(const GLAY_Fragment * fragment);

/* Set the fragment's untransformed overflow (glay__fragment_inflow()), for a mode that sets its overflow too. */
void glay__fragment_builder_set_inflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect inflow);

/* Give the fragment being built its content box, in its own logical coordinates: inside its border (with the scrollbar
   gutters there) and its padding. The block mode sets it for every block container it lays out, so that a query
   container's size (container queries, design.md §12) is read from the fragment the layout kept. */
void glay__fragment_builder_set_content(GLAY_FragmentBuilder * builder, GLAY_LogicalRect content);

/* The fragment's content box, if its mode set one (false otherwise, `*out` untouched). */
bool glay__fragment_content(const GLAY_Fragment * fragment, GLAY_LogicalRect * out);

/* ---- used values (CSSOM, design.md §13) ----

   What layout used and the fragment tree's geometry does not give back: a box's padding, on its own fragment, and on its
   parent's record of it its margins (auto and percentage ones solved) and, for a positioned box, its insets. Arrays are
   physical, by GMARK_CSS_Side. A child's record that has margins marks the child as a box's own fragment: a line, which
   is no element's box, has none. */
typedef struct GLAY_UsedEdges {
  GLAY_Unit margin[4];
  GLAY_Unit inset[4];
  GLAY_Unit cut; /* what a break truncated of the block-start margin, which `margin` is without */
  bool has_margin;
  uint8_t insets; /* bit 1 << side: `inset[side]` is the used value of that inset */
} GLAY_UsedEdges;

void glay__fragment_builder_set_padding(GLAY_FragmentBuilder * builder, const GLAY_Unit padding[4]);
/* False, `out` untouched, for a fragment that recorded none. */
bool glay__fragment_padding(const GLAY_Fragment * fragment, GLAY_Unit out[4]);
void glay__fragment_builder_set_child_margins(GLAY_FragmentBuilder * builder, size_t index, const GLAY_Unit margin[4]);
void glay__fragment_builder_set_child_insets(GLAY_FragmentBuilder * builder, size_t index, unsigned sides,
    const GLAY_Unit inset[4]);
/* A break truncated `cut` of the child's block-start margin. */
void glay__fragment_builder_cut_child_margin(GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit cut);
/* `margin-trim` discarded that margin. */
void glay__fragment_builder_trim_child_margin(GLAY_FragmentBuilder * builder, size_t index, GMARK_CSS_Side side);
/* The record of child `index`, NULL past the last. */
const GLAY_UsedEdges * glay__fragment_child_used(const GLAY_Fragment * fragment, size_t index);

/* ---- motion paths (Motion Path 1) ----

   A box with an `offset-path` has an offset transform its own layout cannot know: where its path is depends on its
   containing block, and where the box is in it. Its layout keeps its transform in two parts and the anchor point, the
   containing block's layout places it once it has placed its content (glay__fragment_builder_place()), and the box's
   fragment in its parent is then a copy of the one its layout made, with that transform. */
typedef struct GLAY_FragmentMotion {
  double pre[16];  /* the box's transformation matrix before its offset transform (translate, rotate and scale), in px */
  double post[16]; /* and after it (the transform functions), each in its own coordinates with the origin at the border
                      box's top-left corner, column-major */
  double ox, oy;   /* its transform-origin, there: the anchor point of `offset-anchor: auto` */
  GLAY_PhysicalRect reference; /* its transform reference box, there */
} GLAY_FragmentMotion;

/* Give the box being built its motion parts (copied); its transform until it is placed is `pre` then `post`. */
GLAY_Result glay__fragment_builder_set_motion(GLAY_FragmentBuilder * builder, const GLAY_FragmentMotion * motion, GLAY_Error * error);

/* The fragment's motion parts, or NULL for a box without an offset path. A placed copy has its original's. */
const GLAY_FragmentMotion * glay__fragment_motion(const GLAY_Fragment * fragment);

/* The transform of a box with motion parts whose border box's top-left corner is at (x, y) px in its containing block's
   border box (physical). */
typedef GLAY_Result (*GLAY_FragmentPlace)(void * ctx, const GLAY_Fragment * fragment, double x, double y,
    GLAY_FragmentTransform * out, GLAY_Error * error);

/* Whether a fragment that is no box with motion parts is part of its parent's content for this, so that the boxes in it
   have the same containing block: a line, an inline box (true); a block container or a replaced box, which is the
   containing block of what is in it and has placed it (false). */
typedef bool (*GLAY_FragmentThrough)(const GLAY_Fragment * fragment);

/* Place every box with motion parts the builder holds, directly or through fragments `through` passes, the builder's
   box being their containing block: each is replaced by a copy with the transform `place` gives it, and each fragment
   it was found through by a copy holding the copy, its scrollable overflow found again (its own extent and what each
   child adds, as its layout found it). Once the children are placed, before the builder's overflow is read. */
GLAY_Result glay__fragment_builder_place(GLAY_FragmentBuilder * builder, GLAY_FragmentThrough through, GLAY_FragmentPlace place,
    void * ctx, GLAY_Error * error);

/* A line whose marks (CSS Overflow 4, `text-overflow`) depend on where its transformed content is seen, which its
   block container knows once it has placed what is in it: judged again there. `judge` gives the line at (x, y) px in
   the block's border box its new attachment. */
typedef GLAY_Result (*GLAY_FragmentJudge)(void * ctx, const GLAY_Fragment * line, double x, double y, void ** attachment,
    void (**release)(void * attachment), GLAY_Error * error);
void glay__fragment_builder_set_judge(GLAY_FragmentBuilder * builder);
/* The perspective the builder's box gives its children; NULL none. */
const GLAY_FragmentTransform * glay__fragment_builder_perspective(const GLAY_FragmentBuilder * builder);
/* Judge every such line the builder holds, directly or in anonymous boxes, each replaced by a copy. */
GLAY_Result glay__fragment_builder_judge(GLAY_FragmentBuilder * builder, GLAY_FragmentJudge judge, void * ctx, GLAY_Error * error);

/* The bounds (x0, y0, x1, y1), px, of fragment `f`'s border box as it is seen with its border box's top-left corner at
   (x, y): under its transform, and under `perspective` (NULL: none), in the coordinates x and y are in, where `owner`,
   whose perspective it is, is the element `f`'s box is a child of. False where all of it is behind the viewer. */
bool glay__fragment_seen(const GLAY_Fragment * f, double x, double y, const GLAY_FragmentTransform * perspective,
    const GLAY_Box * owner, double bounds[4]);
/* Where child `i` of `f` lies in it, physically, px. */
void glay__fragment_child_origin(const GLAY_Fragment * f, size_t i, double * x, double * y);

/* The same for one fragment at (x, y) px in its containing block: `*out` is a new reference, to the placed copy or to
   `fragment` itself. */
GLAY_Result glay__fragment_place(const GLAY_Fragment * fragment, double x, double y, GLAY_FragmentThrough through,
    GLAY_FragmentPlace place, void * ctx, GLAY_Fragment ** out, GLAY_Error * error);

/** Whether `token` was made of `box` as it is now, and no change waits to be shown in the boxes. `box` is read and the token's own box is not, for it may be gone and `box`
    another at its address. */
bool glay__break_token_of(const GLAY_BreakToken * token, const GLAY_Box * box);

/** Give `token`, just made and not shown to anyone yet, what GLAY_BreakTokenInit::held says, which gains a reference. */
void glay__break_token_hold(GLAY_BreakToken * token, void * held, void (*ref)(void * held), void (*unref)(void * held));

/** Whether two tokens are at the same place, and those of their children: alike in all but what a change of a box gives a new one of (its
    serial, its mode's record). `stands` is asked of each token of `now` whether what goes on from it is as it was. The boxes of `was` are
    compared with and never read, for they may be gone. */
typedef bool (*GLAY_TokenStands)(void * user, const GLAY_BreakToken * now);
bool glay__break_token_stands(const GLAY_BreakToken * was, const GLAY_BreakToken * now, GLAY_TokenStands stands, void * user);

/** Whether positioned boxes go on from the token or from one in it (GLAY_BreakTokenInit::held). */
bool glay__break_token_holds(const GLAY_BreakToken * token);
/** `token` made again of its boxes as they are now, which must be there still: the same place, where that is known to stand. Not of one that
    glay__break_token_holds(). */
GLAY_Result glay__break_token_renew(const GLAY_BreakToken * token, GLAY_BreakToken ** out, GLAY_Error * error);

/** For glay__break_token_move(): the box that `token` is to be of, where the token it is in was of `was` and is to be of `now` (both NULL for
    the first); NULL: there is none, or none it can be of. `data`, the token's own copy of its data, may be changed. */
typedef const GLAY_Box * (*GLAY_TokenMove)(void * user, const GLAY_BreakToken * token, const GLAY_Box * was, const GLAY_Box * now, void * data);
/** `token` made again of the boxes that `move` says, into `*out`; NULL there: it cannot be. Records and what tokens hold are kept. */
GLAY_Result glay__break_token_move(const GLAY_BreakToken * token, GLAY_TokenMove move, void * user, GLAY_BreakToken ** out, GLAY_Error * error);

#endif // GHOTI_IO_GLAY_FRAGMENT_INTERNAL_H
