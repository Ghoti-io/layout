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
 * The box tree (box.h). Boxes are carved from chunks the tree owns, so a box never moves,
 * appending costs one allocation per chunk, and destroying the tree walks the chunk list.
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/box.h>

#include <ghoti.io/cutil/atomic.h>

#include "box_internal.h"
#include "fragment_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BOXES_PER_CHUNK 256
#define BOXES_PER_SMALL_CHUNK 8

/* An answer to a resume, and the token it was resumed from. */
typedef struct Resumed {
  GLAY_LayoutResult * result;
  GLAY_BreakToken * token;
} Resumed;

struct GLAY_Box {
  GLAY_BoxTree * tree;
  GLAY_Box * parent;
  GLAY_Box * first_child;
  GLAY_Box * last_child;
  GLAY_Box * next_sibling;
  const void * node;
  GLAY_Pseudo pseudo;
  bool anonymous;
  uint64_t serial;            /* glay__box_serial() */
  uint64_t own;               /* glay__box_own() */
  const GLAY_Mode * mode;
  const void * style;
  uint64_t style_version;
  const void * line_style;    /* on a ::first-line's first line (box_internal.h); NULL: its own style */
  GLAY_Box * line_twin;       /* its subtree restyled for a ::first-line's first line (box_internal.h); NULL: none */
  bool atomic_letter;         /* an atomic initial letter (box_internal.h) */
  bool roots, principal; /* the box round the root element's fragment boxes; it has the principal writing mode (box_internal.h) */
  bool region, css_region, holds_region; /* it shows a part of a named flow; it is a CSS Region; there is a region's box below it (box_internal.h) */
  bool flow_root;             /* glay__box_flow_root() */
  bool block_dependent;       /* it or a box below it reads a percentage or a stretch of its block size (box_internal.h) */
  uint64_t content_version;
  GLAY_LayoutResult * cached; /* the box's last layout result, when the tree caches (box_internal.h) */
  GLAY_LayoutResult ** older; /* the results before it, most recently used first, `older_count` of them; NULL: none */
  uint16_t older_count, older_cap;
  Resumed * resumed;          /* its last answers to a resume, most recently used first, GLAY_RESUMED_SLOTS of them; NULL: none */
  GLAY_MeasureResult * measured[GLAY_MEASURE_SLOTS]; /* its last measure results, most recent first */
  char * text;                /* a pseudo-element box's generated text, owned by the tree; NULL for none */
  size_t text_length;
  const void * text_node;     /* the text node whose data `text` is a slice of (box_internal.h); NULL: none */
  size_t text_offset;         /* the byte of that data it begins at */
  bool leader;                 /* a text run that is a leader() */
  bool in_formula;             /* a box above it is of a formula (box_math.h) */
  uint8_t break_clear;         /* the sides a forced break clears (box_internal.h) */
  bool excludes;               /* its last laying found exclusions of its own (box_internal.h) */
  void * anchored;             /* what its containing block resolved of its anchor functions (box_internal.h) */
  size_t anchored_size;
  GLAY_AnchorUses * uses;      /* an anchor-positioned box's anchors (box_internal.h); NULL: none */
  GLAY_AnchorMemory * memory;  /* the remembered scroll offsets its next placing takes, `memory_count` of them */
  size_t memory_count;
  GLAY_BoxReplaced * replaced; /* a replaced box's content, owned by the tree; NULL for a box that is not one */
  GLAY_BoxMath * math;         /* what it is in a formula, owned by the tree; NULL for a box of none */
  GLAY_BoxFrameset * frameset; /* its lists of columns and rows, owned by the tree; NULL for a box of no frameset */
  GLAY_BoxHtml html;           /* what the HTML rendering rules ask of the box (box_internal.h) */
  GLAY_BoxSkip skip;           /* whether it skips its contents, and its last remembered size (box_internal.h) */
  const GLAY_Box * split_in;   /* a block-level box's innermost split inline box (box_internal.h); NULL: none */
  bool fieldset;               /* the box of an HTML fieldset element (box_internal.h) */
  bool legend;                 /* a fieldset's rendered legend */
  bool textarea;               /* the box of a `textarea` element (box_internal.h) */
  bool compressible;           /* the box of a compressible form control (box_internal.h) */
  bool slider;                 /* the box of an `input` of type `range` */
  GLAY_BoxTable table;         /* its part in a table (box_internal.h) */
  uint64_t points[2];          /* glay__box_point() */
  uint8_t out_of_flow;         /* GLAY_OutOfFlowBox (box_internal.h) */
  uint32_t top; /* a box of the top layer: its rank in painting it, from 1; 0 for one that is not */
  void * option_style;        /* the style of the position option in effect (box_internal.h); NULL: none */
  GLAY_StyleReleaseFn option_release;
  GLAY_PositionState position;
  bool position_tracked;
  GLAY_AncestorMemo memo;
  bool quiet, untouched, apart; /* glay__box_set_reach() */
  bool contained, wants_no_item, exported; /* glay__box_set_contained(), glay__box_set_exported() */
  bool ran_in; /* glay__box_set_ran_in() */
  GLAY_BoxItem item;                       /* glay__box_set_item() */
  bool freed; /* taken away (glay__box_drop_children()): its place waits for another box, chained by `next_sibling` */
};

typedef struct Chunk {
  struct Chunk * next;
  size_t used, cap;
  GLAY_Box boxes[];
} Chunk;

struct GLAY_BoxTree {
  const GLAY_Allocator * allocator;
  uint64_t max_boxes;
  uint64_t max_position_options;
  uint64_t max_position_layouts;
  size_t count;
  size_t chunk; /* how many boxes its next chunk has room for */
  GLAY_Box * root;
  Chunk * chunks; /* newest first */
  bool caching;
  GLAY_BoxCounts counts;
  size_t anchor_users; /* boxes with `uses` */
  size_t option_users; /* boxes with `position_tracked` */
  uint64_t passes;     /* glay__box_new_pass() */
  uint64_t mutations;  /* glay__box_epoch() */
  GLAY_AnchoredMemo anchored; /* glay__box_anchored_memo() */
  bool outdated;       /* glay__box_tree_set_outdated() */
  GLAY_Box * spare;    /* the free places, chained by `next_sibling` */
  struct GLAY_ResultKey * keys[GLAY_KEY_SLOTS]; /* glay__box_key_slot(): one reference each, or NULL */
};

/* A number no box of the process had before: 64 bits do not come round. */
static uint64_t last_serial = 0;

static uint64_t new_serial(void) {
  return gcu_atomic_fetch_add_u64(&last_serial, 1) + 1;
}

uint64_t glay__box_serial_now(void) {
  return gcu_atomic_fetch_add_u64(&last_serial, 0);
}

/* Drop every layout result `box` keeps. */
static void cache_clear_layouts(const GLAY_BoxTree * tree, GLAY_Box * box) {
  glay_layout_result_unref(box->cached);
  box->cached = NULL;
  for (size_t i = 0; i < box->older_count; i++) {
    glay_layout_result_unref(box->older[i]);
  }
  tree->allocator->free_fn(tree->allocator->ctx, box->older);
  box->older = NULL;
  box->older_count = box->older_cap = 0;
  if (box->resumed) {
    for (size_t i = 0; i < GLAY_RESUMED_SLOTS; i++) {
      glay_layout_result_unref(box->resumed[i].result);
      glay_break_token_unref(box->resumed[i].token);
    }
    tree->allocator->free_fn(tree->allocator->ctx, box->resumed);
    box->resumed = NULL;
  }
}

/* The next box of the subtree of `top` after `box`, in document order; NULL after the last. */
static GLAY_Box * next_in(const GLAY_Box * top, GLAY_Box * box) {
  if (glay_box_first_child(box)) {
    return glay_box_first_child(box);
  }
  for (; box != top; box = glay_box_parent(box)) {
    if (glay_box_next_sibling(box)) {
      return glay_box_next_sibling(box);
    }
  }
  return NULL;
}

/* A subtree of more boxes than this keeps what it has: laying it out again could cost as much as the document. */
#define FORGET_BOXES 8

void glay__box_forget_earlier(const GLAY_Box * box) {
  GLAY_Box * top = (GLAY_Box *)(uintptr_t)box; /* the cache is the tree's, not the mode's view of the box */
  size_t count = 0;
  for (GLAY_Box * b = top; b; b = next_in(top, b)) {
    if (++count > FORGET_BOXES) {
      return;
    }
  }
  for (GLAY_Box * b = top; b; b = next_in(top, b)) {
    for (size_t i = 0; i < b->older_count; i++) {
      glay_layout_result_unref(b->older[i]);
    }
    b->tree->allocator->free_fn(b->tree->allocator->ctx, b->older);
    b->older = NULL;
    b->older_count = b->older_cap = 0;
  }
}

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
}

GLAY_Result glay_box_tree_create(const GLAY_Allocator * allocator, const GLAY_Limits * limits,
    GLAY_BoxTree ** out, GLAY_Error * error) {
  GLAY_Limits lim;
  GLAY_BoxTree * t;
  GLAY_Result r;
  if (!out) {
    fail(error, GLAY_ERR_INVALID, "A box tree needs somewhere to go", NULL);
    return GLAY_ERR_INVALID;
  }
  r = glay_limits_resolve(limits, &lim, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!allocator) {
    allocator = glay_allocator_default();
  }
  t = (GLAY_BoxTree *)allocator->calloc_fn(allocator->ctx, 1, sizeof(*t));
  if (!t) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a box tree", NULL);
    return GLAY_ERR_OOM;
  }
  t->allocator = allocator;
  t->max_boxes = lim.max_boxes;
  t->chunk = BOXES_PER_CHUNK;
  /* CSS Anchor Positioning 1, "Applying Position Fallback": "This limit must be at least five." */
  t->max_position_options = lim.max_position_options < 5 ? 5 : lim.max_position_options;
  t->max_position_layouts = lim.max_position_layouts;
  *out = t;
  return GLAY_OK;
}

/* Release what box `box` holds. */
static void box_release(GLAY_BoxTree * tree, GLAY_Box * box) {
  cache_clear_layouts(tree, box);
  for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
    glay_measure_result_unref(box->measured[k]);
  }
  tree->allocator->free_fn(tree->allocator->ctx, box->text);
  tree->allocator->free_fn(tree->allocator->ctx, box->replaced);
  tree->allocator->free_fn(tree->allocator->ctx, box->math);
  tree->allocator->free_fn(tree->allocator->ctx, box->frameset);
  tree->allocator->free_fn(tree->allocator->ctx, box->anchored);
  tree->allocator->free_fn(tree->allocator->ctx, box->uses);
  tree->allocator->free_fn(tree->allocator->ctx, box->memory);
  if (box->option_style) {
    box->option_release(box->option_style);
  }
}

void glay__box_drop_children(GLAY_Box * box) {
  GLAY_BoxTree * tree = box->tree;
  GLAY_Box * b = box->first_child;
  /* Leaves first, so that no walk holds a box that is gone. */
  while (b) {
    if (b->first_child) {
      b = b->first_child;
      continue;
    }
    GLAY_Box * parent = b->parent;
    parent->first_child = b->next_sibling;
    GLAY_Box * next = b->next_sibling ? b->next_sibling : parent == box ? NULL : parent;
    box_release(tree, b);
    memset(b, 0, sizeof *b);
    b->tree = tree;
    b->freed = true;
    b->next_sibling = tree->spare;
    tree->spare = b;
    tree->count--;
    b = next;
  }
  box->first_child = box->last_child = NULL;
  tree->mutations++;
}

void glay__box_discard(GLAY_Box * box) {
  GLAY_BoxTree * tree = box->tree;
  glay__box_drop_children(box);
  box_release(tree, box);
  memset(box, 0, sizeof *box);
  box->tree = tree;
  box->freed = true;
  box->next_sibling = tree->spare;
  tree->spare = box;
  tree->count--;
}

void glay__box_detach_children(GLAY_Box * parent, bool (*take)(void * user, GLAY_Box * child), void * user) {
  GLAY_Box * before = NULL;
  for (GLAY_Box * b = parent->first_child, * next; b; b = next) {
    next = b->next_sibling;
    if (!take(user, b)) {
      before = b;
      continue;
    }
    if (before) {
      before->next_sibling = next;
    }
    else {
      parent->first_child = next;
    }
    if (parent->last_child == b) {
      parent->last_child = before;
    }
    b->parent = NULL;
    b->next_sibling = NULL;
  }
  parent->tree->mutations++;
}

void glay__box_move_tail(GLAY_Box * from, GLAY_Box * mark, GLAY_Box * to) {
  GLAY_Box * first = mark ? mark->next_sibling : from->first_child;
  GLAY_Box * const last = from->last_child;
  if (!first) {
    return;
  }
  if (mark) {
    mark->next_sibling = NULL;
  }
  else {
    from->first_child = NULL;
  }
  from->last_child = mark;
  if (to->last_child) {
    to->last_child->next_sibling = first;
  }
  else {
    to->first_child = first;
  }
  to->last_child = last;
  for (GLAY_Box * b = first; b; b = b->next_sibling) {
    b->parent = to;
  }
  from->tree->mutations++;
}

void glay__box_attach(GLAY_Box * parent, GLAY_Box * box) {
  box->parent = parent;
  if (parent->last_child) {
    parent->last_child->next_sibling = box;
  }
  else {
    parent->first_child = box;
  }
  parent->last_child = box;
  parent->tree->mutations++;
}

void glay__box_set_mode(GLAY_Box * box, const GLAY_Mode * mode) {
  box->mode = mode;
}

void glay_box_tree_destroy(GLAY_BoxTree * tree) {
  Chunk * c;
  if (!tree) {
    return;
  }
  c = tree->chunks;
  while (c) {
    Chunk * next = c->next;
    for (size_t i = 0; i < c->used; i++) {
      box_release(tree, &c->boxes[i]); /* (a free place holds nothing, and releasing nothing does nothing) */
    }
    tree->allocator->free_fn(tree->allocator->ctx, c);
    c = next;
  }
  for (size_t i = 0; i < GLAY_KEY_SLOTS; i++) {
    glay__result_key_unref(tree->keys[i]);
  }
  tree->allocator->free_fn(tree->allocator->ctx, tree);
}

struct GLAY_ResultKey ** glay__box_key_slot(const GLAY_Box * box, const GLAY_Allocator * allocator, uint64_t hash) {
  GLAY_BoxTree * tree = box ? box->tree : NULL;
  return tree && tree->allocator == allocator ? &tree->keys[hash % GLAY_KEY_SLOTS] : NULL;
}

static GLAY_Result append_box(GLAY_BoxTree * tree, GLAY_Box * parent, const GLAY_BoxInit * init, bool linked, GLAY_Box ** out,
    GLAY_Error * error);

GLAY_Result glay_box_tree_append(GLAY_BoxTree * tree, GLAY_Box * parent, const GLAY_BoxInit * init,
    GLAY_Box ** out, GLAY_Error * error) {
  return append_box(tree, parent, init, true, out, error);
}

GLAY_Result glay__box_tree_append_detached(GLAY_BoxTree * tree, GLAY_Box * parent, const GLAY_BoxInit * init, GLAY_Box ** out,
    GLAY_Error * error) {
  if (!parent) {
    fail(error, GLAY_ERR_INVALID, "A detached box has a parent", "parent");
    return GLAY_ERR_INVALID;
  }
  return append_box(tree, parent, init, false, out, error);
}

static GLAY_Result append_box(GLAY_BoxTree * tree, GLAY_Box * parent, const GLAY_BoxInit * init, bool linked, GLAY_Box ** out,
    GLAY_Error * error) {
  GLAY_Box * b;
  if (!tree || !init || !out) {
    fail(error, GLAY_ERR_INVALID, "Appending a box needs a tree, what the box is made from, and somewhere to put it", NULL);
    return GLAY_ERR_INVALID;
  }
  if (!init->mode) {
    fail(error, GLAY_ERR_INVALID, "A box needs the mode that lays it out", "mode");
    return GLAY_ERR_INVALID;
  }
  if ((int)init->pseudo < (int)GLAY_PSEUDO_NONE || (int)init->pseudo > (int)GLAY_PSEUDO_LAST) {
    fail(error, GLAY_ERR_INVALID, "A box's pseudo-element kind is outside the enumeration", "pseudo");
    return GLAY_ERR_INVALID;
  }
  /* An anonymous box has no node, so a pseudo-element on one fails the second test too. */
  if ((init->anonymous && init->node) || (init->pseudo != GLAY_PSEUDO_NONE && !init->node)) {
    fail(error, GLAY_ERR_INVALID, "An anonymous box has no node and no pseudo-element; a pseudo-element box has its originating node", "node");
    return GLAY_ERR_INVALID;
  }
  if (parent ? parent->tree != tree : tree->root != NULL) {
    fail(error, GLAY_ERR_INVALID, parent ? "The parent belongs to another tree" : "The tree already has a root", "parent");
    return GLAY_ERR_INVALID;
  }
  if ((uint64_t)tree->count >= tree->max_boxes) {
    fail(error, GLAY_ERR_LIMIT, "The tree has as many boxes as the limit allows", "max_boxes");
    return GLAY_ERR_LIMIT;
  }
  if (!tree->spare && (!tree->chunks || tree->chunks->used == tree->chunks->cap)) {
    Chunk * c = (Chunk *)tree->allocator->malloc_fn(tree->allocator->ctx, sizeof(Chunk) + tree->chunk * sizeof(GLAY_Box));
    if (!c) {
      fail(error, GLAY_ERR_OOM, "Out of memory growing the box tree", NULL);
      return GLAY_ERR_OOM;
    }
    c->next = tree->chunks;
    c->used = 0;
    c->cap = tree->chunk;
    tree->chunks = c;
    tree->chunk = BOXES_PER_CHUNK;
  }
  if (tree->spare) {
    b = tree->spare;
    tree->spare = b->next_sibling;
  }
  else {
    b = &tree->chunks->boxes[tree->chunks->used++];
  }
  memset(b, 0, sizeof(*b));
  b->tree = tree;
  b->parent = parent;
  b->node = init->node;
  b->pseudo = init->pseudo;
  b->anonymous = init->anonymous;
  b->serial = b->own = new_serial();
  b->mode = init->mode;
  b->style = init->style;
  b->style_version = init->style_version;
  b->content_version = init->content_version;
  b->in_formula = parent && (parent->math || parent->in_formula);
  if (parent && linked) {
    if (parent->last_child) {
      parent->last_child->next_sibling = b;
    }
    else {
      parent->first_child = b;
    }
    parent->last_child = b;
  }
  else if (!parent) {
    tree->root = b;
  }
  tree->count++;
  tree->counts.boxes++;
  tree->mutations++;
  *out = b;
  return GLAY_OK;
}

GLAY_AncestorMemo * glay__box_memo(const GLAY_Box * box) {
  return &((GLAY_Box *)box)->memo;
}

uint64_t glay__box_new_pass(const GLAY_Box * box) {
  return ++box->tree->passes;
}

GLAY_AnchoredMemo * glay__box_anchored_memo(const GLAY_Box * box) {
  return &box->tree->anchored;
}

bool glay__box_any(const GLAY_Box * box, bool (*is)(const void * user, const GLAY_Box * box), const void * user) {
  for (const Chunk * c = box->tree->chunks; c; c = c->next) {
    for (size_t i = 0; i < c->used; i++) {
      if (!c->boxes[i].freed && is(user, &c->boxes[i])) {
        return true;
      }
    }
  }
  return false;
}

uint64_t glay__box_epoch(const GLAY_Box * box) {
  return box->tree->mutations + 1;
}

GLAY_Box * glay__box_last_child(const GLAY_Box * box) {
  return box->last_child;
}

void glay__box_move_to_start(GLAY_Box * box) {
  GLAY_Box * parent = box->parent;
  GLAY_Box * before = parent->first_child;
  box->tree->mutations++;
  if (before == box) {
    return;
  }
  while (before->next_sibling != box) {
    before = before->next_sibling;
  }
  before->next_sibling = box->next_sibling;
  if (parent->last_child == box) {
    parent->last_child = before;
  }
  box->next_sibling = parent->first_child;
  parent->first_child = box;
}

void glay__box_move_to_end(GLAY_Box * box) {
  GLAY_Box * parent = box->parent;
  box->tree->mutations++;
  GLAY_Box ** link = &parent->first_child;
  if (parent->last_child == box) {
    return;
  }
  while (*link != box) {
    link = &(*link)->next_sibling;
  }
  *link = box->next_sibling;
  box->next_sibling = NULL;
  parent->last_child->next_sibling = box;
  parent->last_child = box;
}

void glay__box_move_after(GLAY_Box * box, GLAY_Box * after) {
  GLAY_Box * parent = box->parent;
  GLAY_Box * before = NULL;
  box->tree->mutations++;
  if (box == after || after->next_sibling == box) {
    return;
  }
  for (GLAY_Box * k = parent->first_child; k != box; k = k->next_sibling) {
    before = k;
  }
  /* `box` is the last child and `after` comes before it, so `before` is a child. */
  before->next_sibling = NULL;
  parent->last_child = before;
  box->next_sibling = after->next_sibling;
  after->next_sibling = box;
  if (parent->last_child == after) {
    parent->last_child = box;
  }
}

void glay__box_wrap(GLAY_Box * box, GLAY_Box * around) {
  GLAY_Box * parent = box->parent;
  GLAY_Box ** link = &parent->first_child;
  glay__box_move_after(around, box);
  while (*link != box) {
    link = &(*link)->next_sibling;
  }
  *link = around;
  box->next_sibling = NULL;
  box->parent = around;
  around->first_child = around->last_child = box;
}

GLAY_Box * glay_box_tree_root(const GLAY_BoxTree * tree) {
  return tree->root;
}

size_t glay_box_tree_count(const GLAY_BoxTree * tree) {
  return tree->count;
}

GLAY_Box * glay_box_parent(const GLAY_Box * box) {
  return box->parent;
}

GLAY_Box * glay_box_first_child(const GLAY_Box * box) {
  return box->first_child;
}

GLAY_Box * glay_box_next_sibling(const GLAY_Box * box) {
  return box->next_sibling;
}

const void * glay_box_node(const GLAY_Box * box) {
  return box->node;
}

GLAY_Pseudo glay_box_pseudo(const GLAY_Box * box) {
  return box->pseudo;
}

bool glay__box_alone(const GLAY_Box * box) {
  return box->pseudo == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || box->pseudo == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER;
}

bool glay_box_anonymous(const GLAY_Box * box) {
  return box->anonymous;
}

const GLAY_Mode * glay_box_mode(const GLAY_Box * box) {
  return box->mode;
}

const void * glay_box_style(const GLAY_Box * box) {
  return box->option_style ? box->option_style : box->style;
}

const void * glay__box_base_style(const GLAY_Box * box) {
  return box->style;
}

uint64_t glay_box_style_version(const GLAY_Box * box) {
  return box->style_version;
}

uint64_t glay_box_content_version(const GLAY_Box * box) {
  return box->content_version;
}

const char * glay_box_text(const GLAY_Box * box, size_t * length) {
  if (length) {
    *length = box ? box->text_length : 0;
  }
  return box ? box->text : NULL;
}

/* ---- the result cache (box_internal.h) ---- */

void glay__box_tree_set_caching(GLAY_BoxTree * tree, bool caching) {
  tree->caching = caching;
}

void glay__box_tree_set_small(GLAY_BoxTree * tree) {
  tree->chunk = BOXES_PER_SMALL_CHUNK;
}

void glay__box_set_reach(GLAY_Box * box, bool quiet, bool untouched, bool apart) {
  box->quiet = quiet;
  box->untouched = untouched;
  box->apart = apart;
}

void glay__box_set_contained(GLAY_Box * box, bool contained, bool wants_no_item) {
  box->contained = contained;
  box->wants_no_item = wants_no_item;
}

void glay__box_set_ran_in(GLAY_Box * box) {
  box->ran_in = true;
}

bool glay__box_ran_in(const GLAY_Box * box) {
  return box->ran_in;
}

bool glay__box_contained(const GLAY_Box * box) {
  return box->contained;
}

bool glay__box_wants_no_item(const GLAY_Box * box) {
  return box->wants_no_item;
}

void glay__box_set_exported(GLAY_Box * box) {
  box->exported = true;
}

bool glay__box_exported(const GLAY_Box * box) {
  return box->exported;
}

void glay__box_set_item(GLAY_Box * box, const GLAY_BoxItem * item) {
  box->item = *item;
}

const GLAY_BoxItem * glay__box_item(const GLAY_Box * box) {
  return &box->item;
}

bool glay__box_quiet(const GLAY_Box * box) {
  return box->quiet;
}

bool glay__box_untouched(const GLAY_Box * box) {
  return box->untouched;
}

bool glay__box_apart(const GLAY_Box * box) {
  return box->apart;
}

void glay__box_set_point(GLAY_Box * box, bool end, uint64_t at) {
  box->points[end] = at;
}

uint64_t glay__box_point(const GLAY_Box * box, bool end) {
  return box->points[end];
}

GLAY_LayoutResult * glay__box_cached(const GLAY_Box * box) {
  return box->tree->caching ? box->cached : NULL;
}

GLAY_LayoutResult * glay__box_cached_admitting(const GLAY_Box * box, const GLAY_ConstraintSpace * space) {
  GLAY_Box * b = (GLAY_Box *)(uintptr_t)box; /* the cache is the tree's, not the mode's view of the box */
  if (!b->tree->caching || !b->cached) {
    return NULL;
  }
  if (glay_layout_result_admits(b->cached, space)) {
    return b->cached;
  }
  for (size_t i = 0; i < b->older_count; i++) {
    GLAY_LayoutResult * hit = b->older[i];
    if (glay_layout_result_admits(hit, space)) {
      /* It becomes the box's last result, which the last one then follows. */
      memmove(b->older + 1, b->older, i * sizeof *b->older);
      b->older[0] = b->cached;
      b->cached = hit;
      return hit;
    }
  }
  return NULL;
}

/* Keep the result `box` had behind its new one. Where the list cannot grow the oldest goes (or, with none yet, the result
   itself): the box is then laid out again when that space is asked, as it would be with no list at all. */
static void cache_demote(GLAY_Box * b) {
  const GLAY_Allocator * a = b->tree->allocator;
  if (b->older_count == b->older_cap && b->older_cap < GLAY_LAYOUT_OLDER) {
    size_t cap = b->older_cap ? (size_t)b->older_cap * 2 : 1;
    cap = cap > GLAY_LAYOUT_OLDER ? GLAY_LAYOUT_OLDER : cap;
    GLAY_LayoutResult ** grown = (GLAY_LayoutResult **)a->malloc_fn(a->ctx, cap * sizeof *grown);
    if (grown) {
      if (b->older_count) {
        memcpy(grown, b->older, b->older_count * sizeof *grown);
      }
      a->free_fn(a->ctx, b->older);
      b->older = grown;
      b->older_cap = (uint16_t)cap;
    }
  }
  if (!b->older_cap) {
    glay_layout_result_unref(b->cached);
    return;
  }
  if (b->older_count == b->older_cap) {
    glay_layout_result_unref(b->older[--b->older_count]);
  }
  memmove(b->older + 1, b->older, b->older_count * sizeof *b->older);
  b->older[0] = b->cached;
  b->older_count++;
}

void glay__box_cache_store(const GLAY_Box * box, GLAY_LayoutResult * result) {
  GLAY_Box * b = (GLAY_Box *)(uintptr_t)box; /* the cache is the tree's, not the mode's view of the box */
  if (!b->tree->caching) {
    return;
  }
  glay__layout_result_share_key(result, box);
  glay_layout_result_ref(result);
  if (b->cached) {
    cache_demote(b);
  }
  b->cached = result;
}

GLAY_LayoutResult * glay__box_resumed(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_BreakToken * token) {
  Resumed * list = box->tree->caching ? box->resumed : NULL;
  for (size_t i = 0; list && i < GLAY_RESUMED_SLOTS && list[i].result; i++) {
    /* (The token is held, so no other can be where it is.) */
    if (list[i].token == token && glay__space_same(glay_layout_result_key(list[i].result), space)) {
      const Resumed hit = list[i];
      memmove(list + 1, list, i * sizeof *list);
      list[0] = hit;
      return hit.result;
    }
  }
  return NULL;
}

uint64_t glay__box_resumes(const GLAY_Box * box) {
  return box->tree->counts.resumes;
}

void glay__box_resumed_store(const GLAY_Box * box, GLAY_LayoutResult * result, const GLAY_BreakToken * token) {
  GLAY_Box * b = (GLAY_Box *)(uintptr_t)box; /* the cache is the tree's, not the mode's view of the box */
  GLAY_BreakToken * from; /* (only its count of references changes; memcpy, so that strict aliasing has nothing to suspect) */
  const GLAY_Allocator * a = b->tree->allocator;
  if (!b->tree->caching || (!b->resumed && !(b->resumed = (Resumed *)a->calloc_fn(a->ctx, GLAY_RESUMED_SLOTS, sizeof *b->resumed)))) {
    return; /* (with no room for the list the box is laid out again when that is asked) */
  }
  memcpy(&from, &token, sizeof from);
  glay__layout_result_share_key(result, box);
  glay_layout_result_unref(b->resumed[GLAY_RESUMED_SLOTS - 1].result);
  glay_break_token_unref(b->resumed[GLAY_RESUMED_SLOTS - 1].token);
  memmove(b->resumed + 1, b->resumed, (GLAY_RESUMED_SLOTS - 1) * sizeof *b->resumed);
  b->resumed[0].result = glay_layout_result_ref(result);
  b->resumed[0].token = glay_break_token_ref(from);
}

GLAY_MeasureResult * glay__box_measure_cached(const GLAY_Box * box, const GLAY_ConstraintSpace * space) {
  if (!box->tree->caching) {
    return NULL;
  }
  for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
    if (box->measured[k] && glay_measure_result_admits(box->measured[k], space)) {
      return box->measured[k];
    }
  }
  return NULL;
}

void glay__box_measure_store(const GLAY_Box * box, GLAY_MeasureResult * result) {
  GLAY_Box * b = (GLAY_Box *)(uintptr_t)box;
  if (!b->tree->caching) {
    return;
  }
  /* The oldest goes: a box is typically measured for one space while its containing block's size is found and laid out
     for another, and a second slot keeps a measure for an orthogonal child's own flow beside its parent's. */
  glay__measure_result_share_key(result, box);
  glay_measure_result_ref(result);
  glay_measure_result_unref(b->measured[GLAY_MEASURE_SLOTS - 1]);
  for (size_t k = GLAY_MEASURE_SLOTS - 1; k > 0; k--) {
    b->measured[k] = b->measured[k - 1];
  }
  b->measured[0] = result;
}

uint64_t glay__box_serial(const GLAY_Box * box) {
  return box->serial;
}

void glay__box_tree_set_outdated(GLAY_BoxTree * tree, bool outdated) {
  tree->outdated = outdated;
}

bool glay__box_outdated(const GLAY_Box * box) {
  return box->tree->outdated;
}

uint64_t glay__box_own(const GLAY_Box * box) {
  return box->own;
}

void glay__box_renew_up(GLAY_Box * box) {
  for (GLAY_Box * b = box; b; b = b->parent) {
    b->serial = new_serial();
  }
  if (box) {
    box->own = box->serial;
  }
}

void glay__box_cache_drop_up(GLAY_Box * box) {
  for (GLAY_Box * b = box; b; b = b->parent) {
    cache_clear_layouts(b->tree, b);
    for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
      glay_measure_result_unref(b->measured[k]);
      b->measured[k] = NULL;
    }
  }
}

static void cache_drop(GLAY_Box * b) {
  cache_clear_layouts(b->tree, b);
  for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
    glay_measure_result_unref(b->measured[k]);
    b->measured[k] = NULL;
  }
}

void glay__box_cache_drop_down(GLAY_Box * top) {
  for (GLAY_Box * b = top->first_child; b;) {
    cache_drop(b);
    GLAY_Box * next = b->first_child;
    while (!next && b != top) {
      next = b->next_sibling;
      b = b->parent;
    }
    b = next;
  }
}

void glay__box_tree_drop_measures(GLAY_BoxTree * tree) {
  GLAY_Box * top = tree ? (GLAY_Box *)(uintptr_t)glay_box_tree_root(tree) : NULL;
  for (GLAY_Box * b = top; b; b = next_in(top, b)) {
    for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
      glay_measure_result_unref(b->measured[k]);
      b->measured[k] = NULL;
    }
  }
}

void glay__box_tree_drop_layouts(GLAY_BoxTree * tree) {
  GLAY_Box * top = tree ? (GLAY_Box *)(uintptr_t)glay_box_tree_root(tree) : NULL;
  for (GLAY_Box * b = top; b; b = next_in(top, b)) {
    cache_clear_layouts(b->tree, b);
  }
}

GLAY_Result glay__box_set_text(GLAY_Box * box, const char * utf8, size_t length, GLAY_Error * error) {
  const GLAY_Allocator * a = box->tree->allocator;
  char * copy = (char *)a->malloc_fn(a->ctx, length + 1);
  if (!copy) {
    fail(error, GLAY_ERR_OOM, "Out of memory keeping a box's generated text", NULL);
    return GLAY_ERR_OOM;
  }
  if (length) {
    memcpy(copy, utf8, length);
  }
  copy[length] = '\0';
  a->free_fn(a->ctx, box->text);
  box->text = copy;
  box->text_length = length;
  return GLAY_OK;
}

void glay__box_set_text_source(GLAY_Box * box, const void * node, size_t offset) {
  box->text_node = node;
  box->text_offset = node ? offset : 0;
}

bool glay_box_text_source(const GLAY_Box * box, const void ** node, size_t * offset) {
  if (node) {
    *node = NULL;
  }
  if (offset) {
    *offset = 0;
  }
  if (!box || !box->text_node) {
    return false;
  }
  if (node) {
    *node = box->text_node;
  }
  if (offset) {
    *offset = box->text_offset;
  }
  return true;
}

GLAY_Result glay__box_set_replaced(GLAY_Box * box, const GLAY_BoxReplaced * replaced, GLAY_Error * error) {
  const GLAY_Allocator * a = box->tree->allocator;
  GLAY_BoxReplaced * copy = box->replaced;
  if (!copy && !(copy = (GLAY_BoxReplaced *)a->malloc_fn(a->ctx, sizeof *copy))) {
    fail(error, GLAY_ERR_OOM, "Out of memory keeping a replaced box's content", NULL);
    return GLAY_ERR_OOM;
  }
  *copy = *replaced;
  box->replaced = copy;
  return GLAY_OK;
}

const void * glay_box_content_style(const GLAY_Box * box) {
  if (!box) {
    return NULL;
  }
  return box->replaced && box->replaced->content_style ? box->replaced->content_style : glay_box_style(box);
}

size_t glay_box_content_image(const GLAY_Box * box) {
  return box && box->replaced ? box->replaced->content_image : 0;
}

const GLAY_BoxReplaced * glay__box_replaced(const GLAY_Box * box) {
  return box ? box->replaced : NULL;
}

GLAY_Result glay__box_set_math(GLAY_Box * box, const GLAY_BoxMath * math, GLAY_Error * error) {
  const GLAY_Allocator * a = box->tree->allocator;
  if (!box->math && !(box->math = (GLAY_BoxMath *)a->malloc_fn(a->ctx, sizeof *box->math))) {
    fail(error, GLAY_ERR_OOM, "Out of memory keeping what a box is in a formula", NULL);
    return GLAY_ERR_OOM;
  }
  *box->math = *math;
  return GLAY_OK;
}

GLAY_BoxFrameset * glay__box_make_frameset(GLAY_Box * box, size_t columns, size_t rows, GLAY_Error * error) {
  const GLAY_Allocator * a = box->tree->allocator;
  GLAY_BoxFrameset * f = NULL;
  if (columns <= (SIZE_MAX - sizeof *f) / sizeof f->track[0] && rows <= (SIZE_MAX - sizeof *f) / sizeof f->track[0] - columns) {
    f = (GLAY_BoxFrameset *)a->calloc_fn(a->ctx, 1, sizeof *f + (columns + rows) * sizeof f->track[0]);
  }
  if (!f) {
    fail(error, GLAY_ERR_OOM, "Out of memory keeping the columns and rows of a frameset", NULL);
    return NULL;
  }
  f->columns = columns;
  f->rows = rows;
  a->free_fn(a->ctx, box->frameset);
  box->frameset = f;
  return f;
}

const GLAY_BoxFrameset * glay__box_frameset(const GLAY_Box * box) {
  return box ? box->frameset : NULL;
}

GLAY_BoxMath * glay__box_math(const GLAY_Box * box) {
  return box->math;
}

bool glay_box_math_text(const GLAY_Box * box) {
  return box && box->in_formula && glay_box_text(box, NULL);
}

void glay__box_set_leader(GLAY_Box * box) {
  box->leader = true;
}

bool glay__box_leader(const GLAY_Box * box) {
  return box->leader;
}

void glay__box_set_break_clear(GLAY_Box * box, unsigned sides) {
  box->break_clear = (uint8_t)sides;
}

unsigned glay__box_break_clear(const GLAY_Box * box) {
  return box->break_clear;
}

void glay__box_note_excludes(const GLAY_Box * box, bool excludes) {
  ((GLAY_Box *)(uintptr_t)box)->excludes = excludes; /* (the tree's, as its cache is) */
}

bool glay__box_excludes(const GLAY_Box * box) {
  return box->excludes;
}

void glay__box_set_html(GLAY_Box * box, const GLAY_BoxHtml * html) {
  box->html = *html;
}

const GLAY_BoxHtml * glay__box_html(const GLAY_Box * box) {
  return &box->html;
}

void glay__box_set_skip(GLAY_Box * box, const GLAY_BoxSkip * skip) {
  box->skip = *skip;
}

const GLAY_BoxSkip * glay__box_skip(const GLAY_Box * box) {
  return &box->skip;
}

void glay__box_set_out_of_flow(GLAY_Box * box, GLAY_OutOfFlowBox kind) {
  box->out_of_flow = (uint8_t)kind;
}

GLAY_OutOfFlowBox glay__box_out_of_flow(const GLAY_Box * box) {
  return (GLAY_OutOfFlowBox)box->out_of_flow;
}

void glay__box_set_line_style(GLAY_Box * box, const void * style) {
  box->line_style = style;
}

const void * glay__box_line_style(const GLAY_Box * box) {
  return box->line_style;
}

const void * glay_box_first_line_style(const GLAY_Box * box) {
  return box ? box->line_style : NULL;
}

void glay__box_set_line_twin(GLAY_Box * box, GLAY_Box * twin) {
  box->line_twin = twin;
}

GLAY_Box * glay__box_line_twin(const GLAY_Box * box) {
  return box ? box->line_twin : NULL;
}

void glay__box_set_top(GLAY_Box * box, uint32_t rank) {
  box->top = rank;
}

uint32_t glay__box_top(const GLAY_Box * box) {
  return box->top;
}

void glay__box_set_atomic_letter(GLAY_Box * box) {
  box->atomic_letter = true;
}

bool glay__box_atomic_letter(const GLAY_Box * box) {
  return box && box->atomic_letter;
}

GLAY_Result glay__box_set_anchored(const GLAY_Box * laid, const void * data, size_t size, GLAY_Error * error) {
  GLAY_Box * box = (GLAY_Box *)(uintptr_t)laid;
  const GLAY_Allocator * a = box->tree->allocator;
  void * copy;
  if (size == box->anchored_size && (!size || !memcmp(box->anchored, data, size))) {
    return GLAY_OK;
  }
  copy = size ? a->malloc_fn(a->ctx, size) : NULL;
  if (size && !copy) {
    fail(error, GLAY_ERR_OOM, "Out of memory keeping a box's anchored values", NULL);
    return GLAY_ERR_OOM;
  }
  if (size) {
    memcpy(copy, data, size);
  }
  a->free_fn(a->ctx, box->anchored);
  box->anchored = copy;
  box->anchored_size = size;
  /* What the box answered was for other sizes. */
  cache_clear_layouts(box->tree, box);
  for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
    glay_measure_result_unref(box->measured[k]);
    box->measured[k] = NULL;
  }
  return GLAY_OK;
}

const void * glay__box_anchored(const GLAY_Box * box) {
  return box->anchored;
}

static size_t uses_bytes(const GLAY_AnchorUses * u) {
  return offsetof(GLAY_AnchorUses, use) + u->count * sizeof u->use[0];
}

GLAY_Result glay__box_set_anchor_uses(const GLAY_Box * laid, const GLAY_AnchorUses * uses, GLAY_Error * error) {
  GLAY_Box * box = (GLAY_Box *)(uintptr_t)laid;
  const GLAY_Allocator * a = box->tree->allocator;
  GLAY_AnchorUses * copy = NULL;
  if (uses) {
    copy = (GLAY_AnchorUses *)a->malloc_fn(a->ctx, uses_bytes(uses));
    if (!copy) {
      fail(error, GLAY_ERR_OOM, "Out of memory keeping a box's anchors", NULL);
      return GLAY_ERR_OOM;
    }
    memcpy(copy, uses, uses_bytes(uses));
  }
  box->tree->anchor_users += (size_t)(copy != NULL);
  box->tree->anchor_users -= (size_t)(box->uses != NULL);
  a->free_fn(a->ctx, box->uses);
  box->uses = copy;
  return GLAY_OK;
}

const GLAY_AnchorUses * glay__box_anchor_uses(const GLAY_Box * box) {
  return box->uses;
}

size_t glay__box_tree_anchor_users(const GLAY_BoxTree * tree) {
  return tree->anchor_users;
}

GLAY_Result glay__box_set_anchor_memory(const GLAY_Box * laid, const GLAY_AnchorMemory * memory, size_t count,
    bool drop, GLAY_Error * error) {
  GLAY_Box * box = (GLAY_Box *)(uintptr_t)laid;
  const GLAY_Allocator * a = box->tree->allocator;
  GLAY_AnchorMemory * copy = NULL;
  if (count) {
    copy = (GLAY_AnchorMemory *)a->malloc_fn(a->ctx, count * sizeof *copy);
    if (!copy) {
      fail(error, GLAY_ERR_OOM, "Out of memory keeping remembered scroll offsets", NULL);
      return GLAY_ERR_OOM;
    }
    memcpy(copy, memory, count * sizeof *copy);
  }
  a->free_fn(a->ctx, box->memory);
  box->memory = copy;
  box->memory_count = count;
  /* Where the box was placed by other offsets, so was all that holds it. */
  if (drop) {
    glay__box_cache_drop_up(box);
  }
  return GLAY_OK;
}

const GLAY_AnchorMemory * glay__box_anchor_memory(const GLAY_Box * box, size_t * count) {
  *count = box->memory_count;
  return box->memory;
}

bool glay_box_anchor_scroll(const GLAY_Box * box, GLAY_AnchorScroll * out) {
  const GLAY_AnchorUses * u = box ? box->uses : NULL;
  if (!u || !u->standard || (!u->compensates_x && !u->compensates_y) || !out) {
    return false;
  }
  memset(out, 0, sizeof *out);
  out->anchor = u->standard;
  out->x = u->compensates_x;
  out->y = u->compensates_y;
  out->remembered_x = u->x;
  out->remembered_y = u->y;
  return true;
}

void glay__box_set_style(GLAY_Box * box, const void * style, uint64_t style_version) {
  /* The values resolved from the old style's functions go with it, and its anchors. */
  box->tree->anchor_users -= (size_t)(box->uses != NULL);
  box->tree->allocator->free_fn(box->tree->allocator->ctx, box->uses);
  box->uses = NULL;
  box->tree->allocator->free_fn(box->tree->allocator->ctx, box->memory);
  box->memory = NULL;
  box->memory_count = 0;
  box->tree->allocator->free_fn(box->tree->allocator->ctx, box->anchored);
  box->anchored = NULL;
  box->anchored_size = 0;
  if (box->option_style) {
    box->option_release(box->option_style);
    box->option_style = NULL;
  }
  box->tree->mutations++;
  box->style = style;
  box->style_version = style_version;
  box->position.hidden = box->position.clipped = false;
}

void glay__box_set_option_style(const GLAY_Box * of, void * style, GLAY_StyleReleaseFn release) {
  GLAY_Box * box = (GLAY_Box *)(uintptr_t)of;
  if (!style && !box->option_style) {
    return;
  }
  if (box->option_style) {
    box->option_release(box->option_style);
  }
  box->option_style = style;
  box->option_release = release;
  cache_clear_layouts(box->tree, box);
  for (size_t k = 0; k < GLAY_MEASURE_SLOTS; k++) {
    glay_measure_result_unref(box->measured[k]);
    box->measured[k] = NULL;
  }
}

GLAY_PositionState * glay__box_position_state(const GLAY_Box * box) {
  return &((GLAY_Box *)(uintptr_t)box)->position;
}

void glay__box_shift_option(const GLAY_Box * box, GLAY_Unit x, GLAY_Unit y) {
  GLAY_Box * b = (GLAY_Box *)(uintptr_t)box;
  b->position.shift_x = x;
  b->position.shift_y = y;
  glay__box_cache_drop_up(b);
}

void glay__box_set_positioned_by_option(const GLAY_Box * of, bool tracked) {
  GLAY_Box * box = (GLAY_Box *)(uintptr_t)of;
  if (box->position_tracked != tracked) {
    box->position_tracked = tracked;
    box->tree->option_users += tracked ? (size_t)1 : (size_t)-1;
  }
}

bool glay_box_force_hidden(const GLAY_Box * box) {
  for (; box; box = box->parent) {
    if (box->position.hidden || box->position.clipped) {
      return true;
    }
  }
  return false;
}

size_t glay__box_tree_max_options(const GLAY_BoxTree * tree) {
  return (size_t)tree->max_position_options;
}

uint64_t glay__box_tree_max_layouts(const GLAY_BoxTree * tree) {
  return tree->max_position_layouts;
}

size_t glay__box_tree_option_users(const GLAY_BoxTree * tree) {
  return tree->option_users;
}

void glay__box_set_split_in(GLAY_Box * box, const GLAY_Box * inline_box) {
  box->split_in = inline_box;
}

const GLAY_Box * glay_box_split_inline(const GLAY_Box * box) {
  return box ? box->split_in : NULL;
}

const GLAY_Box * glay__box_split_in(const GLAY_Box * box) {
  return box->split_in;
}

void glay__box_set_textarea(GLAY_Box * box, bool textarea) {
  box->textarea = textarea;
}

bool glay__box_textarea(const GLAY_Box * box) {
  return box->textarea;
}

void glay__box_set_compressible(GLAY_Box * box, bool compressible, bool slider) {
  box->compressible = compressible;
  box->slider = slider;
}

bool glay__box_compressible(const GLAY_Box * box) {
  return box->compressible;
}

bool glay__box_slider(const GLAY_Box * box) {
  return box->slider;
}

void glay__box_set_fieldset(GLAY_Box * box, bool fieldset, bool legend) {
  box->fieldset = fieldset;
  box->legend = legend;
}

bool glay__box_fieldset(const GLAY_Box * box) {
  return box->fieldset;
}

bool glay__box_legend(const GLAY_Box * box) {
  return box->legend;
}

void glay__box_set_table(GLAY_Box * box, GLAY_BoxTable table) {
  box->table = table;
}

const GLAY_BoxTable * glay__box_table(const GLAY_Box * box) {
  return &box->table;
}

GLAY_BoxCounts * glay__box_tree_counts(const GLAY_BoxTree * tree) {
  return &((GLAY_BoxTree *)(uintptr_t)tree)->counts;
}

GLAY_BoxTree * glay__box_tree(const GLAY_Box * box) {
  return box->tree;
}

void glay__box_mark_region(GLAY_Box * box) {
  glay__box_mark_fragment_box(box);
  box->css_region = true;
}

void glay__box_mark_fragment_box(GLAY_Box * box) {
  box->region = true;
  for (GLAY_Box * b = box; b && !b->holds_region; b = b->parent) {
    b->holds_region = true;
  }
}

void glay__box_set_around(GLAY_Box * box, GLAY_Box * parent) {
  box->parent = parent;
  box->flow_root = true;
}

bool glay__box_flow_root(const GLAY_Box * box) {
  return box->flow_root;
}

void glay__box_mark_roots(GLAY_Box * box) {
  box->roots = box->principal = true;
}

bool glay__box_roots(const GLAY_Box * box) {
  return box->roots;
}

const GLAY_Box * glay__box_root_element(const GLAY_Box * icb) {
  const GLAY_Box * root = glay_box_first_child(icb);
  return root && root->roots && glay_box_first_child(root) ? glay_box_first_child(root) : root;
}

void glay__box_mark_principal(GLAY_Box * box) {
  box->principal = true;
}

bool glay__box_principal(const GLAY_Box * box) {
  return box->principal || (box->parent && box->parent->roots);
}

bool glay__box_region(const GLAY_Box * box) {
  return box->region;
}

bool glay__box_css_region(const GLAY_Box * box) {
  return box->css_region;
}

bool glay__box_holds_region(const GLAY_Box * box) {
  return box->holds_region;
}

void glay__box_mark_block_dependent(GLAY_Box * box) {
  /* Up the chain to the first box that is marked: every box is marked once, so marking a whole tree is linear. A mark is
     never taken back (a restyle that removes the percentage leaves it), which is the safe side. */
  for (GLAY_Box * b = box; b && !b->block_dependent; b = b->parent) {
    b->block_dependent = true;
  }
}

bool glay__box_block_dependent(const GLAY_Box * box) {
  return box->block_dependent;
}
