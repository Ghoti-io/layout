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
 * What the box tree keeps for the run and the layout context, and no caller sees: each box's last
 * layout results and its last measure results (design.md §4), and the counts a context reports.
 *
 * A tree caches only when the context that owns it says so. The run answers a layout request from a
 * box's cached result when that result admits the request's space, and stores every layout a mode
 * computes; a measure request likewise, from the box's measure results. The context drops a box's
 * results, and its ancestors', when the caller reports a change that reaches the box. A tree made through box.h alone never caches, so a test that steps modes by
 * hand sees every step.
 */

#ifndef GHOTI_IO_GLAY_BOX_INTERNAL_H
#define GHOTI_IO_GLAY_BOX_INTERNAL_H

#include "box_table.h"
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/styled.h>
#include <ghoti.io/markup/css/css_computed.h>

#include "box_math.h"

#include <stdbool.h>
#include <stdint.h>

/** What a caching tree's run did. */
typedef struct GLAY_BoxCounts {
  uint64_t layouts;      /* layouts a mode computed */
  uint64_t hits;         /* layouts answered from the cache */
  uint64_t measures;     /* measures a mode computed */
  uint64_t measure_hits; /* measures answered from the cache */
  uint64_t resumes;      /* layouts from a break token a mode computed */
  uint64_t boxes;        /* boxes added to the tree */
} GLAY_BoxCounts;

/* What a layout or a measure result was made for, counted: most boxes of a long document are asked in one of few spaces, so
   results that have the same hold one (fragment.c). The tree keeps the latest of each of GLAY_KEY_SLOTS hashes. */
#define GLAY_KEY_SLOTS 256
struct GLAY_ResultKey;
/* The tree of `box`'s place for a key of that hash, where the tree's allocator is `allocator`; NULL where it is not, or
   without the memory for the places. */
struct GLAY_ResultKey ** glay__box_key_slot(const GLAY_Box * box, const GLAY_Allocator * allocator, uint64_t hash);
void glay__result_key_unref(struct GLAY_ResultKey * key);

/* How many measure results a box keeps. */
#define GLAY_MEASURE_SLOTS 2
/* How many layout results a box keeps besides its last one. A container lays an item out again at each size its stretch or
   its flexing gives, and a nest of such containers asks a box at as many sizes as it has containers round it. */
#define GLAY_LAYOUT_OLDER 63

void glay__box_tree_set_caching(GLAY_BoxTree * tree, bool caching);
/* A new tree will have few boxes, and there will be many such trees: it begins with room for a few. */
void glay__box_tree_set_small(GLAY_BoxTree * tree);
/* Where the walk of the counters (glay__counters_now()) was when the box was made, before its own counter properties; and, with
   `end`, when all that is in an element's box had been walked, 0 for a box that is no element's or pseudo-element's with content. */
/** What an element's box reaches through counters and quotes, as the walk that made its content found. `quiet`: the
    element and all in it do nothing to them. `untouched`: its content does nothing to them. `apart`: no counter was in
    scope where its content began, and the content has no quotes, so that a walk that begins with counters afresh gives
    it what the walk of the whole tree does. */
void glay__box_set_reach(GLAY_Box * box, bool quiet, bool untouched, bool apart);
bool glay__box_quiet(const GLAY_Box * box);
bool glay__box_untouched(const GLAY_Box * box);
bool glay__box_apart(const GLAY_Box * box);
/** And for a box whose content is not walked again (gen_list.c). `contained`: the element and all in it move and read no
    counter but those made in them, and have no quotes. `wants_no_item`: that holds where no `list-item` counter is in
    scope, one having been made for want of one. */
void glay__box_set_contained(GLAY_Box * box, bool contained, bool wants_no_item);
/** A run-in sequence from outside `box`'s element was generated in it, so it cannot be generated again, or kept, alone
    (gen_list.c). */
void glay__box_set_ran_in(GLAY_Box * box);
bool glay__box_ran_in(const GLAY_Box * box);
bool glay__box_contained(const GLAY_Box * box);
bool glay__box_wants_no_item(const GLAY_Box * box);
/** A counter the element's own properties made has been moved or read after it. */
void glay__box_set_exported(GLAY_Box * box);
bool glay__box_exported(const GLAY_Box * box);
/** What the element of a list item did to the `list-item` counter. */
typedef struct GLAY_BoxItem {
  uint8_t kind;      ///< 0: no list item. 1: its marker is written from the number. 2: from more, or from a number not known.
  bool before_had, after_had; ///< Whether a `list-item` counter was in scope before and after its own properties,
  int64_t before, after;      ///< and its value.
} GLAY_BoxItem;
void glay__box_set_item(GLAY_Box * box, const GLAY_BoxItem * item);
const GLAY_BoxItem * glay__box_item(const GLAY_Box * box);
/** Free `box`, which has no parent (glay__box_detach_children()), and the boxes in it. */
void glay__box_discard(GLAY_Box * box);
/** Take out of `parent` each child that `take` answers true for, without freeing it: it has no parent until
    glay__box_attach() gives it one. */
void glay__box_detach_children(GLAY_Box * parent, bool (*take)(void * user, GLAY_Box * child), void * user);
/** Move the children of `from` after `mark`, a child of it (NULL: all of them), to the end of `to`, a box of the same tree. */
void glay__box_move_tail(GLAY_Box * from, GLAY_Box * mark, GLAY_Box * to);
/** Make `box`, which has no parent, the last child of `parent`, of the same tree. */
void glay__box_attach(GLAY_Box * parent, GLAY_Box * box);
void glay__box_set_point(GLAY_Box * box, bool end, uint64_t at);
uint64_t glay__box_point(const GLAY_Box * box, bool end);
/* The box's cached layout result, or NULL (always NULL when the tree does not cache). Borrowed. */
GLAY_LayoutResult * glay__box_cached(const GLAY_Box * box);
/* A layout result of the box's that admits `space`, the last one or an older one, which then becomes the last; NULL for none
   (and when the tree does not cache). Borrowed. */
GLAY_LayoutResult * glay__box_cached_admitting(const GLAY_Box * box, const GLAY_ConstraintSpace * space);
/* Let go of the results the boxes of `box`'s subtree had before their last one, where the subtree is small enough to lay
   out again at little cost. A result is counted, so one something still holds stays. */
void glay__box_forget_earlier(const GLAY_Box * box);
/* Keep `result` (a reference is taken) as the box's cached result, when the tree caches. */
void glay__box_cache_store(const GLAY_Box * box, GLAY_LayoutResult * result);
/* How many answers to a resume a box keeps. A container asks an item again in the same fragmentainer to stretch it, or where a
   break in it was avoided; a nest of them would lay out what is innermost twice as often for each container round it. */
#define GLAY_RESUMED_SLOTS 4
/** Whether two line grids are the same, and at the same offset. */
bool glay__line_grid_same(const GLAY_LineGrid * a, const GLAY_LineGrid * b);
/** Whether two spaces are the same in every field. */
bool glay__space_same(const GLAY_ConstraintSpace * a, const GLAY_ConstraintSpace * b);
/* What the box answered when it was resumed from this very token in the same space, or NULL (always NULL when the tree does not
   cache). Borrowed. */
GLAY_LayoutResult * glay__box_resumed(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_BreakToken * token);
/** How many layouts from a break token the modes of the box's tree have computed. */
uint64_t glay__box_resumes(const GLAY_Box * box);
/* Keep `result` as what the box answered from `token` (a reference is taken to each), when the tree caches. */
void glay__box_resumed_store(const GLAY_Box * box, GLAY_LayoutResult * result, const GLAY_BreakToken * token);
/* A measure result of the box's that admits `space`, or NULL (always NULL when the tree does not cache). Borrowed. */
GLAY_MeasureResult * glay__box_measure_cached(const GLAY_Box * box, const GLAY_ConstraintSpace * space);
/* Keep `result` (a reference is taken) among the box's measure results, when the tree caches. */
void glay__box_measure_store(const GLAY_Box * box, GLAY_MeasureResult * result);
/** Make `box` a region: it and every box around it holds a region's box for its part of a named flow. */
void glay__box_mark_region(GLAY_Box * box);
/** The same, of a fragment box: it is no CSS Region, so it makes no stacking context and no containing block. */
void glay__box_mark_fragment_box(GLAY_Box * box);
/** What is around `box`, which is among the children of no box (glay__box_tree_append_detached()), is `parent` from now on. */
void glay__box_set_around(GLAY_Box * box, GLAY_Box * parent);
/** Whether glay__box_set_around() said what is around `box`: the content of a named flow is in it. */
bool glay__box_flow_root(const GLAY_Box * box);
/** The root element has fragment boxes: `box` is the anonymous box round them, which stands in the initial containing block in place of the root
    element's one box. "Margins of the root element's box do not collapse" (CSS 2, 8.3.1): neither do any of theirs. */
void glay__box_mark_roots(GLAY_Box * box);
bool glay__box_roots(const GLAY_Box * box);
/** The first box of the root element, in initial containing block `icb`; the box round its boxes where there are to be several and is none, and
    NULL where it generates no box. */
const GLAY_Box * glay__box_root_element(const GLAY_Box * icb);
/** The principal writing mode is that of `box`, whatever its style says: a box of the root element, and what stands for one. */
void glay__box_mark_principal(GLAY_Box * box);
bool glay__box_principal(const GLAY_Box * box);
/** Whether `box` shows a part of a named flow: it is a CSS Region, or a fragment box of its element. */
bool glay__box_region(const GLAY_Box * box);
/** Whether `box` is a CSS Region, which is a stacking context and the containing block of what is positioned in it. */
bool glay__box_css_region(const GLAY_Box * box);
/** Whether there is a region's box in `box`. */
bool glay__box_holds_region(const GLAY_Box * box);
/** What `box` is now: a number given to it when it is made and again by glay__box_renew_up(), and never to another box or
    twice in the process, so that what was found of it before (a break token) can be told from what is found now, though a
    new box stands at the address of one that is gone. Never zero. */
uint64_t glay__box_serial(const GLAY_Box * box);
/** The serial `box` had when it was made or last changed itself, and not only what is in it. */
uint64_t glay__box_own(const GLAY_Box * box);
/** The last serial given: what has none above it is as it was now. */
uint64_t glay__box_serial_now(void);
/** `box` stays in place and what it lays out changes (its style): it and every ancestor get a new serial. */
void glay__box_renew_up(GLAY_Box * box);
/** Whether a change was reported that the boxes of the tree do not show yet: a box reads its node's text when it is laid out, so
    it may lay out other text already with the serial it had. */
void glay__box_tree_set_outdated(GLAY_BoxTree * tree, bool outdated);
bool glay__box_outdated(const GLAY_Box * box);
/** Whether `box` is a box by itself though others have its element and pseudo-element: a column's scroll marker, of which each column
    has one (CSS Multi-column 2). Other boxes with one element and pseudo-element are the parts of an inline box that a block broke. */
bool glay__box_alone(const GLAY_Box * box);
/* Drop the cached layout and measure results of `box` and of every ancestor. */
void glay__box_cache_drop_up(GLAY_Box * box);

/** Let go of the measure results kept on the boxes of `tree`; one asked for again is computed again. */
void glay__box_tree_drop_measures(GLAY_BoxTree * tree);
/** Let go of the layout results kept on the boxes of `tree`, the root's among them; one asked for again is computed again. */
void glay__box_tree_drop_layouts(GLAY_BoxTree * tree);
/* Replace a box's style in place (a style change that generates the same boxes). */
void glay__box_set_style(GLAY_Box * box, const void * style, uint64_t style_version);

/** Take away every box below `box`, releasing what each holds; their places are used by boxes appended later. The caller
 *  has released their styles and forgotten what names them. */
void glay__box_drop_children(GLAY_Box * box);

/** Give `box` another mode. */
void glay__box_set_mode(GLAY_Box * box, const GLAY_Mode * mode);
/* A block-level box inside an inline box is the block container's child, not the inline box's (CSS 2 §9.2.1.1 splits the
   inline box around it); the inline box it broke, the innermost one, still positions it (CSS 2 §9.4.3). */
void glay__box_set_split_in(GLAY_Box * box, const GLAY_Box * inline_box);
const GLAY_Box * glay__box_split_in(const GLAY_Box * box);

/* The HTML Standard's rendering of `fieldset` (15.3.13): whether a box is a fieldset element's, and whether it is a
   fieldset's rendered legend, which its parent lays out in its block-start border and is no part of its content. */
void glay__box_set_fieldset(GLAY_Box * box, bool fieldset, bool legend);
bool glay__box_fieldset(const GLAY_Box * box);

/* Whether a box is a `textarea` element's: it keeps its own lines and is no line-clamp container. */
void glay__box_set_textarea(GLAY_Box * box, bool textarea);
bool glay__box_textarea(const GLAY_Box * box);

/* Whether a box is a form control's or a `marquee`'s that CSS Sizing 3, 5.2.2 compresses as a replaced element: its min-content
   contribution takes a cyclic percentage of its preferred inline size against zero. */
void glay__box_set_compressible(GLAY_Box * box, bool compressible, bool slider);
bool glay__box_compressible(const GLAY_Box * box);
/* Whether it is a slider's (an `input` of type `range`), whose min-content size a percentage width compresses too. */
bool glay__box_slider(const GLAY_Box * box);
bool glay__box_legend(const GLAY_Box * box);

/** What walks up a box's ancestors have answered for it, kept so that asking it of every box of a chain walks the chain
    once: a walk ends at the first ancestor that already knows. An answer holds while its key matches the walk's, so it
    needs no clearing. */
typedef struct GLAY_AncestorMemo {
  uint64_t sum_pass;        ///< The walk `sum` belongs to (glay__box_new_pass()).
  GLAY_LogicalOffset sum;   ///< What `position: relative` moves it, with the inline boxes it is in.
  uint64_t sticky_pass;     ///< The walk `sticky` belongs to.
  const GLAY_Box * sticky;  ///< The nearest sticky inline box, itself or around it; NULL: none.
  uint64_t at_pass;         ///< The walk `at` belongs to.
  size_t at;                ///< Its fragment's index in the line being marked.
  uint64_t column_epoch;    ///< The tree's epoch `column` was found in.
  const GLAY_Box * column;  ///< The nearest ruby text in a column, itself or around it; NULL: none.
  uint64_t named_epoch;     ///< The tree's epoch `named` was found in.
  const GLAY_Box * named;   ///< The nearest box, itself or around it, with an `anchor-name`; NULL: none.
  uint64_t scope_epoch;     ///< The tree's epoch `scope` was found in.
  const GLAY_Box * scope;   ///< The nearest box, itself or around it, with an `anchor-scope`; NULL: none.
  uint64_t decorated_epoch; ///< The tree's epoch `decorated` was found in.
  const GLAY_Box * decorated; ///< The nearest box, itself or around it, that a decoration reaches it from; NULL: none.
} GLAY_AncestorMemo;

GLAY_AncestorMemo * glay__box_memo(const GLAY_Box * box);

/** Mark `box`, and so every box it is below, as one that reads the size of its own block axis through a percentage or a
    stretch (its own `height: 50%`, a child's `min-height: 100%`, a `stretch`): what a layout of it at an imposed block
    size can differ in from one at its content's, besides its own size. Marking is cumulative; see glay__box_block_dependent(). */
void glay__box_mark_block_dependent(GLAY_Box * box);
/** Whether `box` or one below it was marked. A box that was not lays out the same at its content's block size whether that size
    is imposed or not, so a flex container need not lay it out again where a stretch gives it the size it already has. */
bool glay__box_block_dependent(const GLAY_Box * box);

/** A key no earlier walk of `box`'s tree had. */
uint64_t glay__box_new_pass(const GLAY_Box * box);

/** Changes whenever a box of the tree is added, moved or restyled, and is never zero. */
uint64_t glay__box_epoch(const GLAY_Box * box);

/** Whether some box of the tree is placed by an anchor (glay__anchors_used()), as found in `epoch`; 0: not looked for. */
typedef struct GLAY_AnchoredMemo {
  uint64_t epoch;
  bool any;
} GLAY_AnchoredMemo;

GLAY_AnchoredMemo * glay__box_anchored_memo(const GLAY_Box * box);

/** Whether `is` holds for some box of `box`'s tree, those that are among the children of no box (glay__box_tree_append_detached()) and what is
    in them too. */
bool glay__box_any(const GLAY_Box * box, bool (*is)(const void * user, const GLAY_Box * box), const void * user);
/* A box out of the normal flow (CSS 2 §9.3): an absolutely or fixed positioned one (CSS Positioned Layout 3), with what
   its outer display was before it was blockified, which says where it would have been in flow (CSS 2 §10.6.4), or a
   float (§9.5), a block-level child of the block container or the inline box it is met in. */
typedef enum GLAY_OutOfFlowBox {
  GLAY_IN_FLOW = 0,
  GLAY_OOF_WAS_BLOCK,   /* block-level: its static position is where the next block would be */
  GLAY_OOF_WAS_INLINE,  /* inline-level: at its place in a line */
  GLAY_OOF_FLOAT,       /* a float */
} GLAY_OutOfFlowBox;
void glay__box_set_out_of_flow(GLAY_Box * box, GLAY_OutOfFlowBox kind);
GLAY_OutOfFlowBox glay__box_out_of_flow(const GLAY_Box * box);
static inline bool glay__box_floats(const GLAY_Box * box) {
  return glay__box_out_of_flow(box) == GLAY_OOF_FLOAT;
}
/* Whether it is absolutely or fixed positioned: its containing block sizes and places it, not its parent. */
static inline bool glay__box_abspos(const GLAY_Box * box) {
  return glay__box_out_of_flow(box) != GLAY_IN_FLOW && !glay__box_floats(box);
}
/* The style a box is set in on a first formatted line a ::first-line styles (CSS Pseudo 4, 2.4), or NULL where that is
   its own style: owned by whoever owns its style (the layout context), which sets it once and releases it with the box. */
void glay__box_set_line_style(GLAY_Box * box, const void * style);
const void * glay__box_line_style(const GLAY_Box * box);
/* A box made in `tree` with `parent` as its parent that is not among `parent`'s children: walking down the tree never
   reaches it, and walking up from it reaches what `parent` does. It is freed with the tree. */
GLAY_Result glay__box_tree_append_detached(GLAY_BoxTree * tree, GLAY_Box * parent, const GLAY_BoxInit * init, GLAY_Box ** out,
    GLAY_Error * error);
/* An atomic inline's twin on a first formatted line a ::first-line restyles (CSS Pseudo 4, 2.4: its content inherits from
   the ::first-line there): a detached copy of its subtree, each box set in its style on that line. Layout lays out the
   twin for the first line's paragraph and the box itself for the others. NULL: none. */
void glay__box_set_line_twin(GLAY_Box * box, GLAY_Box * twin);
GLAY_Box * glay__box_line_twin(const GLAY_Box * box);
/* An atomic inline that box generation made its block container's initial letter (CSS Inline 3, Initial Letter Layout:
   an atomic initial letter), every value it has taken: its automatic block size is the letter's (inline_letter.c,
   glay__inline_letter_block()), and its line places it as the letter. Its line twin is marked with it. */
void glay__box_set_atomic_letter(GLAY_Box * box);
/** Make `box` one of the top layer (CSS Positioned Layout 4), painted at `rank` among them, from 1; 0: not one. */
/* What a box's containing block resolved of the anchor functions of its sizes and margins (anchor positioning), which
   its own layout reads: bytes the box keeps a copy of, compared whole; a change drops what the box cached, and a
   restyle drops them. `size` 0 drops them. */
GLAY_Result glay__box_set_anchored(const GLAY_Box * box, const void * data, size_t size, GLAY_Error * error);
const void * glay__box_anchored(const GLAY_Box * box);

/** One anchor an anchor-positioned box refers to (anchor.c), and the remembered scroll offset it was placed with. */
typedef struct GLAY_AnchorUse {
  const GLAY_Box * anchor;
  GLAY_Unit x, y;
} GLAY_AnchorUse;

/** What an anchor-positioned box's placing used: its default anchor and offset, the axes it compensates for scroll in,
    and every anchor it referred to, the default one among them. */
typedef struct GLAY_AnchorUses {
  const GLAY_Box * standard; /**< NULL: no default anchor. */
  GLAY_Unit x, y;
  bool compensates_x, compensates_y;
  size_t count;
  GLAY_AnchorUse use[];
} GLAY_AnchorUses;

/** A remembered scroll offset the box's next placing takes, by the anchor's element and pseudo-element. */
typedef struct GLAY_AnchorMemory {
  const void * node;
  int pseudo;
  GLAY_Unit x, y;
} GLAY_AnchorMemory;

/** Keep a copy of `uses` on the box (NULL: none). */
GLAY_Result glay__box_set_anchor_uses(const GLAY_Box * box, const GLAY_AnchorUses * uses, GLAY_Error * error);
const GLAY_AnchorUses * glay__box_anchor_uses(const GLAY_Box * box);
/** How many of the tree's boxes have anchors. */
size_t glay__box_tree_anchor_users(const GLAY_BoxTree * tree);
/** Give the box the offsets its next placing takes, dropping what it and the boxes round it cached. */
GLAY_Result glay__box_set_anchor_memory(const GLAY_Box * box, const GLAY_AnchorMemory * memory, size_t count,
    bool drop, GLAY_Error * error);
const GLAY_AnchorMemory * glay__box_anchor_memory(const GLAY_Box * box, size_t * count);

/** @name Position options (CSS Anchor Positioning 1, "Applying Position Fallback")
 *
 * A box laid out with one of its position options has that option's style for its style while the layout that chose it
 * stands: glay_box_style() answers it, and glay__box_base_style() the box's own computed style. The box releases it.
 *  @{ */
typedef void (*GLAY_StyleReleaseFn)(void * style);
/** Give the box style `style` in place of its own (NULL: its own again), releasing what it had; drops what the box cached.
 */
void glay__box_set_option_style(const GLAY_Box * box, void * style, GLAY_StyleReleaseFn release);
const void * glay__box_base_style(const GLAY_Box * box);
/** What the last placing of a box with position options, or of one `position-visibility` may hide, came to. */
typedef struct GLAY_PositionState {
  size_t option;                  /**< The entry of `position-try-fallbacks` in effect; SIZE_MAX: the base styles. */
  const void * containing;        /**< The containing block's node at that placing; NULL: the initial containing block. */
  GMARK_CSS_Flow containing_flow; /**< The containing block's flow. */
  bool has_options;               /**< The box has position options: the caller is told which is in effect. */
  bool placed;                    /**< The box has been placed, so `containing` says where. */
  bool recalculated;              /**< The option in effect is not the recorded one: its scroll offsets are fresh. */
  bool hidden;                    /**< `position-visibility: anchor-valid` or `no-overflow` hides it, */
  bool clipped;                   /**< or `anchor-visible` does. */
  GLAY_Unit shift_x, shift_y;     /**< The default scroll shift the option was judged with. */
} GLAY_PositionState;
/** The box's state, writable. */
GLAY_PositionState * glay__box_position_state(const GLAY_Box * box);
/** Judge the box's position option with default scroll shift `x`, `y`, and lay it and the boxes round it out again. */
void glay__box_shift_option(const GLAY_Box * box, GLAY_Unit x, GLAY_Unit y);
/** Mark the box as one the caller is told the option of, or `position-visibility` judges; counted on the tree. */
void glay__box_set_positioned_by_option(const GLAY_Box * box, bool tracked);
/** GLAY_Limits::max_position_options of the tree's limits. */
size_t glay__box_tree_max_options(const GLAY_BoxTree * tree);
/** GLAY_Limits::max_position_layouts of the tree's limits. */
uint64_t glay__box_tree_max_layouts(const GLAY_BoxTree * tree);
/** Drop what is kept of the boxes under `top`, not of `top`. */
void glay__box_cache_drop_down(GLAY_Box * top);
/** How many of the tree's boxes are so marked. */
size_t glay__box_tree_option_users(const GLAY_BoxTree * tree);
/** @} */

void glay__box_set_top(GLAY_Box * box, uint32_t rank);
uint32_t glay__box_top(const GLAY_Box * box);
bool glay__box_atomic_letter(const GLAY_Box * box);
/* Set a box's generated text (box.h, glay_box_text()) to a copy of `length` bytes. ::GLAY_ERR_OOM leaves it as it was. */
GLAY_Result glay__box_set_text(GLAY_Box * box, const char * utf8, size_t length, GLAY_Error * error);
/* Say that the box's text is the `length` bytes at `offset` of text node `node`'s data (box.h, glay_box_text_source()); a
   NULL node says it is not a slice of one. Setting the text again does not change it: whoever changes what the text is
   changes this. */
void glay__box_set_text_source(GLAY_Box * box, const void * node, size_t offset);
/** The unit of an entry of a `cols` or `rows` attribute (HTML, "rules for parsing a list of dimensions"). */
typedef enum GLAY_FramesetUnit { GLAY_FRAMESET_ABSOLUTE = 0, GLAY_FRAMESET_PERCENTAGE, GLAY_FRAMESET_RELATIVE } GLAY_FramesetUnit;
typedef struct GLAY_FramesetTrack {
  uint64_t amount; /* absolute: layout units, zoomed; a percentage: millionths of a percent; relative: the number */
  uint8_t unit;    /* a GLAY_FramesetUnit */
} GLAY_FramesetTrack;
/** What box generation read of a frameset's attributes. */
typedef struct GLAY_BoxFrameset {
  GLAY_Unit border; /* the used width of the space between two tracks, zoomed */
  size_t columns, rows; /* neither is 0 */
  GLAY_FramesetTrack track[]; /* the columns, then the rows */
} GLAY_BoxFrameset;
/** Give the box a zeroed record, which its tree owns; NULL, with the error, on no memory. */
GLAY_BoxFrameset * glay__box_make_frameset(GLAY_Box * box, size_t columns, size_t rows, GLAY_Error * error);
/** The record of a frameset's box, or NULL. */
const GLAY_BoxFrameset * glay__box_frameset(const GLAY_Box * box);

/* What box generation found of a replaced box's content (design.md §12, replaced elements). */
typedef struct GLAY_BoxReplaced {
  GLAY_Replaced content;  /* the caller's measurement, every field (an older caller's missing ones absent) */
  bool anonymous;         /* an anonymous replaced element (an image among generated content, a marker image): its
                             non-inherited properties are their initial values, whatever the style it shares says */
  GLAY_Unit default_width, default_height; /* the default object size (CSS Images 3, 4.3): 300px by 150px, or a marker
                                              image's 1em square (CSS Lists 3, 3.3) */
  bool object_sized;      /* sized by CSS Images 3's default sizing algorithm alone (a marker image): a ratio with no
                             natural size is contained in the default object size, never stretched to its container */
  size_t content_image;    /* which image of a pseudo-element's content the box is for, from 1 (glay_box_content_image()) */
  const void * content_style; /* the style whose `content` the image is among, where the box's own is not it (an image that is a
                                 flex or grid item); a reference the layout context owns (glay_box_content_style()) */
  bool svg_root;           /* an SVG `svg` element: its automatic width is 100% (SVG 2, 8.2), so it is a compressible replaced element,
                              which contributes nothing to a min-content size (CSS Sizing 3, 5.2.2) */
} GLAY_BoxReplaced;

/* The environment's device pixel ratio as layout uses it: 1 for a value that is not finite and positive (or NULL). */
double glay__device_pixel_ratio(const GLAY_Environment * env);

/* A length a caller gives in CSS px, in device px. */
static inline GLAY_Unit glay__device(GLAY_Unit css, double ratio) {
  return glay_unit_from_css_px(glay_unit_to_px(css), ratio, NULL);
}

/* The environment's lengths as layout uses them: given in CSS px, used in device px (<ghoti.io/layout/unit.h>). Nothing
   else reads the fields (tools/check-scale.sh). */
GLAY_Unit glay__viewport_width(const GLAY_Environment * env);
GLAY_Unit glay__viewport_height(const GLAY_Environment * env);
GLAY_Unit glay__scrollbar_thickness(const GLAY_Environment * env, bool thin); /* never negative */
/* `env` with a viewport of `width` by `height`, in device px: to the unit in CSS px, as the field is. */
GLAY_Environment glay__environment_of(const GLAY_Environment * env, GLAY_Unit width, GLAY_Unit height);

/* Keep a copy of `replaced` as the box's: the box is a replaced element. ::GLAY_ERR_OOM leaves it as it was. */
GLAY_Result glay__box_set_replaced(GLAY_Box * box, const GLAY_BoxReplaced * replaced, GLAY_Error * error);
/* The box's replaced content, or NULL when it is not a replaced element. */
const GLAY_BoxReplaced * glay__box_replaced(const GLAY_Box * box);
/* A text run that is a leader() (CSS Generated Content 3): its text is the leader string. */
void glay__box_set_leader(GLAY_Box * box);
bool glay__box_leader(const GLAY_Box * box);

/* The sides of the floats that the box of a forced break clears (`clear` on an HTML `br`, whose own style the box does not
   have): GLAY_EXCLUSION_SIDE_*, 0 for none, as its block container's flow makes them. */
void glay__box_set_break_clear(GLAY_Box * box, unsigned sides);
unsigned glay__box_break_clear(const GLAY_Box * box);

/* Whether the last laying of the box that looked found exclusions it is the containing block of (CSS Exclusions 1). It says which of its
   layings comes first and nothing about what they give, so one that is out of date costs a laying and no more. */
void glay__box_note_excludes(const GLAY_Box * box, bool excludes);
bool glay__box_excludes(const GLAY_Box * box);

/* What the HTML Standard's rendering rules ask of a box (styled.h, GLAY_HtmlRendering), as box generation resolved them. */
typedef struct GLAY_BoxHtml {
  GLAY_HtmlAlign aligned;  /* the "align descendants" of the nearest ancestor that has one, when the box has no applicable
                              align of its own: what an over-constrained box is aligned by (block_place.c) */
  bool middle_on_baseline; /* its margin box's vertical middle is its baseline */
  bool vertical_marquee;   /* its automatic block size is 200px */
  bool button;             /* a `button`: its automatic inline size is its fit-content size, as in no other block box */
  bool control;            /* a form control, a `meter` or a `progress`: one picture, which no break divides */
  /* In a document in quirks mode, and false in any other: */
  bool nowrap; /* it has a `nowrap` attribute (a cell's least min-content width, Quirks Mode Standard, 3.9) */
  bool img;    /* an `img`, which has no soft wrap opportunity beside it in a measured cell (3.8) */
  bool table;  /* a `table`, which no decoration propagates into (3.11) */
} GLAY_BoxHtml;

void glay__box_set_html(GLAY_Box * box, const GLAY_BoxHtml * html);

/* Whether a box skips its contents (CSS Containment 2, 4: `content-visibility: hidden`, or `auto` on an element not
   relevant to the user), as box generation decided: it then has size containment, which `contain` alone may not give
   it. With it, the element's last remembered size (CSS Sizing 4, 5.2.2), as the caller's view source gave it when the
   box was made: `contain-intrinsic-width: auto` and `-height: auto` read it while the box skips. */
typedef struct GLAY_BoxSkip {
  bool skipping;
  bool remembered;      /* the element has a last remembered size */
  GLAY_Unit width, height; /* with it: its principal box's inner width and height */
} GLAY_BoxSkip;

void glay__box_set_skip(GLAY_Box * box, const GLAY_BoxSkip * skip);
/* Never NULL for a box: zero when it does not skip. */
const GLAY_BoxSkip * glay__box_skip(const GLAY_Box * box);

/** The last of its children, or NULL. */
GLAY_Box * glay__box_last_child(const GLAY_Box * box);

/** Make `box` the first of its parent's children. */
void glay__box_move_to_start(GLAY_Box * box);

/** Make `box` the last of its parent's children. */
void glay__box_move_to_end(GLAY_Box * box);

/* Move `box`, its parent's last child, to just after `after`, a child of the same parent (a box made once the boxes after
   it were: the images of a counter representation, known when the walk ends). */
void glay__box_move_after(GLAY_Box * box, GLAY_Box * after);
/* Put `around`, its parent's last child, with no children, where `box`, an earlier child of the same parent, is, and `box` in
   it. */
void glay__box_wrap(GLAY_Box * box, GLAY_Box * around);
/* Never NULL for a box: zero when nothing applies. */
const GLAY_BoxHtml * glay__box_html(const GLAY_Box * box);
GLAY_BoxCounts * glay__box_tree_counts(const GLAY_BoxTree * tree);
GLAY_BoxTree * glay__box_tree(const GLAY_Box * box);

/* The first of `b` and its following siblings that is in flow, skipping floats and absolutely and fixed positioned boxes, which
   take no part in their parent's formatting context. */
static inline const GLAY_Box * glay__inflow_from(const GLAY_Box * b) {
  while (b && glay__box_out_of_flow(b)) {
    b = glay_box_next_sibling(b);
  }
  return b;
}
static inline const GLAY_Box * glay__inflow_first(const GLAY_Box * box) {
  return glay__inflow_from(glay_box_first_child(box));
}
static inline const GLAY_Box * glay__inflow_next(const GLAY_Box * box) {
  return glay__inflow_from(glay_box_next_sibling(box));
}

/* Negative where `a` comes before `b` in the box tree, positive where after, 0 where they are one box. */
static inline int glay__box_tree_order(const GLAY_Box * a, const GLAY_Box * b) {
  size_t da = 0, db = 0;
  for (const GLAY_Box * x = a; x; x = glay_box_parent(x)) {
    da++;
  }
  for (const GLAY_Box * x = b; x; x = glay_box_parent(x)) {
    db++;
  }
  for (; da > db; da--) {
    if ((a = glay_box_parent(a)) == b) {
      return 1;
    }
  }
  for (; db > da; db--) {
    if ((b = glay_box_parent(b)) == a) {
      return -1;
    }
  }
  if (a == b) {
    return 0;
  }
  while (glay_box_parent(a) != glay_box_parent(b)) {
    a = glay_box_parent(a);
    b = glay_box_parent(b);
  }
  /* From both at once, so that two near each other are told apart in a few steps however many siblings they have. */
  for (const GLAY_Box * x = a, * y = b;;) {
    if (!(x = glay_box_next_sibling(x)) || y == a) {
      return 1;
    }
    if (!(y = glay_box_next_sibling(y)) || x == b) {
      return -1;
    }
  }
}

#endif // GHOTI_IO_GLAY_BOX_INTERNAL_H
