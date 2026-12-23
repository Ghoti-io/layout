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
 * A formula on several lines, where the caller asks for it (::GLAY_MATH_EXTENSION_LINEBREAK).
 *
 * The formula is laid out on one line first, as MathML Core has it, and then taken apart. Its `math` element, or the anonymous row of an
 * `mtd`, is the root. The rows in it that are nothing but rows are looked into; every other box is a leaf, which stays whole. What is
 * here finds the leaves, reads what the text says of the breaks between them (src/math/lines.c takes the breaks), and moves the leaves'
 * fragments to their lines. A row on more than one line gets a fragment made again, around its leaves, so that every box still has one.
 *
 * The root's measure is of the leaves themselves: the widest that cannot be broken is its min-content size.
 *
 * In a fragmentainer the lines that fit are placed, and the token says at which break the next one starts. Each fragment lays the formula out
 * on one line again and breaks all of it, so where the room is as wide the lines, and what they are set flush with, are the same in each.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "../math/lines_internal.h"
#include "block_internal.h"
#include "break_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "paragraph_internal.h"
#include "table_internal.h"

#include <ghoti.io/markup/tree/tree_document.h>

#include <stdlib.h>

#define NONE SIZE_MAX
#define TIMES 0x2062 /* "invisible times" */

/* What `mstyle` and `math` hand down to the breaks in them. */
typedef enum Attribute {
  INDENT_ALIGN = 0,
  INDENT_SHIFT,
  INDENT_TARGET,
  INDENT_ALIGN_FIRST,
  INDENT_SHIFT_FIRST,
  INDENT_ALIGN_LAST,
  INDENT_SHIFT_LAST,
  INFIX_STYLE,
  LEADING,
  MULTCHAR,
  ATTRIBUTES
} Attribute;

static const char * const names[ATTRIBUTES] = {"indentalign", "indentshift", "indenttarget", "indentalignfirst", "indentshiftfirst",
    "indentalignlast", "indentshiftlast", "infixlinebreakstyle", "lineleading", "linebreakmultchar"};

/* The nearest box with a valid value of each; NULL for none. */
typedef struct Inherited {
  const GLAY_Box * by[ATTRIBUTES];
} Inherited;

/* A row that is looked into, or a leaf, in the order of the tree. */
typedef struct Node {
  const GLAY_Box * box;
  size_t parent;     /* the row it is in; NONE for the root */
  size_t end;        /* the node after what is in it */
  size_t leaf;       /* the first of the leaves in it, or itself */
  size_t leaf_end;
  size_t inherits;   /* of a row: its place among the inherited */
  bool row;
  bool whole;        /* a row that is not looked into after all */
  bool remade;       /* a row whose fragment is made again */
  size_t shown;      /* of a leaf that shows something else at a break: its place among those, from 1 */
  /* In the layout. */
  const GLAY_Fragment * fragment;
  GLAY_LogicalRect rect;       /* its border box on the one line, from the start of the content */
  GLAY_Unit margin[4];         /* a leaf's: inline-start, inline-end, block-start, block-end */
  const GLAY_UsedEdges * used; /* what the fragment it was in has of its margins */
  GLAY_LogicalRect placed;     /* a remade row's border box */
  GLAY_Fragment * made;
} Node;

/* What a line that starts before a leaf is indented by, and what makes the break. */
typedef struct Owner {
  const GLAY_Box * box; /* the `mo` or `mspace`; NULL for the start of the formula */
  size_t leaf;          /* the leaf it is, or is the core of */
} Owner;

typedef struct Target {
  const char * id;
  size_t length;
  size_t leaf;
} Target;

/* What the token of a formula holds that goes on. The lines are chosen from the break before the leaf `set_leaf`, in a room of `set_size`; in one
   of another size those that are left are chosen anew. */
typedef struct LinesGoOn {
  BlockBreakData box;
  uint32_t leaf;      /* the break the next line starts at; 0: the start of the formula */
  uint32_t lines;     /* how many there are before it, over every fragment */
  uint32_t set_leaf, set_lines;
  int32_t set_size;
} LinesGoOn;

struct GLAY_MathLines {
  Node * nodes;
  size_t count, capacity;
  size_t * leaf_node;
  GLAY_MathLeaf * leaves;
  Owner * owners;
  size_t leaf_count;
  Inherited * inherited; /* the root's first */
  Target * targets;      /* sorted; NULL until one is asked for */
  size_t target_count;
  GLAY_MathLine * lines;
  size_t line_count;
  size_t low, high;      /* those of the lines that are in this fragment */
  GLAY_Unit top;         /* the line-over edge of the first of them */
  LinesGoOn set, on;     /* what the lines were chosen from, and where they go on */
  size_t * line_of;      /* the first line each leaf is on; NONE before all of these */
  GLAY_Unit content;     /* from the start of the content to that of the group */
  GLAY_Unit baseline;    /* of the one line, from the block-start edge of the content */
  /* What leaves show at a break, as the root's own atoms are (BlockLocal); and those while these are laid out in their place. */
  GLAY_InlineAtom * atoms;
  GLAY_LayoutResult ** held;
  GLAY_MathKid * kids;
  size_t atom_count;
};

static GLAY_Result out_of_memory(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a formula into lines", NULL);
}

void glay__math_lines_free(const GLAY_Allocator * a, struct GLAY_MathLines * ls) {
  if (ls) {
    for (size_t i = 0; i < ls->count; i++) {
      glay_fragment_unref(ls->nodes[i].made);
    }
    for (size_t i = 0; ls->held && i < ls->atom_count; i++) {
      glay_layout_result_unref(ls->held[i]);
    }
    a->free_fn(a->ctx, ls->atoms);
    a->free_fn(a->ctx, ls->held);
    a->free_fn(a->ctx, ls->kids);
    a->free_fn(a->ctx, ls->nodes);
    a->free_fn(a->ctx, ls->leaf_node);
    a->free_fn(a->ctx, ls->leaves);
    a->free_fn(a->ctx, ls->owners);
    a->free_fn(a->ctx, ls->inherited);
    a->free_fn(a->ctx, ls->targets);
    a->free_fn(a->ctx, ls->lines);
    a->free_fn(a->ctx, ls->line_of);
    a->free_fn(a->ctx, ls);
  }
}

bool glay__math_breaks(const GLAY_InlineEnv * inl, const GLAY_Box * box) {
  const GLAY_BoxMath * math = glay__box_math(box);
  return inl && (inl->math_extensions & GLAY_MATH_EXTENSION_LINEBREAK) && math && math->element == GLAY_MATH_ELEMENT_ROW &&
         (math->formula || glay__math_cell_row(box));
}

/* ---- attributes ---- */

static GLAY_Result attribute(const GLAY_InlineEnv * inl, const GLAY_Box * box, const char * name, const char ** value, size_t * length,
    GLAY_Error * error) {
  const GLAY_StyledTree * tree = inl->tree;
  *value = NULL;
  *length = 0;
  return glay_box_anonymous(box) || !glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_ATTRIBUTE)
      ? GLAY_OK
      : tree->math_attribute(tree->user, glay_box_node(box), name, value, length, error);
}

/* "Comparisons are ASCII case-insensitive". `word` is in lower case. */
static bool is_word(const char * value, size_t length, const char * word) {
  if (!value || strlen(word) != length) {
    return false;
  }
  for (size_t i = 0; i < length; i++) {
    const char c = value[i];
    if ((c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c) != word[i]) {
      return false;
    }
  }
  return true;
}

/* The place of the value in `words`, which NULL ends; -1 for none. */
static int word_of(const char * value, size_t length, const char * const * words) {
  for (int i = 0; words[i]; i++) {
    if (is_word(value, length, words[i])) {
      return i;
    }
  }
  return -1;
}

static const char * const aligns[] = {"auto", "left", "center", "right", "id", "indentalign", NULL};
enum { ALIGN_AUTO = 0, ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT, ALIGN_ID, ALIGN_GENERAL };
enum { STYLE_BEFORE = 0, STYLE_AFTER, STYLE_DUPLICATE, STYLE_INFIX };
static const char * const styles[] = {"before", "after", "duplicate", "infixlinebreakstyle", NULL};

static GLAY_Result length_of(const GLAY_InlineEnv * inl, const GLAY_Box * box, const char * name, GLAY_Unit basis, bool * given, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  const GLAY_StyledTree * tree = inl->tree;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Unit value = glay_unit_zero();
  GLAY_Result r;
  *given = false;
  if (!glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_LENGTH)) {
    return GLAY_OK;
  }
  r = tree->math_length(tree->user, glay_box_node(box), name, glay__block_style_of(box), &basis, &kind, &value, clamped, error);
  if (r == GLAY_OK && kind == GLAY_LENGTH_RESOLVED) {
    *given = true;
    *out = value;
  }
  return r;
}

/* Whether the box has a valid value of `a`. */
static GLAY_Result has_valid(const GLAY_InlineEnv * inl, const GLAY_Box * box, Attribute a, bool * out, GLAY_Error * error) {
  const char * value;
  size_t length;
  GLAY_Unit u;
  bool clamped = false; /* (it is resolved again where it is used) */
  int word;
  GLAY_Result r = attribute(inl, box, names[a], &value, &length, error);
  *out = false;
  if (r != GLAY_OK || !value) {
    return r;
  }
  switch (a) {
  case INDENT_ALIGN:
  case INDENT_ALIGN_FIRST:
  case INDENT_ALIGN_LAST:
    word = word_of(value, length, aligns);
    *out = word >= 0 && (word != ALIGN_GENERAL || a != INDENT_ALIGN);
    return GLAY_OK;
  case INFIX_STYLE:
    word = word_of(value, length, styles);
    *out = word >= 0 && word != STYLE_INFIX;
    return GLAY_OK;
  case INDENT_TARGET: *out = true; return GLAY_OK;
  case MULTCHAR: *out = length != 0; return GLAY_OK;
  case INDENT_SHIFT_FIRST:
  case INDENT_SHIFT_LAST:
    if (is_word(value, length, "indentshift")) {
      *out = true;
      return GLAY_OK;
    }
    break;
  case INDENT_SHIFT:
  case LEADING:
  case ATTRIBUTES: break;
  }
  return length_of(inl, box, names[a], glay_unit_zero(), out, &u, &clamped, error);
}

/* Take from `box` what no box nearer to the break has. */
static GLAY_Result inherit(const GLAY_InlineEnv * inl, const GLAY_Box * box, Inherited * to, GLAY_Error * error) {
  for (int a = 0; a < ATTRIBUTES; a++) {
    bool has;
    if (!to->by[a]) {
      const GLAY_Result r = has_valid(inl, box, (Attribute)a, &has, error);
      if (r != GLAY_OK) {
        return r;
      }
      to->by[a] = has ? box : NULL;
    }
  }
  return GLAY_OK;
}

/* "inherited from mstyle or math elements": no other element's are read. */
static bool hands_down(const GLAY_InlineEnv * inl, const GLAY_Box * box) {
  const char * ns = NULL, * name;
  if (glay_box_anonymous(box) || !glay__box_math(box) || !glay_styled_tree_has(inl->tree, GLAY_STYLED_CB_ELEMENT_NAME)) {
    return false;
  }
  name = inl->tree->element_name(inl->tree->user, glay_box_node(box), &ns);
  return name && ns && !strcmp(ns, GMARK_TREE_NS_MATHML) && (!strcmp(name, "mstyle") || !strcmp(name, "math"));
}

/* ---- the leaves ---- */

/* Whether `box`, a child of the root or of a row in it, is a row and nothing more: its fragment can be made again around its children. */
static GLAY_Result plain_row(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow, bool * out, GLAY_Error * error) {
  const GLAY_BoxMath * math = glay__box_math(box);
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  GMARK_CSS_Flow own;
  GLAY_Margin m[4];
  GLAY_Edges padding, border;
  GLAY_Unit px;
  bool clamped = false;
  GLAY_Result r;
  *out = false;
  if (!math || math->element != GLAY_MATH_ELEMENT_ROW || math->formula || math->embellishment.core || !style) {
    return GLAY_OK;
  }
  if (glay_box_anonymous(box)) {
    *out = true; /* (the style is its parent's) */
    return GLAY_OK;
  }
  own = gmark_css_computed_flow(style);
  if (own.writing_mode != flow->writing_mode || own.direction != flow->direction || glay__set_to_other_than(style, props->position, "static") ||
      glay__set_to_other_than(style, props->width, "auto") || glay__set_to_other_than(style, props->height, "auto") ||
      glay__set_to_other_than(style, props->min_width, "auto") || glay__set_to_other_than(style, props->min_height, "auto") ||
      glay__set_to_other_than(style, props->max_width, "none") || glay__set_to_other_than(style, props->max_height, "none") ||
      glay__set_to_other_than(style, props->overflow_x, "visible") || glay__set_to_other_than(style, props->overflow_y, "visible") ||
      glay__set_to_other_than(style, props->contain, "none") || glay__set_to_other_than(style, props->content_visibility, "visible") ||
      glay__set_to_other_than(style, props->container_type, "normal")) {
    return GLAY_OK;
  }
  /* (A percentage is no 0 of any basis but 0.) */
  px = glay__math_px(100, &clamped);
  if ((r = glay__read_margins(props, style, flow, px, &m[0], &m[1], &m[2], &m[3], &clamped, error)) != GLAY_OK ||
      (r = glay__read_padding_border(props, style, flow, px, &padding, &border, &clamped, error)) != GLAY_OK) {
    return r;
  }
  for (int i = 0; i < 4; i++) {
    if (m[i].is_auto || glay_unit_to_raw(m[i].value)) {
      return GLAY_OK;
    }
  }
  *out = !(glay_unit_to_raw(padding.inline_start) || glay_unit_to_raw(padding.inline_end) || glay_unit_to_raw(padding.block_start) ||
           glay_unit_to_raw(padding.block_end) || glay_unit_to_raw(border.inline_start) || glay_unit_to_raw(border.inline_end) ||
           glay_unit_to_raw(border.block_start) || glay_unit_to_raw(border.block_end));
  return GLAY_OK;
}

static GLAY_Result node_add(const GLAY_Allocator * a, struct GLAY_MathLines * ls, const GLAY_Box * box, size_t parent, bool row, GLAY_Error * error) {
  Node * n;
  if (ls->count == ls->capacity) {
    const size_t capacity = ls->capacity ? ls->capacity * 2 : 16;
    Node * grown = capacity > SIZE_MAX / sizeof *grown ? NULL : (Node *)a->realloc_fn(a->ctx, ls->nodes, capacity * sizeof *grown);
    if (!grown) {
      return out_of_memory(error);
    }
    ls->nodes = grown;
    ls->capacity = capacity;
  }
  n = &ls->nodes[ls->count];
  memset(n, 0, sizeof *n);
  n->box = box;
  n->parent = parent;
  n->row = row;
  n->end = ++ls->count;
  return GLAY_OK;
}

/* A row that holds a box out of flow, or a child that is moved from its place, is not taken apart, and what it is in is not if the box
   is out of flow: where that goes is said with regard to the fragments around it. */
static void keep_whole(struct GLAY_MathLines * ls, size_t row, bool all) {
  for (; row != NONE && (!ls->nodes[row].whole || !all); row = all ? ls->nodes[row].parent : NONE) {
    ls->nodes[row].whole = true;
  }
}

/* Every box under the root, for the rows and the leaves. */
static GLAY_Result nodes_find(const GLAY_BlockModeData * data, BlockLocal * l, struct GLAY_MathLines * ls, GLAY_Error * error) {
  const GLAY_Box * k = glay_box_first_child(l->box), * in_leaf = NULL;
  size_t row = NONE; /* the row `k` is in */
  while (k) {
    const bool oof = glay__box_out_of_flow(k) != GLAY_IN_FLOW;
    const GLAY_Box * next;
    GLAY_Result r;
    if (oof) {
      keep_whole(ls, row, true);
    }
    else if (!in_leaf) {
      bool plain;
      if ((r = plain_row(data->props, k, &l->flow, &plain, error)) != GLAY_OK) {
        return r;
      }
      plain = plain && glay_box_first_child(k);
      if (!glay_box_anonymous(k) && glay__set_to_other_than(glay__block_style_of(k), data->props->position, "static")) {
        keep_whole(ls, row, false);
      }
      if ((r = node_add(l->allocator, ls, k, row, plain, error)) != GLAY_OK) {
        return r;
      }
      if (plain) {
        row = ls->count - 1;
      }
      else {
        in_leaf = k;
      }
    }
    /* (What is in a box out of flow says nothing more.) */
    next = oof ? NULL : glay_box_first_child(k);
    while (!next) {
      if (k == in_leaf) {
        in_leaf = NULL;
      }
      if ((next = glay_box_next_sibling(k))) {
        break;
      }
      k = glay_box_parent(k);
      if (k == l->box) {
        break;
      }
      if (!in_leaf) {
        ls->nodes[row].end = ls->count;
        row = ls->nodes[row].parent;
      }
    }
    k = next;
  }
  return GLAY_OK;
}

/* A row kept whole becomes a leaf, and what is in it goes. The leaves are numbered, and the rows' inherited attributes found. */
static GLAY_Result nodes_settle(const GLAY_BlockModeData * data, BlockLocal * l, struct GLAY_MathLines * ls, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  size_t kept = 0, rows = 1, row = NONE;
  GLAY_Result r;
  for (size_t i = 0; i < ls->count;) {
    Node n = ls->nodes[i];
    const size_t next = n.row && n.whole ? n.end : i + 1;
    n.row = n.row && !n.whole;
    /* `end` counts nodes until the rows are closed below: what follows it in the old numbers. */
    while (row != NONE && ls->nodes[row].end <= i) {
      ls->nodes[row].end = kept;
      ls->nodes[row].leaf_end = ls->leaf_count;
      row = ls->nodes[row].parent;
    }
    n.parent = row;
    n.leaf = ls->leaf_count;
    if (n.row) {
      n.inherits = rows++;
      row = kept;
    }
    else {
      n.end = kept + 1;
      n.leaf_end = ++ls->leaf_count;
    }
    ls->nodes[kept++] = n;
    i = next;
  }
  while (row != NONE) {
    ls->nodes[row].end = kept;
    ls->nodes[row].leaf_end = ls->leaf_count;
    row = ls->nodes[row].parent;
  }
  ls->count = kept;
  ls->inherited = (Inherited *)a->calloc_fn(a->ctx, rows, sizeof *ls->inherited);
  if (!ls->inherited) {
    return out_of_memory(error);
  }
  for (const GLAY_Box * b = l->box; b; b = glay_box_parent(b)) {
    if (hands_down(data->inl, b) && (r = inherit(data->inl, b, &ls->inherited[0], error)) != GLAY_OK) {
      return r;
    }
    if (glay__box_math(b) && glay__box_math(b)->formula) {
      break;
    }
  }
  for (size_t i = 0; i < ls->count; i++) {
    const Node * n = &ls->nodes[i];
    if (n->row) {
      Inherited own, * out = &ls->inherited[n->inherits];
      const Inherited * from = &ls->inherited[n->parent == NONE ? 0 : ls->nodes[n->parent].inherits];
      memset(&own, 0, sizeof own);
      if (hands_down(data->inl, n->box) && (r = inherit(data->inl, n->box, &own, error)) != GLAY_OK) {
        return r;
      }
      for (int at = 0; at < ATTRIBUTES; at++) {
        out->by[at] = own.by[at] ? own.by[at] : from->by[at];
      }
    }
  }
  if (ls->leaf_count) {
    ls->leaf_node = (size_t *)a->calloc_fn(a->ctx, ls->leaf_count, sizeof *ls->leaf_node);
    ls->leaves = (GLAY_MathLeaf *)a->calloc_fn(a->ctx, ls->leaf_count, sizeof *ls->leaves);
    ls->owners = (Owner *)a->calloc_fn(a->ctx, ls->leaf_count, sizeof *ls->owners);
    ls->lines = (GLAY_MathLine *)a->calloc_fn(a->ctx, ls->leaf_count, sizeof *ls->lines);
    if (!ls->leaf_node || !ls->leaves || !ls->owners || !ls->lines) {
      return out_of_memory(error);
    }
  }
  for (size_t i = 0; i < ls->count; i++) {
    if (!ls->nodes[i].row) {
      ls->leaf_node[ls->nodes[i].leaf] = i;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__math_lines_start(const GLAY_BlockModeData * data, BlockLocal * l, size_t * leaves, GLAY_Error * error) {
  GLAY_Result r;
  struct GLAY_MathLines * ls = (struct GLAY_MathLines *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *ls);
  if (!ls) {
    return out_of_memory(error);
  }
  l->math_lines = ls;
  if ((r = nodes_find(data, l, ls, error)) != GLAY_OK || (r = nodes_settle(data, l, ls, error)) != GLAY_OK) {
    return r;
  }
  *leaves = ls->leaf_count;
  return GLAY_OK;
}

const GLAY_Box * glay__math_lines_leaf(const struct GLAY_MathLines * ls, size_t leaf) {
  return ls->nodes[ls->leaf_node[leaf]].box;
}

/* ---- the breaks ---- */

/* The nearest valid value of `a` for what `owner`, or the start of the formula, says. */
static GLAY_Result provider(const GLAY_InlineEnv * inl, const struct GLAY_MathLines * ls, const Owner * owner, Attribute a, const GLAY_Box ** out,
    GLAY_Error * error) {
  const Node * leaf = &ls->nodes[ls->leaf_node[owner->leaf]];
  *out = NULL;
  for (const GLAY_Box * b = owner->box; b; b = b == leaf->box ? NULL : glay_box_parent(b)) {
    if (b == owner->box || hands_down(inl, b)) {
      bool has;
      const GLAY_Result r = has_valid(inl, b, a, &has, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (has) {
        *out = b;
        return GLAY_OK;
      }
    }
  }
  *out = ls->inherited[leaf->parent == NONE ? 0 : ls->nodes[leaf->parent].inherits].by[a];
  return GLAY_OK;
}

/* Offer a break before the leaf `at`. Of two at one place the better is taken, and the later of two as good. */
static void offer(struct GLAY_MathLines * ls, size_t at, GLAY_MathBreakKind kind, const Owner * owner, int style) {
  if (at && at < ls->leaf_count && kind != GLAY_MATH_BREAK_NONE && kind >= ls->leaves[at].before) {
    ls->leaves[at].before = kind;
    ls->leaves[at].repeats = style == STYLE_DUPLICATE;
    ls->leaves[at].follows = style == STYLE_AFTER;
    ls->owners[at] = *owner;
  }
}

/* What the operator `core` is broken as where it does not say: U+2061 and U+2064 would leave nothing to show that the lines are of
   one expression, or that a function is applied; U+2062 is "invisible times". */
static GLAY_MathBreakKind kind_of_character(uint32_t c) {
  return c == 0x2061 || c == 0x2064 ? GLAY_MATH_BREAK_NONE : c == TIMES ? GLAY_MATH_BREAK_BAD : GLAY_MATH_BREAK_PLAIN;
}

/* `linebreakstyle` of `core`: its own; the dictionary's, which has `after` for three; what is inherited for infix operators. */
static GLAY_Result style_of(const GLAY_InlineEnv * inl, const struct GLAY_MathLines * ls, const Owner * owner, uint32_t c, int * out,
    GLAY_Error * error) {
  const GLAY_Box * by;
  const char * value;
  size_t length;
  GLAY_Result r = attribute(inl, owner->box, "linebreakstyle", &value, &length, error);
  if (r != GLAY_OK) {
    return r;
  }
  *out = word_of(value, length, styles);
  if (*out < 0 && (c == ',' || c == ';' || c == 0x2063)) {
    *out = STYLE_AFTER;
  }
  if (*out >= 0 && *out != STYLE_INFIX) {
    return GLAY_OK;
  }
  *out = STYLE_BEFORE;
  if ((r = provider(inl, ls, owner, INFIX_STYLE, &by, error)) != GLAY_OK || !by ||
      (r = attribute(inl, by, names[INFIX_STYLE], &value, &length, error)) != GLAY_OK) {
    return r;
  }
  *out = word_of(value, length, styles);
  return GLAY_OK;
}

/* Whether `value` is the character that is not seen, which an operator has already. */
static bool is_times(const char * value, size_t length) {
  return length == 3 && !memcmp(value, "\xE2\x81\xA2", 3);
}

/* Whether the operator of `leaf` shows something else at a break, "to make an &InvisibleTimes; operator visible at a linebreak". */
static GLAY_Result shown_find(const GLAY_InlineEnv * inl, struct GLAY_MathLines * ls, const Owner * owner, size_t leaf, GLAY_Error * error) {
  const GLAY_Box * by;
  const char * value;
  size_t length;
  GLAY_Result r;
  if ((r = provider(inl, ls, owner, MULTCHAR, &by, error)) != GLAY_OK || !by ||
      (r = attribute(inl, by, names[MULTCHAR], &value, &length, error)) != GLAY_OK) {
    return r;
  }
  if (!is_times(value, length)) {
    ls->nodes[ls->leaf_node[leaf]].shown = ++ls->atom_count;
  }
  return GLAY_OK;
}

GLAY_Result glay__math_shown_set(const GLAY_BlockModeData * data, const GLAY_ConstraintSpace * space, const GLAY_Box * box, GLAY_Error * error) {
  GLAY_InlineEnv * inl = data->inl;
  if (space->math_stretch.kind != GLAY_MATH_STRETCH_SHOWN || glay__box_math(box)->element != GLAY_MATH_ELEMENT_OPERATOR) {
    return GLAY_OK;
  }
  for (const GLAY_Box * b = box; b; b = glay_box_parent(b)) {
    if (b == box || hands_down(inl, b)) {
      const char * value;
      size_t length;
      const GLAY_Result r = attribute(inl, b, names[MULTCHAR], &value, &length, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (length) {
        inl->math_shown = value;
        inl->math_shown_length = length;
        return GLAY_OK;
      }
    }
    if (glay__box_math(b) && glay__box_math(b)->formula) {
      break;
    }
  }
  return GLAY_OK;
}

/* What the text of the `mo` `box` is wider by where it shows what it does at a break. */
static GLAY_Result more_of(const GLAY_BlockModeData * data, BlockLocal * l, const GLAY_Box * box, GLAY_Unit * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  const GLAY_Unit none[2] = {glay_unit_zero(), glay_unit_zero()};
  GLAY_ConstraintSpace space;
  GLAY_Intrinsic sizes[2] = {{{0}, {0}}, {{0}, {0}}};
  GLAY_Result r = GLAY_OK;
  *out = glay_unit_zero();
  if (glay__set_to_other_than(style, glay__axis_property(data->props, &flow, true, 0), "auto")) {
    return GLAY_OK;
  }
  glay_space_init(&space);
  space.math_stretch.kind = GLAY_MATH_STRETCH_SHOWN;
  for (int shown = 0; r == GLAY_OK && shown < 2; shown++) {
    if (!shown || (r = glay__math_shown_set(data, &space, box, error)) == GLAY_OK) {
      r = glay__inline_measure(data->inl, box, &flow, &l->child_percent_block, NULL, 0, NULL, 0, none, l->allocator, &sizes[shown], &l->clamped, error);
    }
  }
  data->inl->math_shown = NULL;
  *out = glay_unit_sub(sizes[1].max_content, sizes[0].max_content, &l->clamped);
  return r;
}

/* The breaks the operators and spaces offer. */
static GLAY_Result breaks_find(const GLAY_BlockModeData * data, BlockLocal * l, struct GLAY_MathLines * ls, GLAY_Error * error) {
  static const char * const values[] = {"auto", "newline", "nobreak", "goodbreak", "badbreak", NULL};
  enum { AUTO = 0, NEWLINE, NOBREAK, GOODBREAK, BADBREAK };
  for (size_t i = 0; i < ls->leaf_count; i++) {
    const GLAY_Box * box = glay__math_lines_leaf(ls, i);
    const GLAY_BoxMath * math = glay__box_math(box);
    Owner owner = {NULL, i};
    GLAY_MathBreakKind kind;
    GLAY_MathOperatorProperties op;
    const char * value;
    size_t length;
    uint32_t c = 0;
    int style = STYLE_AFTER, word;
    GLAY_Result r;
    owner.box = !math ? NULL : math->element == GLAY_MATH_ELEMENT_SPACE ? box : (const GLAY_Box *)math->embellishment.core;
    if (!owner.box) {
      continue;
    }
    if ((r = attribute(data->inl, owner.box, "linebreak", &value, &length, error)) != GLAY_OK) {
      return r;
    }
    word = word_of(value, length, values);
    if (word == NOBREAK) {
      continue;
    }
    kind = word == NEWLINE ? GLAY_MATH_BREAK_FORCED : word == GOODBREAK ? GLAY_MATH_BREAK_GOOD : word == BADBREAK ? GLAY_MATH_BREAK_BAD : GLAY_MATH_BREAK_NONE;
    if (math->element != GLAY_MATH_ELEMENT_SPACE) {
      c = glay__math_operator_character(data->props, data->inl, owner.box, &l->clamped);
      if (kind == GLAY_MATH_BREAK_NONE) {
        if ((r = glay__math_operator_read(data->props, data->inl, box, &op, &l->clamped, error)) != GLAY_OK) {
          return r;
        }
        kind = op.form == GLAY_MATH_FORM_INFIX ? kind_of_character(c) : GLAY_MATH_BREAK_NONE;
      }
      if (kind != GLAY_MATH_BREAK_NONE && (r = style_of(data->inl, ls, &owner, c, &style, error)) != GLAY_OK) {
        return r;
      }
    }
    offer(ls, style == STYLE_BEFORE ? i : i + 1, kind, &owner, style);
    if (c == TIMES && kind != GLAY_MATH_BREAK_NONE && (r = shown_find(data->inl, ls, &owner, i, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* ---- the indents ---- */

static int by_id(const void * x, const void * y) {
  const Target * a = (const Target *)x, * b = (const Target *)y;
  const size_t n = a->length < b->length ? a->length : b->length;
  const int by = n ? memcmp(a->id, b->id, n) : 0;
  return by ? by : a->length != b->length ? (a->length < b->length ? -1 : 1) : a->leaf < b->leaf ? -1 : a->leaf > b->leaf;
}

/* Every leaf and row with an `id`, once one is asked for. */
static GLAY_Result targets_find(const GLAY_Allocator * a, const GLAY_InlineEnv * inl, struct GLAY_MathLines * ls, GLAY_Error * error) {
  if (ls->targets) {
    return GLAY_OK;
  }
  if (!(ls->targets = (Target *)a->calloc_fn(a->ctx, ls->count, sizeof *ls->targets))) {
    return out_of_memory(error);
  }
  for (size_t i = 0; i < ls->count; i++) {
    Target t = {NULL, 0, ls->nodes[i].leaf};
    const GLAY_Result r = attribute(inl, ls->nodes[i].box, "id", &t.id, &t.length, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (t.id && t.length) {
      ls->targets[ls->target_count++] = t;
    }
  }
  qsort(ls->targets, ls->target_count, sizeof *ls->targets, by_id);
  return GLAY_OK;
}

typedef struct Indents {
  const GLAY_BlockModeData * data;
  BlockLocal * l;
  struct GLAY_MathLines * ls;
  GLAY_Unit room;
} Indents;

static GLAY_Result align_of(Indents * in, const Owner * owner, GLAY_MathLinePlace place, int * out, GLAY_Error * error) {
  const Attribute special = place == GLAY_MATH_LINE_FIRST ? INDENT_ALIGN_FIRST : INDENT_ALIGN_LAST;
  *out = ALIGN_AUTO;
  for (int general = place == GLAY_MATH_LINE_MIDDLE; general < 2; general++) {
    const Attribute a = general ? INDENT_ALIGN : special;
    const GLAY_Box * by;
    const char * value;
    size_t length;
    GLAY_Result r = provider(in->data->inl, in->ls, owner, a, &by, error);
    if (r != GLAY_OK || (by && (r = attribute(in->data->inl, by, names[a], &value, &length, error)) != GLAY_OK)) {
      return r;
    }
    if (by && (*out = word_of(value, length, aligns)) != ALIGN_GENERAL) {
      return GLAY_OK;
    }
  }
  *out = ALIGN_AUTO;
  return GLAY_OK;
}

static GLAY_Result shift_of(Indents * in, const Owner * owner, GLAY_MathLinePlace place, GLAY_Unit * out, GLAY_Error * error) {
  const Attribute special = place == GLAY_MATH_LINE_FIRST ? INDENT_SHIFT_FIRST : INDENT_SHIFT_LAST;
  for (int general = place == GLAY_MATH_LINE_MIDDLE; general < 2; general++) {
    const Attribute a = general ? INDENT_SHIFT : special;
    const GLAY_Box * by;
    bool given = false;
    GLAY_Result r = provider(in->data->inl, in->ls, owner, a, &by, error);
    if (r != GLAY_OK || (by && (r = length_of(in->data->inl, by, names[a], in->room, &given, out, &in->l->clamped, error)) != GLAY_OK) || given) {
      return r;
    }
  }
  return GLAY_OK;
}

static GLAY_Result indent_of(void * user, size_t at, GLAY_MathLinePlace place, GLAY_MathIndent * out, GLAY_Error * error) {
  Indents * in = (Indents *)user;
  const Owner * owner = &in->ls->owners[at];
  const bool rtl = in->l->flow.direction == GMARK_CSS_DIRECTION_RTL;
  const GLAY_Box * by;
  int align;
  Target t = {NULL, 0, 0};
  GLAY_Result r;
  if ((r = align_of(in, owner, place, &align, error)) != GLAY_OK || (r = shift_of(in, owner, place, &out->shift, error)) != GLAY_OK) {
    return r;
  }
  /* "The terms left and right may ... be safely assumed to mean left and right", whatever the direction. */
  switch (align) {
  case ALIGN_LEFT: out->align = rtl ? GLAY_MATH_INDENT_END : GLAY_MATH_INDENT_START; return GLAY_OK;
  case ALIGN_RIGHT: out->align = rtl ? GLAY_MATH_INDENT_START : GLAY_MATH_INDENT_END; return GLAY_OK;
  case ALIGN_CENTER: out->align = GLAY_MATH_INDENT_CENTER; return GLAY_OK;
  case ALIGN_ID: out->align = GLAY_MATH_INDENT_AUTO; break;
  default: out->align = GLAY_MATH_INDENT_AUTO; return GLAY_OK;
  }
  if ((r = provider(in->data->inl, in->ls, owner, INDENT_TARGET, &by, error)) != GLAY_OK || !by ||
      (r = attribute(in->data->inl, by, names[INDENT_TARGET], &t.id, &t.length, error)) != GLAY_OK ||
      (r = targets_find(in->l->allocator, in->data->inl, in->ls, error)) != GLAY_OK) {
    return r;
  }
  /* The first of that name in the order of the tree. */
  size_t low = 0, high = in->ls->target_count;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if (by_id(&in->ls->targets[mid], &t) < 0) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  if (low < in->ls->target_count && in->ls->targets[low].length == t.length && !memcmp(in->ls->targets[low].id, t.id, t.length)) {
    out->align = rtl ? GLAY_MATH_INDENT_LEAF_END : GLAY_MATH_INDENT_LEAF;
    out->leaf = in->ls->targets[low].leaf;
  }
  return GLAY_OK;
}

/* ---- the lines ---- */

/* `overflow` of the `math` element: any value but "linebreak" has the formula not broken for want of room. */
static GLAY_Result automatic_of(const GLAY_BlockModeData * data, const BlockLocal * l, bool * out, GLAY_Error * error) {
  static const char * const others[] = {"scroll", "elide", "truncate", "scale", NULL};
  const GLAY_Box * b = l->box;
  const char * value;
  size_t length;
  GLAY_Result r;
  while (b && !(glay__box_math(b) && glay__box_math(b)->formula)) {
    b = glay_box_parent(b);
  }
  *out = true;
  if (!b || (r = attribute(data->inl, b, "overflow", &value, &length, error)) != GLAY_OK) {
    return b ? r : GLAY_OK;
  }
  *out = word_of(value, length, others) < 0;
  return GLAY_OK;
}

static GLAY_Result lines_make(const GLAY_BlockModeData * data, BlockLocal * l, bool bounded, GLAY_Unit size, GLAY_Error * error) {
  struct GLAY_MathLines * ls = l->math_lines;
  GLAY_MathRoom room = {bounded, true, size, ls->set.set_leaf};
  Indents in = {data, l, ls, size};
  const GLAY_Result r = automatic_of(data, l, &room.automatic, error);
  return r != GLAY_OK ? r
                      : glay__math_lines_break(ls->leaves, ls->leaf_count, &room, indent_of, &in, ls->lines, &ls->line_count, &l->clamped, error);
}

GLAY_Result glay__math_lines_measure(const GLAY_BlockModeData * data, BlockLocal * l, bool max, GLAY_Unit * out, GLAY_Error * error) {
  struct GLAY_MathLines * ls = l->math_lines;
  const GLAY_BoxMath * math = glay__box_math(l->box);
  GLAY_Unit x = glay_unit_zero(), group;
  GLAY_Result r;
  for (size_t i = 0; i < ls->leaf_count; i++) {
    const GLAY_MathKid * k = &l->kids[i];
    const bool spaced = k->embellished && (math->formula || !math->embellishment.core);
    x = spaced ? glay_unit_add(x, k->op.lspace, &l->clamped) : x;
    ls->leaves[i].x = x;
    ls->leaves[i].inline_size = k->metrics.inline_size;
    x = glay_unit_add(x, k->metrics.inline_size, &l->clamped);
    x = spaced ? glay_unit_add(x, k->op.rspace, &l->clamped) : x;
  }
  if (!max) { /* (the min-content size is asked for first) */
    if ((r = breaks_find(data, l, ls, error)) != GLAY_OK) {
      return r;
    }
    for (size_t i = 0; i < ls->leaf_count; i++) {
      const Node * n = &ls->nodes[ls->leaf_node[i]];
      if (n->shown &&
          (r = more_of(data, l, (const GLAY_Box *)glay__box_math(n->box)->embellishment.core, &ls->leaves[i].more, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if ((r = lines_make(data, l, !max, glay_unit_zero(), error)) != GLAY_OK) {
    return r;
  }
  *out = max && ls->line_count == 1 ? glay_unit_max_of(x, glay__math_lines_size(ls->lines, 1, &group, &l->clamped))
                                    : glay__math_lines_size(ls->lines, ls->line_count, &group, &l->clamped);
  return GLAY_OK;
}

/* ---- the layout ---- */

/* The edges of a leaf and of a row on the one line, from the start of the content: of the root's children first, then of what is in their
   fragments, which have a child for each. */
static void places_find(BlockLocal * l, struct GLAY_MathLines * ls) {
  const bool under_first = !glay__inline_over_at_block_start(&l->flow);
  size_t kid = 0;
  ls->baseline = under_first ? l->math_box.descent : l->math_box.ascent;
  for (size_t i = 0; i < ls->count; i++) {
    Node * n = &ls->nodes[i];
    GLAY_LogicalRect outer;
    if (n->parent == NONE) {
      const GLAY_InlineAtom * at = &l->atoms[kid];
      const GLAY_MathKid * k = &l->kids[kid++];
      n->fragment = at->fragment;
      n->margin[0] = at->margin_inline_start;
      n->margin[1] = at->margin_inline_end;
      n->margin[2] = at->margin_block_start;
      n->margin[3] = at->margin_block_end;
      n->rect.offset.inline_offset = glay_unit_add(k->place.inline_offset, n->margin[0], &l->clamped);
      n->rect.offset.block_offset = glay_unit_add(
          glay__math_block_offset(&l->math_box, k->place.rise, k->metrics.ascent, k->metrics.descent, under_first, &l->clamped), n->margin[2], &l->clamped);
    }
    else {
      Node * p = &ls->nodes[n->parent];
      const size_t child = p->leaf_end; /* (how many of its children are done, while they are) */
      const GLAY_LogicalOffset at = glay_fragment_child_offset(p->fragment, child);
      n->fragment = glay_fragment_child(p->fragment, child);
      n->used = glay__fragment_child_used(p->fragment, child);
      p->leaf_end++;
      if (n->used && n->used->has_margin) {
        n->margin[0] = n->used->margin[gmark_css_flow_inline_side(&l->flow, false)];
        n->margin[1] = n->used->margin[gmark_css_flow_inline_side(&l->flow, true)];
        n->margin[2] = n->used->margin[gmark_css_flow_block_side(&l->flow, false)];
        n->margin[3] = n->used->margin[gmark_css_flow_block_side(&l->flow, true)];
      }
      n->rect.offset.inline_offset = glay_unit_add(p->rect.offset.inline_offset, at.inline_offset, &l->clamped);
      n->rect.offset.block_offset = glay_unit_add(p->rect.offset.block_offset, at.block_offset, &l->clamped);
    }
    n->rect.size = glay_fragment_size_in(n->fragment, &l->flow);
    if (n->row) {
      n->leaf_end = 0;
      continue;
    }
    outer.offset.inline_offset = glay_unit_sub(n->rect.offset.inline_offset, n->margin[0], &l->clamped);
    outer.offset.block_offset = glay_unit_sub(n->rect.offset.block_offset, n->margin[2], &l->clamped);
    outer.size.inline_size = glay_unit_add(glay_unit_add(n->rect.size.inline_size, n->margin[0], &l->clamped), n->margin[1], &l->clamped);
    outer.size.block_size = glay_unit_add(glay_unit_add(n->rect.size.block_size, n->margin[2], &l->clamped), n->margin[3], &l->clamped);
    ls->leaves[n->leaf].x = outer.offset.inline_offset;
    ls->leaves[n->leaf].inline_size = outer.size.inline_size;
    /* Towards the block-start side and away from it, on whichever side the line-over edge is: the lines follow one another so. */
    ls->leaves[n->leaf].ascent = glay_unit_sub(ls->baseline, outer.offset.block_offset, &l->clamped);
    ls->leaves[n->leaf].descent = glay_unit_sub(glay_unit_add(outer.offset.block_offset, outer.size.block_size, &l->clamped), ls->baseline, &l->clamped);
  }
  for (size_t i = ls->count; i--;) {
    Node * n = &ls->nodes[i];
    if (n->row) {
      const Node * last = &ls->nodes[n->end - 1];
      n->leaf_end = last->row ? last->leaf_end : last->leaf + 1;
    }
  }
}

/* The space between two lines: `lineleading`, of which 100% is the font's MathLeading, "white space to be left between math formulas to
   ensure proper line spacing". */
static GLAY_Result spaces_find(const GLAY_BlockModeData * data, BlockLocal * l, struct GLAY_MathLines * ls, GLAY_Unit * space, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_FontEntry * fe = NULL;
  GLAY_Unit full = glay_unit_zero();
  GLAY_Result r = glay__inline_fonts_for(data->inl, style, &fe, error);
  if (r == GLAY_OK && fe) {
    GLAY_TextStore store = {l->allocator, NULL, 0, 0};
    GLAY_MathFont font;
    GLAY_MathConstants constants;
    if ((r = glay__math_font_of(data->inl, style, &store, &font, &l->clamped, error)) == GLAY_OK &&
        (r = glay__math_constants_read(&font, &constants, &l->clamped, error)) == GLAY_OK) {
      full = constants.math_leading;
    }
    glay__text_store_free(&store);
  }
  for (size_t i = 1; r == GLAY_OK && i < ls->line_count; i++) {
    const GLAY_Box * by;
    bool given;
    space[i] = full;
    if ((r = provider(data->inl, ls, &ls->owners[ls->lines[i].at], LEADING, &by, error)) == GLAY_OK && by) {
      r = length_of(data->inl, by, names[LEADING], full, &given, &space[i], &l->clamped, error);
    }
  }
  return r;
}

/* The baseline of `line`, from the line-over edge of the first that is here. */
static GLAY_Unit baseline_of(BlockLocal * l, const struct GLAY_MathLines * ls, size_t line) {
  return glay_unit_sub(ls->lines[line].baseline, ls->top, &l->clamped);
}

/* How far the leaf `leaf`, or a row that starts with it, moves to be on `line`, from its place on the one line. */
static GLAY_LogicalOffset moved(BlockLocal * l, const struct GLAY_MathLines * ls, size_t line, size_t leaf) {
  const GLAY_MathLine * at = &ls->lines[line];
  GLAY_LogicalOffset by;
  by.inline_offset = glay_unit_sub(at->grouped ? glay_unit_add(at->x, ls->content, &l->clamped) : at->x, ls->leaves[at->first].x, &l->clamped);
  by.inline_offset = leaf == at->first ? by.inline_offset : glay_unit_add(by.inline_offset, at->more, &l->clamped);
  by.block_offset = glay_unit_sub(baseline_of(l, ls, line), ls->baseline, &l->clamped);
  return by;
}

static GLAY_LogicalOffset plus(BlockLocal * l, GLAY_LogicalOffset a, GLAY_LogicalOffset b) {
  a.inline_offset = glay_unit_add(a.inline_offset, b.inline_offset, &l->clamped);
  a.block_offset = glay_unit_add(a.block_offset, b.block_offset, &l->clamped);
  return a;
}

/* Whether the leaf is on the line after its first one too. */
static bool twice(const struct GLAY_MathLines * ls, size_t leaf) {
  const size_t next = ls->line_of[leaf] + 1;
  return next < ls->line_count && ls->lines[next].first == leaf;
}

/* The lines the leaf is on in this fragment: so many. */
static size_t lines_here(const struct GLAY_MathLines * ls, size_t leaf, size_t out[2]) {
  size_t n = 0;
  if (ls->line_of[leaf] != NONE) {
    for (size_t i = ls->line_of[leaf], end = i + 1 + twice(ls, leaf); i < end; i++) {
      if (i >= ls->low && i < ls->high) {
        out[n++] = i;
      }
    }
  }
  return n;
}

/* Whether something of the row, or of the leaf, is in this fragment. */
static bool is_here(const struct GLAY_MathLines * ls, const Node * n) {
  return n->leaf_end > ls->lines[ls->low].first && n->leaf < ls->lines[ls->high - 1].end;
}

/* Whether the row's fragment is as it was, only moved: on one line, whose edges are not those of leaves in from the row's own. */
static bool row_moves(BlockLocal * l, const struct GLAY_MathLines * ls, const Node * n) {
  const size_t line = ls->line_of[n->leaf], last = n->leaf_end - 1;
  const GLAY_MathLeaf * a = &ls->leaves[n->leaf], * z = &ls->leaves[last];
  if (ls->line_of[last] != line || twice(ls, last)) {
    return false;
  }
  return !(ls->lines[line].first == n->leaf && glay_unit_cmp(a->x, n->rect.offset.inline_offset) != 0) &&
         !(ls->lines[line].end == n->leaf_end &&
             glay_unit_cmp(glay_unit_add(z->x, z->inline_size, &l->clamped), glay_unit_add(n->rect.offset.inline_offset, n->rect.size.inline_size, &l->clamped)) != 0);
}

static void join(BlockLocal * l, GLAY_LogicalRect * to, bool * any, GLAY_LogicalRect with) {
  if (*any) {
    const GLAY_Unit ie = glay_unit_max_of(glay_unit_add(to->offset.inline_offset, to->size.inline_size, &l->clamped),
        glay_unit_add(with.offset.inline_offset, with.size.inline_size, &l->clamped));
    const GLAY_Unit be = glay_unit_max_of(glay_unit_add(to->offset.block_offset, to->size.block_size, &l->clamped),
        glay_unit_add(with.offset.block_offset, with.size.block_size, &l->clamped));
    with.offset.inline_offset = glay_unit_min_of(with.offset.inline_offset, to->offset.inline_offset);
    with.offset.block_offset = glay_unit_min_of(with.offset.block_offset, to->offset.block_offset);
    with.size.inline_size = glay_unit_sub(ie, with.offset.inline_offset, &l->clamped);
    with.size.block_size = glay_unit_sub(be, with.offset.block_offset, &l->clamped);
  }
  *to = with;
  *any = true;
}

/* The margin box of a leaf, `by` from its place. */
static GLAY_LogicalRect outer_of(BlockLocal * l, const Node * n, GLAY_LogicalOffset by) {
  GLAY_LogicalRect r;
  r.offset.inline_offset = glay_unit_sub(n->rect.offset.inline_offset, n->margin[0], &l->clamped);
  r.offset.block_offset = glay_unit_sub(n->rect.offset.block_offset, n->margin[2], &l->clamped);
  r.offset = plus(l, r.offset, by);
  r.size.inline_size = glay_unit_add(glay_unit_add(n->rect.size.inline_size, n->margin[0], &l->clamped), n->margin[1], &l->clamped);
  r.size.block_size = glay_unit_add(glay_unit_add(n->rect.size.block_size, n->margin[2], &l->clamped), n->margin[3], &l->clamped);
  return r;
}

static GLAY_Result child_add(BlockLocal * l, GLAY_FragmentBuilder * b, const Node * n, const GLAY_Fragment * f, GLAY_LogicalOffset at,
    const GLAY_LogicalRect * in, GLAY_Error * error) {
  GLAY_Result r;
  at.inline_offset = glay_unit_sub(at.inline_offset, in->offset.inline_offset, &l->clamped);
  at.block_offset = glay_unit_sub(at.block_offset, in->offset.block_offset, &l->clamped);
  if ((r = glay_fragment_builder_add_child(b, (GLAY_Fragment *)glay__mutable(f), at, error)) == GLAY_OK && n->used && n->used->has_margin) {
    glay__fragment_builder_set_child_margins(b, glay__fragment_builder_child_count(b) - 1, n->used->margin);
  }
  return r;
}

static GLAY_Unit start_of_line(BlockLocal * l, const struct GLAY_MathLines * ls, size_t line) {
  return glay_unit_sub(ls->lines[line].baseline, ls->lines[line].ascent, &l->clamped);
}

static GLAY_Unit end_of_line(BlockLocal * l, const struct GLAY_MathLines * ls, size_t line) {
  return glay_unit_add(ls->lines[line].baseline, ls->lines[line].descent, &l->clamped);
}

/* Make the fragment of a row again, "the bounding box of the element": what is in it is made already. */
static GLAY_Result row_make(const GLAY_BlockModeData * data, BlockLocal * l, struct GLAY_MathLines * ls, size_t row, GLAY_Error * error) {
  Node * n = &ls->nodes[row];
  GLAY_FragmentBuilder * b = NULL;
  GLAY_Baselines baselines;
  bool any = false;
  size_t lines[2], first = ls->line_of[n->leaf], last = ls->line_of[n->leaf_end - 1] + twice(ls, n->leaf_end - 1);
  GLAY_Result r;
  first = first == NONE || first < ls->low ? ls->low : first;
  last = last >= ls->high ? ls->high - 1 : last;
  for (size_t c = row + 1; c < n->end; c = ls->nodes[c].end) {
    const Node * k = &ls->nodes[c];
    if (k->remade && is_here(ls, k)) {
      join(l, &n->placed, &any, k->placed);
    }
    else {
      const size_t on = lines_here(ls, k->leaf, lines);
      for (size_t i = 0; i < on; i++) {
        join(l, &n->placed, &any, outer_of(l, k, moved(l, ls, lines[i], k->leaf)));
      }
    }
  }
  if ((r = glay_fragment_builder_create(l->allocator, n->box, &l->flow, &b, error)) != GLAY_OK) {
    return r;
  }
  r = glay_fragment_builder_set_size(b, n->placed.size, error);
  for (size_t c = row + 1; r == GLAY_OK && c < n->end; c = ls->nodes[c].end) {
    const Node * k = &ls->nodes[c];
    if (k->remade && is_here(ls, k)) {
      r = child_add(l, b, k, k->made, k->placed.offset, &n->placed, error);
      continue;
    }
    const size_t on = lines_here(ls, k->leaf, lines);
    for (size_t i = 0; r == GLAY_OK && i < on; i++) {
      r = child_add(l, b, k, k->fragment, plus(l, k->rect.offset, moved(l, ls, lines[i], k->leaf)), &n->placed, error);
    }
  }
  if (r == GLAY_OK && n->leaf < ls->lines[ls->low].at) {
    /* (What is before these lines was broken in a room of another size, where it is not among the lines.) */
    const size_t begins = ls->line_of[n->leaf] == NONE ? ls->low : ls->line_of[n->leaf];
    r = glay_fragment_builder_set_part(b, GLAY_FRAGMENT_CONTINUED, begins < ls->low
            ? glay_unit_max_of(glay_unit_sub(end_of_line(l, ls, ls->low - 1), start_of_line(l, ls, begins), &l->clamped), glay_unit_zero())
            : glay_unit_zero(), error);
  }
  if (r == GLAY_OK && !glay_box_anonymous(n->box)) {
    r = glay__table_set_transforms(data->props, n->box, &l->flow, n->placed.size, b, &l->clamped, error);
  }
  if (r != GLAY_OK) {
    glay_fragment_builder_discard(b);
    return r;
  }
  baselines.has_first = baselines.has_last = true;
  baselines.first = glay_unit_sub(baseline_of(l, ls, first), n->placed.offset.block_offset, &l->clamped);
  baselines.last = glay_unit_sub(baseline_of(l, ls, last), n->placed.offset.block_offset, &l->clamped);
  glay_fragment_builder_set_baselines(b, baselines);
  glay_fragment_builder_set_clamped(b, l->clamped);
  return glay_fragment_builder_finish(b, &n->made, error);
}

void glay__math_lines_swap(BlockLocal * l) {
  struct GLAY_MathLines * ls = l->math_lines;
  GLAY_InlineAtom * const atoms = l->atoms;
  GLAY_LayoutResult ** const held = l->held;
  GLAY_MathKid * const kids = l->kids;
  const size_t count = l->atom_count;
  l->atoms = ls->atoms;
  l->held = ls->held;
  l->kids = ls->kids;
  l->atom_count = ls->atom_count;
  ls->atoms = atoms;
  ls->held = held;
  ls->kids = kids;
  ls->atom_count = count;
  l->atom = l->atom_count;
}

GLAY_Result glay__math_lines_shown(const GLAY_BlockModeData * data, BlockLocal * l, bool * any, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  struct GLAY_MathLines * ls;
  size_t leaves = 0;
  GLAY_Result r;
  *any = false;
  if ((r = glay__math_lines_start(data, l, &leaves, error)) != GLAY_OK || !leaves || (r = breaks_find(data, l, l->math_lines, error)) != GLAY_OK ||
      !l->math_lines->atom_count) {
    return r;
  }
  ls = l->math_lines;
  ls->atoms = (GLAY_InlineAtom *)a->calloc_fn(a->ctx, ls->atom_count, sizeof *ls->atoms);
  ls->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, ls->atom_count, sizeof *ls->held);
  ls->kids = (GLAY_MathKid *)a->calloc_fn(a->ctx, ls->atom_count, sizeof *ls->kids);
  if (!ls->atoms || !ls->held || !ls->kids) {
    return out_of_memory(error);
  }
  for (size_t i = 0; i < ls->count; i++) {
    const Node * n = &ls->nodes[i];
    if (n->shown) {
      ls->atoms[n->shown - 1].box = ls->kids[n->shown - 1].box = n->box;
    }
  }
  glay__math_lines_swap(l);
  l->atom = 0;
  *any = true;
  return GLAY_OK;
}

/* Where a line is broken at an operator that shows something else there, that takes the operator's place. */
static void shown_take(BlockLocal * l, struct GLAY_MathLines * ls) {
  const bool under_first = !glay__inline_over_at_block_start(&l->flow);
  for (size_t i = ls->lines[0].at ? 0 : 1; i < ls->line_count; i++) {
    const size_t leaf = ls->owners[ls->lines[i].at].leaf;
    Node * n = &ls->nodes[ls->leaf_node[leaf]];
    GLAY_MathLeaf * to = &ls->leaves[leaf];
    if (n->shown) {
      const GLAY_InlineAtom * at = &ls->atoms[n->shown - 1];
      const GLAY_MathBox * m = &ls->kids[n->shown - 1].metrics;
      to->inline_size = m->inline_size;
      to->ascent = under_first ? m->descent : m->ascent;
      to->descent = under_first ? m->ascent : m->descent;
      n->fragment = at->fragment;
      n->rect.size = glay_fragment_size_in(at->fragment, &l->flow);
      n->rect.offset.block_offset = glay_unit_add(glay_unit_sub(ls->baseline, to->ascent, &l->clamped), n->margin[2], &l->clamped);
      if (n->parent != NONE) {
        ls->nodes[n->parent].remade = true;
      }
    }
  }
}

/* ---- in a fragmentainer ---- */

/* Take up what the token says. */
static GLAY_Result resume(BlockLocal * l, struct GLAY_MathLines * ls, GLAY_Error * error) {
  const int32_t size = glay_unit_to_raw(l->content_inline);
  if (l->brk.from) {
    size_t length = 0;
    const void * data = glay_break_token_data(l->brk.from, &length);
    if (length != sizeof ls->set) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A formula was resumed from another mode's break token", NULL);
    }
    memcpy(&ls->set, data, sizeof ls->set);
    if (ls->set.leaf >= ls->leaf_count || ls->set.set_leaf > ls->set.leaf || ls->set.set_lines > ls->set.lines) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A formula was resumed at a place it does not have", NULL);
    }
  }
  if (ls->set.set_size != size) {
    ls->set.set_leaf = ls->set.leaf;
    ls->set.set_lines = ls->set.lines;
  }
  ls->set.set_size = size;
  return GLAY_OK;
}

/* Which of the lines are in this fragment: as many as have room, but for a break that was asked for. `orphans` and `widows` are of line boxes in
   a block container (CSS Fragmentation 3, 3.3), and these are none. */
static void choose(GLAY_ModeStep * step, BlockLocal * l, struct GLAY_MathLines * ls) {
  GLAY_LineBreaks * io = &l->brk.lines;
  const size_t count = ls->line_count - ls->low, before = ls->set.lines;
  size_t fit = 0, stay;
  (void)glay__block_break_lines(step, l); /* (they are not all laid) */
  for (size_t i = ls->low; i < ls->line_count; i++) {
    io->tallest = glay_unit_max_of(io->tallest, glay_unit_add(ls->lines[i].ascent, ls->lines[i].descent, &l->clamped));
  }
  while (fit < count && glay_unit_cmp(glay_unit_sub(end_of_line(l, ls, ls->low + fit), ls->top, &l->clamped), io->room) <= 0) {
    fit++;
  }
  stay = fit;
  if (io->stop) {
    stay = io->stop > before ? io->stop - before : 1;
    stay = stay < count ? stay : count;
  }
  else if (!fit && io->stays) {
    stay = 1;
  }
  ls->high = ls->low + stay;
  if (count > 1 && (fit || stay)) {
    io->best = before + (fit && fit < stay ? fit : stay < count ? stay : count - 1);
    io->best_appeal = GLAY_BREAK_APPEAL_PERFECT;
  }
  if (stay == count) {
    return;
  }
  io->broke = l->brk.stopped = l->brk.exact = true;
  io->appeal = stay ? GLAY_BREAK_APPEAL_PERFECT : GLAY_BREAK_APPEAL_LAST_RESORT;
  io->best = 0;
  io->shortage = glay_unit_sub(glay_unit_sub(end_of_line(l, ls, ls->high), ls->top, &l->clamped), io->room, &l->clamped);
  io->has_shortage = glay_unit_cmp(io->shortage, glay_unit_zero()) > 0;
  ls->on = ls->set;
  ls->on.leaf = (uint32_t)ls->lines[ls->high].at;
  ls->on.lines = (uint32_t)(before + stay);
  l->brk.mode_data = &ls->on;
  l->brk.mode_size = sizeof ls->on;
}

GLAY_Result glay__math_lines_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool resized, bool * broken, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  struct GLAY_MathLines * ls = l->math_lines;
  const GLAY_MathBox whole = l->math_box;
  GLAY_Unit group, * space;
  bool one;
  GLAY_Result r;
  *broken = false;
  if (!ls->leaf_count) {
    return GLAY_OK;
  }
  places_find(l, ls);
  for (size_t i = 0; i < ls->count; i++) {
    const Node * n = &ls->nodes[i];
    if (n->shown) {
      GLAY_MathLeaf * leaf = &ls->leaves[n->leaf];
      leaf->more = glay_unit_sub(ls->kids[n->shown - 1].metrics.inline_size, leaf->inline_size, &l->clamped);
    }
  }
  if (resized) {
    /* A glyph is of another size than was measured. A box as wide as its content takes what it needs, as far as there is room, before
       a line is broken for that. */
    const GLAY_Size * basis = &glay_step_space(step)->percent_inline;
    GLAY_Unit need;
    if ((r = lines_make(data, l, false, glay_unit_zero(), error)) != GLAY_OK) {
      return r;
    }
    need = ls->line_count == 1 ? l->math_box.inline_size : glay__math_lines_size(ls->lines, ls->line_count, &group, &l->clamped);
    if (basis->kind == GLAY_SIZE_DEFINITE) {
      const GLAY_Unit edges = glay_unit_sub(l->inline_size, l->content_inline, &l->clamped);
      need = glay_unit_min_of(need, glay_unit_max_of(l->content_inline, glay_unit_sub(basis->value, edges, &l->clamped)));
    }
    if ((r = glay__math_resize(data, step, l, need, true, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = resume(l, ls, error)) != GLAY_OK || (r = lines_make(data, l, true, l->content_inline, error)) != GLAY_OK) {
    return r;
  }
  one = !l->brk.from && ls->line_count == 1 && ls->lines[0].grouped && glay_unit_to_raw(ls->lines[0].x) == 0;
  if (one && !l->brk.on) {
    return GLAY_OK;
  }
  ls->low = ls->set.lines - ls->set.set_lines;
  ls->high = ls->line_count;
  if (ls->low >= ls->line_count || ls->lines[ls->low].at != ls->set.leaf) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A formula was not broken as it was before", NULL);
  }
  *broken = true;
  space = (GLAY_Unit *)a->calloc_fn(a->ctx, ls->line_count, sizeof *space);
  ls->line_of = (size_t *)a->malloc_fn(a->ctx, ls->leaf_count * sizeof *ls->line_of);
  if (!space || !ls->line_of) {
    a->free_fn(a->ctx, space);
    return out_of_memory(error);
  }
  for (size_t i = 0; i < ls->lines[0].first; i++) {
    ls->line_of[i] = NONE;
  }
  for (size_t i = 0, leaf = ls->lines[0].first; i < ls->line_count; i++) {
    for (; leaf < ls->lines[i].end; leaf++) {
      ls->line_of[leaf] = i;
    }
  }
  shown_take(l, ls);
  if ((r = spaces_find(data, l, ls, space, error)) == GLAY_OK) {
    (void)glay__math_lines_size(ls->lines, ls->line_count, &group, &l->clamped);
    glay__math_lines_stack(ls->leaves, ls->lines, ls->line_count, space, &l->math_box.ascent, &l->math_box.descent, &l->clamped);
    l->math_box.inline_size = group; /* what origin_of() places: of all the lines, so that in each fragment they are at one place */
  }
  a->free_fn(a->ctx, space);
  ls->top = start_of_line(l, ls, ls->low);
  if (r != GLAY_OK || !l->brk.on) {
    return r;
  }
  choose(step, l, ls);
  if (one && !l->brk.lines.broke) {
    *broken = false; /* it stays as it is */
    l->math_box = whole;
    return GLAY_OK;
  }
  l->math_box.ascent = l->math_box.descent = glay_unit_zero();
  if (ls->high > ls->low) {
    l->math_box.ascent = ls->lines[ls->low].ascent;
    l->math_box.descent = glay_unit_sub(end_of_line(l, ls, ls->high - 1), ls->lines[ls->low].baseline, &l->clamped);
  }
  return GLAY_OK;
}

GLAY_Result glay__math_lines_put(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error) {
  struct GLAY_MathLines * ls = l->math_lines;
  const GLAY_LogicalOffset own = {glay_unit_zero(), glay_unit_zero()};
  const GLAY_LogicalOffset content = {glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), l->math_origin.block_offset};
  size_t kid = 0;
  GLAY_Result r;
  size_t lines[2];
  if (ls->high == ls->low) {
    return GLAY_OK;
  }
  ls->content = glay_unit_sub(l->math_origin.inline_offset, content.inline_offset, &l->clamped);
  for (size_t i = ls->count; i--;) {
    Node * n = &ls->nodes[i];
    if (n->row && is_here(ls, n) && (n->remade || !row_moves(l, ls, n))) {
      if ((r = row_make(data, l, ls, i, error)) != GLAY_OK) {
        return r;
      }
      n->remade = true;
      if (n->parent != NONE) {
        ls->nodes[n->parent].remade = true;
      }
    }
  }
  for (size_t i = 0; i < ls->count; i = ls->nodes[i].end, kid++) {
    const Node * n = &ls->nodes[i];
    const size_t on = lines_here(ls, n->leaf, lines);
    if (!is_here(ls, n)) {
      continue;
    }
    if (!n->row) {
      l->atoms[kid].fragment = n->fragment;
    }
    if (n->remade) {
      l->atoms[kid].fragment = n->made;
      if ((r = glay__math_put(data, l, kid, plus(l, content, n->placed.offset), own, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    for (size_t k = 0; k < on; k++) {
      const GLAY_LogicalOffset at = plus(l, content, outer_of(l, n, moved(l, ls, lines[k], n->leaf)).offset);
      if ((r = k ? glay__math_put_again(data, l, kid, at, own, error) : glay__math_put(data, l, kid, at, own, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  l->baselines.has_first = l->baselines.has_last = true;
  l->baselines.first = glay_unit_add(content.block_offset, baseline_of(l, ls, ls->low), &l->clamped);
  l->baselines.last = glay_unit_add(content.block_offset, baseline_of(l, ls, ls->high - 1), &l->clamped);
  return GLAY_OK;
}

bool glay__math_break_place(const GLAY_BreakToken * token, size_t index, GLAY_RowPlace * out) {
  size_t size = 0;
  const void * data = glay_break_token_data(token, &size);
  LinesGoOn at;
  if (index || !data || size != sizeof at) {
    return false;
  }
  memcpy(&at, data, sizeof at);
  *out = (GLAY_RowPlace){0, at.leaf, false, 0};
  return true;
}
