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
 * The paint order of a layout (paint.h): CSS Positioned Layout 4, "Painting order", over the fragment tree.
 *
 * The boxes are read first, for what each is painted as (a stacking context, something painted as one, or part of
 * the box round it); then the fragments, for where each is and what clips, scrolls, transforms and sticks it; then each
 * unit's content is put in order, and the units are walked. Every walk is a loop over an array, never a recursion.
 */

#include "frameset_internal.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "../core/scale.h"
#include "paint_internal.h"
#include "page_ledger.h"

#include <ghoti.io/layout/gaps.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/layout/table.h>

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define NONE SIZE_MAX
#define UNKNOWN (SIZE_MAX - 1)

/* How far a clip with one edge reaches from it, px: past anything drawn. */
#define CLAMP_FAR 1048576

/* What a box is painted as. */
typedef enum Unit {
  UNIT_NONE,      /* part of the unit round it */
  UNIT_ATOMIC,    /* a non-positioned atomic inline: painted as one, where it is in its line; or a float, among its unit's floats */
  UNIT_CONTAINER, /* positioned, `z-index: auto`: painted as one, among its context's positioned boxes */
  UNIT_CONTEXT    /* a stacking context */
} Unit;

/* The layers of a stacking context's child units. */
enum { LAYER_NEGATIVE, LAYER_ZERO, LAYER_POSITIVE };

typedef struct BoxInfo {
  const GLAY_Box * box;
  size_t scope;   /* the Scope it is in */
  size_t tree;    /* its place in tree order in its scope: its number, or that of what it is a copy of */
  size_t owner;   /* the nearest unit at or above it: itself where it is one */
  size_t context; /* the nearest stacking context at or above it */
  size_t rc;      /* the box whose 3D rendering context it is in; NONE */
  int32_t z;
  uint8_t unit;
  bool styled;     /* a box of its own, with a style: not an anonymous box or a text run */
  bool preserves;  /* its used transform-style is preserve-3d */
  bool plane;      /* it is in the 3D rendering context of its parent, in a plane of its own whether it is transformed or not */
  bool replaced;
  size_t own;      /* a unit's: how many fragments of its own it has that are not parts of lines */
  size_t split;    /* the nearest divided context at or above it, itself where it is one: NONE; UNKNOWN until split_of() */
  size_t first_piece, last_piece, at_piece; /* a unit's Pieces, NONE: none; and the one last asked for */
  size_t line_stamp, line_node; /* 1 + the last line it had a fragment on, and that fragment's chain */
  size_t rank;      /* its place in paint tree order: its number, but for a flex item, the order-modified one */
  size_t place;     /* its place among the backgrounds and borders of blocks: its rank, but for what is in a table */
  size_t end;       /* a table wrapper's: the place after everything in it */
  size_t ord_first; /* a flex container's first item in that order (NONE: tree order) */
  size_t ord_next;  /* an item's successor in that order, NONE for the last */
  bool ordered;     /* it is a flex item with an `ord_next` */
  bool item;        /* it is a flex item that is not positioned */
  bool floats;      /* it is a float */
  size_t first_frag; /* 1 + its first PFrag, 0: none */
  bool whole;       /* a context whose style is applied to all of it at once: it has an effect, or `clips` */
  bool blends;      /* and its only effect is `mix-blend-mode` */
  bool twice;       /* two of its `own` fragments are of one page */
  size_t own_page;  /* the page of the last of them */
  bool cut;         /* an inline box with an effect that is of the shape of each of its fragments (cut_whole()) */
  size_t parts;     /* such a box's: how many */
  bool clips;       /* absolutely positioned, with a `clip` other than auto */
  size_t clip_above; /* the nearest box above it that `clips`; NONE */
  size_t clip_node; /* its first GLAY_PAINT_NODE_CLIP_RECT, 0: none */
  size_t shown;     /* a region's box: 1 + the Scope of what it shows of its flow, in however many fragments; 0: none yet */
  size_t fixed_node, fixed_base, fixed_link; /* fixed_chain() */
  size_t flow_line; /* 1 + the PFrag of the line it is out of the flow of, 0: none that says; read_flow_lines() */
  bool line;         /* it is no box, but the group of a `::first-line`: `box` is the block container its line is in */
} BoxInfo;

typedef struct PFrag {
  const GLAY_Fragment * f;
  size_t parent;       /* NONE: the root */
  const GLAY_UsedEdges * used; /* what the parent's layout used to place it; NULL: the root's */
  size_t box;          /* BoxInfo, NONE: a line's */
  size_t scope;        /* the Scope its box, or the line's, is in */
  size_t node, content; /* the chain the fragment is drawn through, and the one its children are */
  double x, y;         /* px, from the root fragment's top left, as laid out */
  double width, height;
  bool line;
  size_t copy;         /* GLAY_PaintItem::copy */
  bool again;          /* GLAY_PaintItem::again */
  size_t column;       /* the innermost fragmentainer round it, a PFrag; NONE */
  size_t page;         /* GLAY_PaintItem::page */
  size_t last;         /* the last fragment below it, itself where there is none; set where Make::drawn is */
  size_t group;        /* the innermost LineGroup it is in; NONE */
  bool sides;          /* it is the Side::at of a cut box's */
  size_t around;       /* the nearest above it that is, by its place in the flow; NONE */
  size_t lead;         /* what of that it is in: a fragment on the line that `around` is, itself or one above it; NONE where it is no line's */
} PFrag;

/* A line whose `::first-line` has an effect: that is an inline box round the line's content (CSS Pseudo-Elements 4, 2.1), and so a
   stacking context with all that is on the line, a part of an inline box that goes on after it, and the floats and the
   positioned boxes that stand in its text, wherever those are. */
typedef struct LineGroup {
  size_t frag;  /* the line's PFrag */
  size_t outer; /* the LineGroup round it; NONE */
  size_t unit;  /* its BoxInfo, a stacking context that is no box's */
  size_t piece; /* its Piece */
} LineGroup;

/* One painting of a unit. The group of a first line is one too, of a unit of its own, and stands in it for the unit its block container is
   in: all in that unit that is on the line is in the group's piece. What has an effect and is divided is painted fragment by fragment, each as a group by itself, since "such effects
   are applied per fragment" (CSS Fragmentation 3, 5.5); a box like that is called a divided context here. Any other unit is painted once,
   in one order for all of its fragments, as columns are in one stacking context (CSS Multi-column Layout 1, 3.5). In a divided
   context it is painted once for each of the context's fragments that has something of it. */
typedef struct Piece {
  size_t unit;     /* BoxInfo */
  size_t frag;     /* one of a divided context's: its PFrag; NONE */
  size_t in;       /* any other's: the piece of the nearest divided context or first line's group round the unit; NONE */
  size_t as;       /* the unit it is painted for: `unit`, but for a first line's group the one its block container is in */
  size_t host;     /* the piece it is painted in; NONE: in none */
  size_t context;  /* the nearest one at or above it of a stacking context; NONE */
  size_t next;     /* the unit's next one; NONE */
  size_t first_item, items;     /* its entries, once sorted */
  size_t first_child, children; /* a context's: the positioned boxes and contexts in it, once sorted */
  bool walked;     /* an atomic one's: its place in the list is found */
} Piece;

/* Where a divided context has a piece. */
typedef struct Side {
  size_t unit;
  size_t at;    /* a PFrag: the fragmentainer; of an inline box that is cut, the line, or the block in it that broke it */
  size_t frag;  /* the context's own fragment there, or that block's */
  size_t piece;
} Side;

typedef enum EntryKind { ENTRY_DECORATIONS, ENTRY_FIRST_LINE, ENTRY_TABLE_PART, ENTRY_GAPS, ENTRY_FRAMES, ENTRY_TABLE, ENTRY_TABLE_OUTLINE, ENTRY_CONTENT, ENTRY_TEXT, ENTRY_ANNOTATION, ENTRY_MODE, ENTRY_UNIT } EntryKind;

typedef struct Entry {
  size_t piece;   /* whose it is */
  uint8_t phase;  /* GLAY_PaintPhase: ROOT, BLOCKS, FLOATS or CONTENT */
  uint8_t kind;   /* EntryKind */
  size_t carrier; /* the fragment that orders it: a line, or the fragment itself */
  bool after;     /* it comes after everything else its carrier orders */
  size_t order;   /* the BoxInfo whose place it has; once order() is done that place itself */
  bool ends;      /* it comes after everything in that box, a table's wrapper */
  size_t seq;     /* and then the order it was made in */
  size_t frag;    /* PFrag */
  size_t box;     /* BoxInfo */
  const GLAY_Box * text; /* ENTRY_TEXT, ENTRY_ANNOTATION: the box as the line has it; NULL */
  size_t child;   /* ENTRY_UNIT: the unit's Piece */
  size_t node;
  size_t annotation; /* ENTRY_ANNOTATION: which of the line's; ENTRY_MODE: which of the fragment's items */
  size_t run;        /* ENTRY_ANNOTATION: which run of its text */
  double x, y, width, height;
} Entry;

typedef struct Child {
  size_t context, piece; /* Pieces */
  int32_t z;
  size_t rank;
  bool line;   /* it is the group of a first line, after the block container it has the rank of */
  uint8_t layer;
} Child;

typedef struct Slot {
  const void * key;
  size_t value;
} Slot;

typedef struct Ptrs {
  Slot * slots;
  size_t count, cap;
} Ptrs;

/* What the boxes of a box are looked up in: the document's, or those of a named flow in one of its regions. A box is one, in however
   many regions it has fragments, but in each it is painted in that region's stacking context. So a flow's boxes are read once,
   as a pattern that nothing is drawn of, and each region has copies of those it shows, made when they are asked for. */
typedef struct Scope {
  Ptrs map;              /* GLAY_Box -> BoxInfo */
  const GLAY_Box * root; /* NULL: the document's */
  size_t pattern;        /* the scope its boxes are copies of: itself for a pattern, and for the document */
  size_t around;         /* the BoxInfo of the region's box it is shown in; NONE for a pattern */
  size_t first;          /* a pattern's: the scope of the flow's first region, NONE while there is none */
} Scope;

/* The page area of a page that has something on the one that is listed, or of that itself: its fragment, and where its corner is. */
typedef struct Sheet {
  const GLAY_Fragment * area;
  size_t page;
  double x, y;
} Sheet;

typedef struct Make {
  const GLAY_PaintEnv * env;
  const GLAY_Allocator * a;
  GLAY_Error * error;
  GLAY_Result result;
  BoxInfo * boxes;
  size_t box_count, box_cap;
  Scope * scopes;  /* the document's first */
  size_t scope_count, scope_cap;
  Ptrs patterns;   /* a flow's root box -> its pattern */
  PFrag * frags;
  size_t copies; /* how many places so far show something over again */
  size_t frag_count, frag_cap;
  bool drawn;      /* a fragment has items its mode draws */
  bool tables;     /* a box is a table */
  Ptrs sticky;     /* the fragments sticky positioning shifts */
  Ptrs held;       /* and those the page they are on does, each with its place in: */
  GLAY_StickyShift * shifts;
  size_t shift_count, shift_cap;
  Piece * pieces;
  size_t piece_count, piece_cap;
  LineGroup * groups;
  size_t group_count, group_cap;
  Side * sides;    /* sorted */
  size_t side_count, side_cap;
  size_t * chain;  /* piece_at()'s */
  size_t chain_count, chain_cap;
  Entry * entries;
  size_t entry_count, entry_cap;
  Child * children;
  size_t child_count, child_cap;
  Sheet * sheets;  /* those of the pages listed, in order; none where the page is listed alone */
  size_t sheet_count, page;
  bool down; /* the pages follow each other downward, not sideways */
  const GLAY_LayoutResult * const * pages; /* those the list is made of: the one listed is `index` */
  const GLAY_PageLedger * ledger; /* what stands for those of them that are NULL; NULL where all are given */
  size_t index;
  const GLAY_PageSheet * sheet; /* what the page listed is printed on */
  Ptrs slices, line_slices; /* the boxes the page itself has a further slice of (GLAY_PaintItem::again), and those it has one of a line of */
  bool canvased;   /* the canvas is drawn */
  size_t root_box; /* the root element's BoxInfo, NONE */
  GLAY_PaintList * list;
} Make;

struct GLAY_PaintList {
  const GLAY_Allocator * a;
  GLAY_Fragment * root; /* held: the items' fragments are its */
  GLAY_Fragment ** others; /* held too: those of other pages */
  size_t other_count;
  GLAY_PaintItem * items;
  size_t count, cap;
  GLAY_PaintNode * nodes;
  size_t node_count, node_cap;
};

/* `p`, of `*cap` items of `size`, grown to hold one past `count`; NULL, with the failure recorded, when it cannot be. */
static void * more(Make * m, void * p, size_t count, size_t * cap, size_t size) {
  size_t c = *cap ? *cap * 2 : 32;
  void * q;
  if (count < *cap) {
    return p;
  }
  if (c > SIZE_MAX / size || !(q = m->a->calloc_fn(m->a->ctx, c, size))) {
    m->result = GLAY_ERR_OOM;
    glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    return NULL;
  }
  if (count) {
    memcpy(q, p, count * size);
  }
  m->a->free_fn(m->a->ctx, p);
  *cap = c;
  return q;
}

/* Room for one more in `array`, in `(out)`; the count is raised. NULL, the array as it was, when it cannot grow. */
#define PUSH(m, type, array, count, cap, out) \
  do { \
    type * grown_ = (type *)more((m), (array), (count), &(cap), sizeof(type)); \
    (out) = grown_ ? &grown_[(count)] : NULL; \
    if (grown_) { \
      (array) = grown_; \
      (count)++; \
    } \
  } while (0)

static size_t hash(const void * p, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)p;
  x ^= x >> 33;
  x *= UINT64_C(0xff51afd7ed558ccd);
  x ^= x >> 29;
  return (size_t)x & (cap - 1);
}

static bool ptrs_put(Make * m, Ptrs * t, const void * key, size_t value) {
  if ((t->count + 1) * 2 > t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 64;
    Slot * slots = (Slot *)m->a->calloc_fn(m->a->ctx, cap, sizeof *slots);
    if (!slots) {
      m->result = GLAY_ERR_OOM;
      glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
      return false;
    }
    for (size_t i = 0; i < t->cap; i++) {
      if (t->slots[i].key) {
        size_t k = hash(t->slots[i].key, cap);
        while (slots[k].key) {
          k = (k + 1) & (cap - 1);
        }
        slots[k] = t->slots[i];
      }
    }
    m->a->free_fn(m->a->ctx, t->slots);
    t->slots = slots;
    t->cap = cap;
  }
  size_t k = hash(key, t->cap);
  while (t->slots[k].key && t->slots[k].key != key) {
    k = (k + 1) & (t->cap - 1);
  }
  t->count += !t->slots[k].key;
  t->slots[k].key = key;
  t->slots[k].value = value;
  return true;
}

static size_t ptrs_get(const Ptrs * t, const void * key) {
  if (!t->cap || !key) {
    return NONE;
  }
  for (size_t k = hash(key, t->cap); t->slots[k].key; k = (k + 1) & (t->cap - 1)) {
    if (t->slots[k].key == key) {
      return t->slots[k].value;
    }
  }
  return NONE;
}

/* How far the page shifts fragment `f`; NULL for not at all. */
static const GLAY_StickyShift * held_by(const Make * m, const GLAY_Fragment * f) {
  const size_t i = ptrs_get(&m->held, f);
  const GLAY_StickyShift * s = i < m->shift_count ? &m->shifts[i] : NULL;
  return s && s->fragment == f && (glay_unit_cmp(s->x, glay_unit_zero()) || glay_unit_cmp(s->y, glay_unit_zero())) ? s : NULL;
}

/* The copy scope `scope` has of box `of` of its pattern, made where there is none; NONE when it cannot be. What it says of others is
   still the pattern's. */
static size_t copy_box(Make * m, size_t scope, size_t of) {
  const GLAY_Box * box = m->boxes[of].box;
  size_t i = ptrs_get(&m->scopes[scope].map, box);
  BoxInfo * b;
  if (i != NONE) {
    return i;
  }
  i = m->box_count;
  PUSH(m, BoxInfo, m->boxes, m->box_count, m->box_cap, b);
  if (!b || !ptrs_put(m, &m->scopes[scope].map, box, i)) {
    return NONE;
  }
  *b = m->boxes[of];
  b->scope = scope;
  b->clip_node = b->fixed_node = b->fixed_base = b->line_stamp = b->line_node = 0;
  b->first_frag = 0;
  b->fixed_link = NONE;
  return i;
}

/* The same, and of every box it speaks of: each is above it, so this ends. */
static size_t copy_boxes(Make * m, size_t scope, size_t of) {
  const size_t before = m->box_count, copy = copy_box(m, scope, of), around = m->scopes[scope].around;
  for (size_t i = before; copy != NONE && i < m->box_count; i++) {
    const BoxInfo b = m->boxes[i];
    /* The pattern has no unit round it: that is the region's. */
    const size_t owner = b.owner == NONE ? m->boxes[around].owner : copy_box(m, scope, b.owner);
    const size_t context = b.context == NONE ? m->boxes[around].context : copy_box(m, scope, b.context);
    const size_t rc = b.rc == NONE ? NONE : copy_box(m, scope, b.rc);
    const size_t clip = b.clip_above == NONE ? NONE : copy_box(m, scope, b.clip_above);
    if (m->result != GLAY_OK) {
      return NONE;
    }
    m->boxes[i].owner = owner;
    m->boxes[i].context = context;
    m->boxes[i].rc = rc;
    m->boxes[i].clip_above = clip;
  }
  return copy;
}

/* The BoxInfo in `scope` of `box`, or of the nearest box above it that has one; NONE for none, and when it cannot be made. It may move
   the boxes. */
static size_t info_of(Make * m, size_t scope, const GLAY_Box * box) {
  const size_t pattern = m->scopes[scope].pattern;
  for (; box; box = glay_box_parent(box)) {
    size_t i = ptrs_get(&m->scopes[pattern].map, box);
    if (i != NONE) {
      return pattern == scope ? i : copy_boxes(m, scope, i);
    }
  }
  return NONE;
}

/* The box painting takes `box` to be in: the inline box a block-level box broke (CSS 2 §9.2.1.1), else its parent. */
static const GLAY_Box * paint_parent(const GLAY_Box * box) {
  const GLAY_Box * split = glay__box_split_in(box);
  return split ? split : glay_box_parent(box);
}

/* The BoxInfo of what box `i` is in: of the root of a flow, the region's box it is shown in. */
static size_t info_above(Make * m, size_t i) {
  const size_t scope = m->boxes[i].scope;
  return m->boxes[i].box == m->scopes[scope].root ? m->scopes[scope].around : info_of(m, scope, paint_parent(m->boxes[i].box));
}

/* Whether a `mask-image` or the like, one value or a list of layers, names any image. */
static bool any_image(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, id);
  if (v && v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (!glay__is_keyword(&v->children[i], "none")) {
        return true;
      }
    }
    return false;
  }
  return v && !glay__is_keyword(v, "none");
}

/* CSS Color 4, "opacity": a value below 1 makes a stacking context. */
static bool see_through(const GLAY_FlowProps * p, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, p->opacity);
  return v && (((v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_ZERO) && v->number < 1) ||
                  (v->kind == GMARK_CSS_VAL_PERCENTAGE && v->number < 100));
}

/* Whether `style` has a clip path, a mask or a backdrop filter, which are made for the shape of a box. */
static bool cut_whole(const GLAY_FlowProps * p, const GMARK_CSS_Computed_Style * style) {
  return glay__set_to_other_than(style, p->clip_path, "none") || glay__set_to_other_than(style, p->backdrop_filter, "none") ||
         any_image(style, p->mask_image) || any_image(style, p->mask_border_source);
}

/* Whether `style` changes how a box of it is drawn as a whole, by itself; `boxed` as for effects(). */
static bool drawn_whole(const GLAY_FlowProps * p, const GMARK_CSS_Computed_Style * style, bool boxed) {
  return see_through(p, style) || cut_whole(p, style) || glay__set_to_other_than(style, p->filter, "none") ||
         glay__set_to_other_than(style, p->mix_blend_mode, "normal") ||
         (boxed && (glay__transform_any(p, style) || glay__set_to_other_than(style, p->perspective, "none") ||
                       glay__set_to_other_than(style, p->transform_style, "flat")));
}

/* Whether `style` makes a stacking context by anything but its position and `z-index`: of a box that is transformable
   and may be contained (`boxed`: not a non-atomic inline box), in a 3D rendering context where `in_3d`, to which
   `z-index` applies where `z_applies`. */
static bool effects(const GLAY_FlowProps * p, const GMARK_CSS_Computed_Style * style, bool boxed, bool in_3d,
    bool z_applies) {
  /* CSS Will Change 1: "If any non-initial value of a property would create a stacking context on the element,
     specifying that property in will-change must create a stacking context on the element". */
  static const char * const always[] = {"opacity", "filter", "-webkit-filter", "backdrop-filter", "mix-blend-mode",
      "isolation", "clip-path", "mask", "mask-image", "-webkit-mask-image", "mask-border", "mask-border-source",
      "-webkit-mask-box-image-source", "-webkit-mask-box-image", "-webkit-mask", "view-transition-name"};
  static const char * const transformable[] = {"transform", "translate", "rotate", "scale", "offset-path", "offset",
      "perspective", "transform-style", "contain", "-webkit-transform", "-webkit-perspective",
      "-webkit-transform-style"};
  static const char * const position[] = {"position"};
  static const char * const z_index[] = {"z-index"};
  static const char * const backface[] = {"backface-visibility", "-webkit-backface-visibility"};
  const GMARK_CSS_Value * will = gmark_css_computed_root(style, p->will_change);
  if (glay__set_to_other_than(style, p->isolation, "auto") ||
      /* CSS View Transitions 1, "named and transitioning": "Form a stacking context", "at any time". */
      glay__set_to_other_than(style, p->view_transition_name, "none") ||
      glay__will_change_names(will, always, sizeof always / sizeof always[0]) ||
      glay__will_change_names(will, position, 1) ||
      (z_applies && glay__will_change_names(will, z_index, 1))) {
    return true;
  }
  if (!boxed) {
    return false;
  }
  GLAY_Containment c;
  glay__containment_read(p, style, &c);
  return c.layout || c.paint ||
         (in_3d && glay__set_to_other_than(style, p->backface_visibility, "visible")) ||
         glay__will_change_names(will, transformable, sizeof transformable / sizeof transformable[0]) ||
         (in_3d && glay__will_change_names(will, backface, sizeof backface / sizeof backface[0]));
}

static int32_t z_value(const GMARK_CSS_Value * v, bool * set) {
  *set = v && (v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_ZERO);
  if (!*set) {
    return 0;
  }
  return v->number >= (double)INT32_MAX ? INT32_MAX
         : v->number <= (double)INT32_MIN ? INT32_MIN
         : (int32_t)v->number;
}

bool glay__paint_stacks(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  const GLAY_Box * above = glay_box_parent(box);
  const GMARK_CSS_Computed_Style * around = above && !glay_box_anonymous(above) ? (const GMARK_CSS_Computed_Style *)glay_box_style(above) : NULL;
  return glay__box_css_region(box) || (style && effects(props, style, true, around && gmark_css_computed_used_preserve_3d(around, false), glay__box_position(props, box) != GLAY_POSITION_STATIC));
}

int32_t glay__paint_z(const GLAY_FlowProps * props, const GLAY_Box * box, bool * set) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  *set = false;
  return style ? z_value(gmark_css_computed_root(style, props->z_index), set) : 0;
}

/* Whether `box` holds the footnotes of one page: the root of a tree of its own, that is in the fragment of a footnote area. */
static bool notes_box(const Make * m, const GLAY_Box * box) {
  return box && !glay_box_parent(box) && glay_box_anonymous(box) && box != m->env->root_box && !glay__box_flow_root(box) &&
         glay_box_mode(box) != m->env->viewport_mode;
}

/* Whether `box` is a page-margin box, a page's footnote area or what is in that, which are in none of the document's boxes. (What it contains is of
   its pseudo-element too.) */
static bool margin_box(const Make * m, const GLAY_Box * box) {
  return notes_box(m, box) ||
         (box && !glay_box_parent(box) && (glay__pseudo_page_margin(glay_box_pseudo(box)) || glay__pseudo_page_notes(glay_box_pseudo(box))));
}

/* What `box`, the next of `scope` in tree order, is painted as, appended to the boxes. */
static bool classify(Make * m, size_t scope, const GLAY_Box * box, bool root_element) {
  const GLAY_PaintEnv * env = m->env;
  const GLAY_Mode * mode = glay_box_mode(box);
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  size_t index = m->box_count, above = box == m->scopes[scope].root ? NONE : info_of(m, scope, paint_parent(box));
  BoxInfo * b;
  PUSH(m, BoxInfo, m->boxes, m->box_count, m->box_cap, b);
  if (!b || !ptrs_put(m, &m->scopes[scope].map, box, index)) {
    return false;
  }
  memset(b, 0, sizeof *b);
  b->box = box;
  b->scope = scope;
  b->rank = b->tree = index;
  m->tables = m->tables || glay__box_table(box)->part == GLAY_TABLE_BOX_GRID;
  b->ord_first = b->ord_next = b->first_piece = b->last_piece = b->at_piece = NONE;
  b->split = UNKNOWN;
  b->styled = style && !glay_box_anonymous(box) && mode != &env->inl->text_mode && mode != &env->inl->break_mode;
  /* (A frame's box shows a document, which is the caller's to draw as a replaced element's content is.) */
  b->replaced = glay__box_replaced(box) != NULL || glay__frameset_frame(mode);
  b->rc = above != NONE ? m->boxes[above].rc : NONE;
  b->unit = UNIT_NONE;
  /* The top layer is out of its ancestors' clips. */
  b->clip_above = above == NONE || glay__box_top(box) ? NONE : m->boxes[above].clips ? above : m->boxes[above].clip_above;
  /* A flex item that is not positioned is painted as an inline block is, as one, and its `z-index` makes it a stacking context
     (CSS Flexbox 1, 4.3). */
  b->item = !root_element && glay_box_parent(box) && glay__box_flex_container(glay_box_parent(box)) && !glay__box_top(box) && !glay__box_legend(box) &&
      (!style || glay__box_position(env->props, box) == GLAY_POSITION_STATIC);
  /* "For each of its descendants that is a non-positioned float, in tree order: paint a stacking container" (CSS Positioned Layout 4,
     "Painting order"): a float is painted as one, between the block-level boxes and the lines of what is round it. */
  b->floats = !root_element && glay__box_floats(box);
  /* (What a table's style makes of it as a whole is its wrapper's, and not again its grid's. A column is a box that nothing is in but
     a background, shown in cells that are not its own: neither its `opacity` nor its `position` is of any effect, in both browsers.) */
  const GLAY_TableBoxPart part = glay__box_table(box)->part;
  if (margin_box(m, box)) {
    /* "'z-index' always affects page-margin boxes as if they were positioned elements", and each is a stacking context (CSS Paged Media 3,
       "Page Backgrounds and Painting Order"). What else would make one does not apply. */
    bool has_z;
    b->z = z_value(gmark_css_computed_root(style, env->props->z_index), &has_z); /* (footnotes are after their area, whose style they have) */
    b->unit = UNIT_CONTEXT;
  }
  else if (b->styled && part != GLAY_TABLE_BOX_GRID && part != GLAY_TABLE_BOX_COLUMN && part != GLAY_TABLE_BOX_COLUMN_GROUP) {
    const GLAY_FlowProps * p = env->props;
    size_t element = above;
    while (element != NONE && (!m->boxes[element].styled || glay__box_table(m->boxes[element].box)->part == GLAY_TABLE_BOX_GRID)) {
      element = info_above(m, element);
    }
    bool in_3d = element != NONE && m->boxes[element].preserves;
    bool inline_box = mode == &env->inl->inline_mode;
    GLAY_Position position = glay__box_position(p, box);
    bool positioned = position != GLAY_POSITION_STATIC, has_z = false;
    const bool whole = drawn_whole(p, style, !inline_box);
    b->clips = (position == GLAY_POSITION_ABSOLUTE || position == GLAY_POSITION_FIXED) && glay__set_to_other_than(style, p->clip, "auto");
    b->blends = whole && !b->clips && !see_through(p, style) && !cut_whole(p, style) && !glay__set_to_other_than(style, p->filter, "none") &&
               (inline_box || (!glay__transform_any(p, style) && !glay__set_to_other_than(style, p->perspective, "none") &&
                                  !glay__set_to_other_than(style, p->transform_style, "flat")));
    b->preserves = !inline_box && gmark_css_computed_used_preserve_3d(style, b->replaced);
    b->rc = in_3d ? (m->boxes[element].rc != NONE ? m->boxes[element].rc : element) : b->preserves ? index : NONE;
    /* (The text gives a plane to the 3D transformed elements. In both pinned browsers a box that extends the context has one as well, and one
       whose `will-change` names `transform`: it shows its face though its parent's back is hidden.) */
    static const char * const transform[] = {"transform", "-webkit-transform"};
    b->plane = in_3d && !inline_box &&
               (b->preserves || glay__will_change_names(gmark_css_computed_root(style, p->will_change), transform, sizeof transform / sizeof transform[0]));
    if (positioned || b->item) {
      b->z = z_value(gmark_css_computed_root(style, p->z_index), &has_z);
    }
    /* (A box of a formula is no context, though MathML Core says that it "generates a new stacking context": it says too that its
       children are painted as blocks are, and in both pinned browsers a negative `z-index` goes behind it. design.md section 20.) */
    /* CSS Regions 1, 3.2: regions "create a new stacking context". */
    if (root_element || glay__box_top(box) || glay__box_css_region(box) || position == GLAY_POSITION_FIXED || position == GLAY_POSITION_STICKY || has_z ||
        whole || effects(p, style, !inline_box, in_3d, positioned || b->item)) {
      b->unit = UNIT_CONTEXT;
      b->whole = whole || b->clips;
      /* A filter is too where the box has a style of its own on a first line, whose `color` a `currentcolor` in it is. */
      b->cut = inline_box && (cut_whole(p, style) || (glay_box_first_line_style(box) && glay__set_to_other_than(style, p->filter, "none")));
    }
    else if (positioned) {
      b->unit = UNIT_CONTAINER;
    }
    else if (b->item || b->floats || (glay__inline_atomic(env->inl, box) && !b->replaced)) {
      b->unit = UNIT_ATOMIC;
    }
  }
  else if (b->item || b->floats) {
    b->unit = UNIT_ATOMIC;
  }
  else if (root_element) {
    b->unit = UNIT_CONTEXT;
  }
  /* (What is round a flow is in no pattern: NONE.) */
  const size_t top = m->scopes[scope].root ? NONE : index;
  b->owner = b->unit != UNIT_NONE ? index : above == NONE ? top : m->boxes[above].owner;
  b->context = b->unit == UNIT_CONTEXT ? index : above == NONE ? top : m->boxes[above].context;
  return true;
}

/* The box after `b` in tree order below `top`. */
static const GLAY_Box * tree_next(const GLAY_Box * b, const GLAY_Box * top) {
  if (glay_box_first_child(b)) {
    return glay_box_first_child(b);
  }
  while (b != top && !glay_box_next_sibling(b)) {
    b = glay_box_parent(b);
  }
  return b == top ? NULL : glay_box_next_sibling(b);
}

/* The boxes of the first line's copy of `box` (glay__box_line_twin()) taken as `box`'s: a fragment of one is painted as
   the box it restyles. */
static bool map_twins(Make * m, size_t scope, const GLAY_Box * box, const GLAY_Box * twin) {
  Ptrs * map = &m->scopes[scope].map;
  const GLAY_Box * a = box, * b = twin;
  while (a && b) {
    size_t i = ptrs_get(map, a);
    if (i != NONE && !ptrs_put(m, map, b, i)) {
      return false;
    }
    a = tree_next(a, box);
    b = tree_next(b, twin);
  }
  return true;
}

/* A flex container's items are painted, as they are laid out, in order-modified document order (CSS Flexbox 1, 4.2: "flex
   items paint exactly the same as inline blocks, except that order-modified document order is used in place of raw document
   order"). */
typedef struct ItemOrder {
  int64_t order;
  size_t index;
} ItemOrder;

static int by_item_order(const void * a, const void * b) {
  const ItemOrder * x = (const ItemOrder *)a, * y = (const ItemOrder *)b;
  if (x->order != y->order) {
    return x->order < y->order ? -1 : 1;
  }
  return x->index < y->index ? -1 : (x->index > y->index ? 1 : 0);
}

/* The order of the flex items of box `c`, whose children are `kids`. Sets `*any` when one is not 0. */
static bool link_items(Make * m, size_t c, bool * any) {
  const GLAY_Box * box = m->boxes[c].box;
  size_t n = 0, k = 0;
  ItemOrder * list;
  for (const GLAY_Box * ch = glay_box_first_child(box); ch; ch = glay_box_next_sibling(ch)) {
    n++;
  }
  if (n < 2) {
    return true;
  }
  list = (ItemOrder *)m->a->calloc_fn(m->a->ctx, n, sizeof *list);
  if (!list) {
    glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    return false;
  }
  /* A legacy box orders its items by `-webkit-box-ordinal-group` (initial 1) in place of `order`. */
  const bool legacy = glay__legacy_box(m->env->props, (const GMARK_CSS_Computed_Style *)glay_box_style(box));
  for (const GLAY_Box * ch = glay_box_first_child(box); ch; ch = glay_box_next_sibling(ch)) {
    size_t i = ptrs_get(&m->scopes[m->boxes[c].scope].map, ch);
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(ch);
    const GMARK_CSS_Value * v = style && !glay_box_anonymous(ch)
        ? glay__value_single(gmark_css_computed_root(style, legacy ? m->env->props->box_ordinal_group : m->env->props->order))
        : NULL;
    int64_t o = v && (v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_NUMBER) ? (int64_t)v->number : (legacy ? 1 : 0);
    if (glay__box_out_of_flow(ch) != GLAY_IN_FLOW) {
      o = legacy ? 1 : 0; /* an absolutely positioned child is painted as `order: 0` among the items (CSS Flexbox 1, 4.1) */
    }
    if (i == NONE) {
      m->a->free_fn(m->a->ctx, list);
      return true; /* a child with no number of its own: left in tree order */
    }
    *any = *any || o != (legacy ? 1 : 0);
    list[k++] = (ItemOrder){o, i};
  }
  if (n > 1) {
    qsort(list, n, sizeof *list, by_item_order);
  }
  m->boxes[c].ord_first = list[0].index;
  for (size_t j = 0; j < n; j++) {
    m->boxes[list[j].index].ordered = true;
    m->boxes[list[j].index].ord_next = j + 1 < n ? list[j + 1].index : NONE;
  }
  m->a->free_fn(m->a->ctx, list);
  return true;
}

/* Give the box a place, unless it has one: 0 is none, and the first is 1. */
static void place_box(Make * m, size_t scope, const GLAY_Box * box, size_t * places) {
  const size_t i = ptrs_get(&m->scopes[scope].map, box);
  if (i != NONE && !m->boxes[i].place) {
    m->boxes[i].place = ++*places;
  }
}

/* Place the columns under `parent`, or its rows and cells: a part and then those in it, down to the cells. */
static void place_parts(Make * m, size_t scope, const GLAY_Box * parent, bool columns, size_t * places) {
  const GLAY_Box * at = glay_box_first_child(parent);
  while (at) {
    const GLAY_TableBoxPart part = glay__box_table(at)->part;
    const bool column = part == GLAY_TABLE_BOX_COLUMN_GROUP || part == GLAY_TABLE_BOX_COLUMN;
    const bool taken = part >= GLAY_TABLE_BOX_ROW_GROUP && part <= GLAY_TABLE_BOX_COLUMN && column == columns;
    if (taken) {
      place_box(m, scope, at, places);
    }
    if (taken && part != GLAY_TABLE_BOX_CELL && glay_box_first_child(at)) {
      at = glay_box_first_child(at);
      continue;
    }
    while (at != parent && !glay_box_next_sibling(at)) {
      at = glay_box_parent(at);
    }
    at = at == parent ? NULL : glay_box_next_sibling(at);
  }
}

/* Number the boxes in paint tree order: their numbers, except below a flex container with a reordered item. And give them their
   places: a table's parts come one after the other, its columns first, before the blocks in its cells (CSS Positioned Layout 4,
   "paint a block's decorations"). The boxes are those of `scope`, from number `from` on. */
static bool rank_boxes(Make * m, size_t scope, size_t from) {
  const Ptrs * map = &m->scopes[scope].map;
  bool any = false;
  size_t counter = 0, places = 0, cur = from;
  for (size_t i = from; i < m->box_count; i++) {
    if (glay__box_flex_container(m->boxes[i].box) && !link_items(m, i, &any)) {
      return false;
    }
  }
  if (!any) {
    for (size_t i = from; i < m->box_count; i++) {
      m->boxes[i].ord_first = m->boxes[i].ord_next = NONE;
      m->boxes[i].ordered = false;
    }
  }
  if (from == m->box_count || (!any && !m->tables)) {
    for (size_t i = from; i < m->box_count; i++) {
      m->boxes[i].place = i;
    }
    return true;
  }
  for (;;) {
    const GLAY_Box * box = m->boxes[cur].box;
    size_t next = NONE;
    m->boxes[cur].rank = counter++;
    place_box(m, scope, box, &places);
    if (glay__box_table(box)->part == GLAY_TABLE_BOX_GRID) {
      place_parts(m, scope, box, true, &places);
      place_parts(m, scope, box, false, &places);
    }
    if (m->boxes[cur].ord_first != NONE) {
      next = m->boxes[cur].ord_first;
    }
    else if (glay_box_first_child(box)) {
      next = ptrs_get(map, glay_box_first_child(box));
    }
    while (next == NONE) {
      size_t up;
      if (glay__box_table(m->boxes[cur].box)->part == GLAY_TABLE_BOX_WRAPPER) {
        m->boxes[cur].end = ++places;
      }
      if (cur == from) {
        return true;
      }
      if (m->boxes[cur].ordered) {
        next = m->boxes[cur].ord_next;
      }
      else if (glay_box_next_sibling(m->boxes[cur].box)) {
        next = ptrs_get(map, glay_box_next_sibling(m->boxes[cur].box));
      }
      if (next != NONE) {
        break;
      }
      up = info_of(m, scope, glay_box_parent(m->boxes[cur].box));
      if (up == NONE) {
        return true;
      }
      cur = up;
    }
    cur = next;
  }
}

/* A new scope, its number in `*out`; its pattern is `pattern`, NONE for itself. */
static bool scope_put(Make * m, const GLAY_Box * root, size_t pattern, size_t around, size_t * out) {
  Scope * s;
  PUSH(m, Scope, m->scopes, m->scope_count, m->scope_cap, s);
  if (!s) {
    return false;
  }
  memset(s, 0, sizeof *s);
  *out = m->scope_count - 1;
  s->root = root;
  s->pattern = pattern == NONE ? *out : pattern;
  s->around = around;
  s->first = NONE;
  return true;
}

static bool read_boxes(Make * m, size_t scope, const GLAY_Box * top, const GLAY_Box * element);
static bool notes_box(const Make * m, const GLAY_Box * box);

/* The boxes of the footnotes in `area`, a footnote area's fragment. */
static bool read_notes(Make * m, size_t scope, const GLAY_Fragment * area) {
  for (size_t i = 0; i < glay_fragment_child_count(area); i++) {
    if (!read_boxes(m, scope, glay_fragment_box(glay_fragment_child(area, i)), NULL)) {
      return false;
    }
  }
  return true;
}

/* The footnote areas and page floats below the page's own children in `f`, and what is in them. (A page area has at most one fragment for each of the document's boxes a column is
   in, and the tree is no deeper than the limits allow.) */
static bool read_column_notes(Make * m, size_t scope, const GLAY_Fragment * f) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * box = glay_fragment_box(k);
    const bool area = box && glay__pseudo_page_notes(glay_box_pseudo(box));
    if (area && glay_fragment_box(f) != glay_fragment_box(m->list->root) && (!read_boxes(m, scope, box, NULL) || !read_notes(m, scope, k))) {
      return false;
    }
    /* And the containers of the page floats of columns, each the root of a tree of its own. (Those of the page's are read with its children.) */
    if (!area && glay_fragment_box(f) != glay_fragment_box(m->list->root) && notes_box(m, box) && !read_boxes(m, scope, box, NULL)) {
      return false;
    }
    if (box && !area && !read_column_notes(m, scope, k)) {
      return false;
    }
  }
  return true;
}


/* Read `top` and the boxes below it into `scope`; `element` is the root element's. */
static bool read_boxes(Make * m, size_t scope, const GLAY_Box * top, const GLAY_Box * element) {
  const size_t from = m->box_count;
  for (const GLAY_Box * b = top; b; b = tree_next(b, top)) {
    size_t index = m->box_count;
    if (!classify(m, scope, b, b == element)) {
      return false;
    }
    if (b == element) {
      m->root_box = index;
    }
  }
  /* After every box has its number: a twin's boxes are numbered as the originals. */
  for (const GLAY_Box * b = top; b; b = tree_next(b, top)) {
    const GLAY_Box * twin = glay__box_line_twin(b);
    if (twin && !map_twins(m, scope, b, twin)) {
      return false;
    }
  }
  return rank_boxes(m, scope, from);
}

/* What read_boxes() makes of the document's tree, which is the same for every page: a list of each of many pages would otherwise
   read the whole document again, so that printing took the square of its length. It holds until the boxes are changed. */
typedef struct GLAY_PaintKept {
  const GLAY_Allocator * a;
  const GLAY_Box * top;
  BoxInfo * boxes;
  size_t box_count;
  Ptrs map;
  bool tables;
  size_t root_box;
} GLAY_PaintKept;

void glay__paint_kept_drop(GLAY_PaintKept ** kept) {
  if (kept && *kept) {
    const GLAY_Allocator * a = (*kept)->a;
    a->free_fn(a->ctx, (*kept)->boxes);
    a->free_fn(a->ctx, (*kept)->map.slots);
    a->free_fn(a->ctx, *kept);
    *kept = NULL;
  }
}

/* A copy of `bytes` at `from`, or NULL (memory). */
static void * copy_of(const GLAY_Allocator * a, const void * from, size_t bytes) {
  void * to = a->calloc_fn(a->ctx, 1, bytes);
  if (to) {
    memcpy(to, from, bytes);
  }
  return to;
}

/* Keep what has been read of the tree under `top`, before anything of one page is written into it. Without the memory for it the
   next page reads the tree again. */
static void keep_boxes(const Make * m, const GLAY_Box * top) {
  GLAY_PaintKept * k = (GLAY_PaintKept *)m->a->calloc_fn(m->a->ctx, 1, sizeof *k);
  if (!k) {
    return;
  }
  k->a = m->a;
  k->top = top;
  k->box_count = m->box_count;
  k->map = m->scopes[0].map;
  k->tables = m->tables;
  k->root_box = m->root_box;
  k->boxes = (BoxInfo *)copy_of(m->a, m->boxes, m->box_count * sizeof *m->boxes);
  k->map.slots = (Slot *)copy_of(m->a, m->scopes[0].map.slots, m->scopes[0].map.cap * sizeof *k->map.slots);
  *m->env->kept = k;
  if (!k->boxes || !k->map.slots) {
    glay__paint_kept_drop(m->env->kept);
  }
}

/* Take what was kept as read_boxes() of the document's tree made it. */
static bool take_boxes(Make * m, const GLAY_PaintKept * k) {
  m->boxes = (BoxInfo *)copy_of(m->a, k->boxes, k->box_count * sizeof *m->boxes);
  m->scopes[0].map = k->map;
  m->scopes[0].map.slots = (Slot *)copy_of(m->a, k->map.slots, k->map.cap * sizeof *k->map.slots);
  if (!m->boxes || !m->scopes[0].map.slots) {
    m->result = GLAY_ERR_OOM;
    glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    return false;
  }
  m->box_count = m->box_cap = k->box_count;
  m->tables = k->tables;
  m->root_box = k->root_box;
  return true;
}

static bool read_document(Make * m) {
  const GLAY_Box * top = m->env->root_box;
  const GLAY_Box * element = top;
  size_t scope;
  m->root_box = NONE;
  if (!scope_put(m, NULL, NONE, NONE, &scope)) {
    return false;
  }
  if (!top) {
    return true;
  }
  if (glay_box_mode(top) == m->env->viewport_mode) {
    element = glay_box_first_child(top);
  }
  GLAY_PaintKept ** kept = m->env->kept;
  if (kept && *kept && (*kept)->top == top) {
    if (!take_boxes(m, *kept)) {
      return false;
    }
  }
  else {
    if (!read_boxes(m, scope, top, element)) {
      return false;
    }
    /* (A document that is printed is listed once a page, a page alone or among the others; one on a screen mostly once.) */
    if (kept && glay_box_pseudo(glay_fragment_box(m->list->root)) == GLAY_PSEUDO_PAGE && m->box_count) {
      glay__paint_kept_drop(kept);
      keep_boxes(m, top);
    }
  }
  for (size_t i = 0; i < glay_fragment_child_count(m->list->root); i++) {
    const GLAY_Box * box = glay_fragment_box(glay_fragment_child(m->list->root, i));
    if (margin_box(m, box) && !read_boxes(m, scope, box, NULL)) {
      return false;
    }
    if (box && glay__pseudo_page_notes(glay_box_pseudo(box)) && !read_notes(m, scope, glay_fragment_child(m->list->root, i))) {
      return false;
    }
  }
  /* And the footnote areas of the columns, wherever those are in the page area. */
  if (top && glay_box_pseudo(glay_fragment_box(m->list->root)) == GLAY_PSEUDO_PAGE && !read_column_notes(m, scope, m->list->root)) {
    return false;
  }
  return true;
}

/* The scope of the flow of `root` in the region's box `around`. */
static bool scope_enter(Make * m, const GLAY_Box * root, size_t around, size_t * out) {
  size_t pattern = ptrs_get(&m->patterns, root);
  if (m->boxes[around].shown) {
    *out = m->boxes[around].shown - 1;
    return true;
  }
  if (pattern == NONE &&
      (!scope_put(m, root, NONE, NONE, &pattern) || !ptrs_put(m, &m->patterns, root, pattern) || !read_boxes(m, pattern, root, NULL))) {
    return false;
  }
  if (!scope_put(m, root, pattern, around, out)) {
    return false;
  }
  m->boxes[around].shown = *out + 1;
  if (m->boxes[around].box == glay_box_parent(root)) {
    m->scopes[pattern].first = *out;
  }
  return true;
}

/* The scope of a fragment of `box`, NULL for a line, that is a child of fragment `parent`: its parent's, but for the root of a flow, and
   for a box that is positioned against something outside its flow, which goes with the first region. */
static bool scope_of(Make * m, size_t parent, const GLAY_Box * box, size_t * out) {
  const size_t scope = parent == NONE ? 0 : m->frags[parent].scope;
  const Ptrs * map = &m->scopes[m->scopes[scope].pattern].map;
  const GLAY_Box * b = box;
  *out = scope;
  while (b && !glay__box_flow_root(b) && ptrs_get(map, b) == NONE) {
    b = glay_box_parent(b);
  }
  if (!b || ptrs_get(map, b) != NONE) {
    return true;
  }
  if (b == box && parent != NONE && m->frags[parent].box != NONE) {
    return scope_enter(m, box, m->frags[parent].box, out);
  }
  const size_t pattern = ptrs_get(&m->patterns, b);
  if (pattern != NONE && m->scopes[pattern].first != NONE) {
    *out = m->scopes[pattern].first;
    return true;
  }
  /* The first region shows nothing else of the flow. */
  size_t outer = 0;
  while (outer < m->frag_count && m->frags[outer].f && glay_fragment_box(m->frags[outer].f) != glay_box_parent(b)) {
    outer++;
  }
  if (outer == m->frag_count || m->frags[outer].box == NONE) {
    m->result = GLAY_ERR_INTERNAL;
    glay__error_set(m->error, GLAY_ERR_INTERNAL, "A box of a named flow is placed before its first region", NULL);
    return false;
  }
  return scope_enter(m, b, m->frags[outer].box, out);
}

/* ---- the chains ---- */

static GLAY_Unit unit_of(double v) {
  GLAY_Unit u;
  bool clamped = false;
  return glay_unit_from_measure(v, &u, &clamped) ? u : glay_unit_zero();
}

static GLAY_PhysicalRect rect_of(double x, double y, double width, double height) {
  GLAY_PhysicalRect r;
  r.x = unit_of(x);
  r.y = unit_of(y);
  r.width = unit_of(width);
  r.height = unit_of(height);
  return r;
}

/* A new node of kind `kind` under `parent`, its index in `*out`. */
static GLAY_PaintNode * node_put(Make * m, GLAY_PaintNodeKind kind, size_t parent, const GLAY_Fragment * f, size_t * out) {
  GLAY_PaintList * l = m->list;
  GLAY_PaintNode * n;
  PUSH(m, GLAY_PaintNode, l->nodes, l->node_count, l->node_cap, n);
  if (!n) {
    return NULL;
  }
  memset(n, 0, sizeof *n);
  n->kind = kind;
  n->parent = parent;
  n->fragment = f;
  *out = l->node_count - 1;
  return n;
}

void glay__matrix_multiply(double out[16], const double a[16], const double b[16]) {
  for (int c = 0; c < 4; c++) {
    for (int r = 0; r < 4; r++) {
      out[4 * c + r] = a[r] * b[4 * c] + a[4 + r] * b[4 * c + 1] + a[8 + r] * b[4 * c + 2] + a[12 + r] * b[4 * c + 3];
    }
  }
}

/* `matrix`, of the space of a box at (x, y), in the list's: T(x, y) matrix T(-x, -y). */
void glay__matrix_about(double out[16], const double matrix[16], double x, double y) {
  double to[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, from[16], tmp[16];
  memcpy(from, to, sizeof from);
  to[12] = x;
  to[13] = y;
  from[12] = -x;
  from[13] = -y;
  glay__matrix_multiply(tmp, to, matrix);
  glay__matrix_multiply(out, tmp, from);
}

/* The element a box's perspective and 3D rendering context are from: its parent element's box, so an inline box a block
   broke is the parent of that block, and passes on neither (CSS Transforms 2, "perspective" and "3D Rendering
   Contexts": they reach the children of the element, and a non-transformable box has neither). */
static const GLAY_Box * parent_element(const GLAY_Box * box) {
  const GLAY_Box * p = paint_parent(box);
  while (p && ((glay_box_anonymous(p) && !glay__box_flow_root(p)) || glay__box_table(p)->part == GLAY_TABLE_BOX_GRID)) {
    p = paint_parent(p);
  }
  return p && glay__box_flow_root(p) ? NULL : p; /* (a region is not the parent of what is shown in it) */
}

/* The offsets of `rect()` in the order they are written, commas left out: how many there are, at most five. */
static size_t rect_offsets(const GMARK_CSS_Value * v, const GMARK_CSS_Value * out[5], size_t n) {
  for (size_t i = 0; i < v->child_count && n < 5; i++) {
    const GMARK_CSS_Value * c = &v->children[i];
    if (c->kind == GMARK_CSS_VAL_LIST) {
      n = rect_offsets(c, out, n);
    }
    else if (c->kind != GMARK_CSS_VAL_TOKEN) {
      out[n++] = c;
    }
  }
  return n;
}

/* The rectangle `clip` keeps of fragment `f`, whose box has one (CSS Masking 1, "clip"): offsets from the border box's top and
   left edges, `auto` the edge itself; without a width or a height where an edge is past the other. */
static bool clip_rect(Make * m, const PFrag * f, GLAY_PhysicalRect * out) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(glay_fragment_box(f->f));
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, m->env->props->clip), * offsets[5];
  const GLAY_Unit zero = unit_of(0);
  const double zoom = glay__used_zoom(style);
  GLAY_Unit side[4] = {zero, unit_of(f->width), unit_of(f->height), zero}; /* top, right, bottom, left */
  bool clamped = false;
  if (!v || v->kind != GMARK_CSS_VAL_FUNCTION || rect_offsets(v, offsets, 0) != 4) {
    m->result = GLAY_ERR_INTERNAL;
    glay__error_set(m->error, GLAY_ERR_INTERNAL, "A computed value of clip is no rect() of four offsets", "clip");
    return false;
  }
  for (int k = 0; k < 4; k++) {
    GLAY_LengthKind kind;
    if (glay__is_keyword(offsets[k], "auto")) {
      continue;
    }
    if ((m->result = glay_length_resolve(offsets[k], NULL, zoom, &side[k], &kind, &clamped, m->error)) != GLAY_OK) {
      return false;
    }
  }
  out->x = glay_unit_add(unit_of(f->x), side[3], &clamped);
  out->y = glay_unit_add(unit_of(f->y), side[0], &clamped);
  out->width = glay_unit_sub(side[1], side[3], &clamped);
  out->height = glay_unit_sub(side[2], side[0], &clamped);
  if (glay_unit_to_raw(out->width) < 0) {
    out->width = zero;
  }
  if (glay_unit_to_raw(out->height) < 0) {
    out->height = zero;
  }
  return true;
}

/* Whether box `at`, which is above a box that `within` (NONE: the viewport) is above too, is in `within`. Boxes are in tree order in a
   scope, and a scope is all in the box its flow is shown in. */
static bool box_within(const Make * m, size_t at, size_t within) {
  return within == NONE || m->boxes[at].scope != m->boxes[within].scope || m->boxes[at].tree > m->boxes[within].tree;
}

/* A fixed box is clipped by the `clip` of every ancestor, though its containing block is above them. `*under` is the chain its
   containing block gives it, of the box `within` (NONE: the viewport): the clips of the ancestors between are put on it, outermost
   first, once for all the fixed boxes that have them. */
static bool fixed_chain(Make * m, size_t box, size_t within, size_t * under) {
  const size_t base = *under;
  size_t at = m->boxes[box].clip_above, inner = NONE;
  while (at != NONE && box_within(m, at, within) && !(m->boxes[at].fixed_node && m->boxes[at].fixed_base == base)) {
    m->boxes[at].fixed_link = inner;
    inner = at;
    at = m->boxes[at].clip_above;
  }
  if (at != NONE && box_within(m, at, within)) {
    *under = m->boxes[at].fixed_node;
  }
  for (; inner != NONE; inner = m->boxes[inner].fixed_link) {
    BoxInfo * b = &m->boxes[inner];
    if (!b->clip_node) {
      continue; /* it has no fragment */
    }
    const GLAY_PaintNode own = m->list->nodes[b->clip_node];
    GLAY_PaintNode * n = node_put(m, GLAY_PAINT_NODE_CLIP_RECT, *under, own.fragment, under);
    if (!n) {
      return false;
    }
    n->rect = own.rect;
    n->clip_x = n->clip_y = true;
    n->space = own.space;
    n->grouped = own.grouped;
    b->fixed_node = *under;
    b->fixed_base = base;
  }
  return true;
}

static bool page_of(const Make * m, GLAY_PhysicalRect * border);

/* Whether a matrix takes the plane z = 0 to itself, with no perspective in it. */
static bool flat_map(const double a[16]) {
  return a[2] == 0 && a[3] == 0 && a[6] == 0 && a[7] == 0 && a[14] == 0;
}

/* The chains of fragment `i`: the one it is drawn through, under `parent`'s content or from the viewport where it is
   fixed to it, and the one its own content is. */
static bool chain(Make * m, size_t i, size_t under) {
  PFrag * f = &m->frags[i];
  const GLAY_Fragment * fr = f->f;
  const GLAY_Box * box = glay_fragment_box(fr);
  const GMARK_CSS_Flow * flow = glay_fragment_flow(fr);
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(fr);
  const GLAY_FragmentTransform * t = glay_fragment_transform(fr);
  GLAY_PaintNode * n;
  size_t node = under;
  const GLAY_AnchorUses * u = box ? glay__box_anchor_uses(box) : NULL;
  if (u && u->standard && (u->compensates_x || u->compensates_y)) {
    /* "as if affected by a transform (before any other transforms)": outermost on the box's chain. */
    if (!(n = node_put(m, GLAY_PAINT_NODE_ANCHOR, node, fr, &node))) {
      return false;
    }
    n->rect = rect_of(f->x, f->y, f->width, f->height);
    n->clip_x = u->compensates_x;
    n->clip_y = u->compensates_y;
    n->remembered_x = u->x;
    n->remembered_y = u->y;
  }
  const GLAY_StickyShift * held = held_by(m, fr);
  if (held || ptrs_get(&m->sticky, fr) != NONE) {
    if (!(n = node_put(m, GLAY_PAINT_NODE_STICKY, node, fr, &node))) {
      return false;
    }
    n->fixed_x = held ? held->x : glay_unit_zero();
    n->fixed_y = held ? held->y : glay_unit_zero();
    n->rect = rect_of(f->x, f->y, f->width, f->height);
  }
  /* A box with no transform of its own still needs a node where it is a plane all the same, or its used transform-style is preserve-3d and something
     about the chain is its own: the perspective of its parent, which its context's planes are seen through; or a chain that
     does not flatten above the root of a new context, or tilts its plane: the content is at no depth of that chain (CSS Transforms 2, 4).
     The node is the identity. */
  bool placed = false;
  if (!t && box && f->box != NONE && m->boxes[f->box].plane) {
    placed = true;
  }
  else if (!t && box && f->box != NONE && m->boxes[f->box].preserves) {
    size_t element = info_of(m, f->scope, parent_element(box));
    bool root = element == NONE || !m->boxes[element].preserves;
    size_t p = f->parent;
    while (p != NONE && glay_fragment_box(m->frags[p].f) != parent_element(box)) {
      p = m->frags[p].parent;
    }
    placed = p != NONE && glay_fragment_perspective(m->frags[p].f);
    for (size_t at = node; !placed && root && at; at = m->list->nodes[at].parent) {
      if (m->list->nodes[at].kind == GLAY_PAINT_NODE_TRANSFORM) {
        placed = !m->list->nodes[at].flattens || !flat_map(m->list->nodes[at].matrix.m);
        break;
      }
    }
  }
  if ((t || placed) && box && f->box != NONE) {
    /* The perspective of the element it is a child of, through any anonymous fragment and line between. */
    const GLAY_Box * owner = parent_element(box);
    const GLAY_FragmentTransform * perspective = NULL;
    size_t p = f->parent;
    while (p != NONE && glay_fragment_box(m->frags[p].f) != owner) {
      p = m->frags[p].parent;
    }
    if (p != NONE) {
      perspective = glay_fragment_perspective(m->frags[p].f);
    }
    size_t element = info_of(m, f->scope, owner);
    bool flat = element == NONE || !m->boxes[element].preserves;
    if (perspective) {
      if (!(n = node_put(m, GLAY_PAINT_NODE_TRANSFORM, node, m->frags[p].f, &node))) {
        return false;
      }
      glay__matrix_about(n->matrix.m, perspective->m, m->frags[p].x, m->frags[p].y);
      n->rect = rect_of(m->frags[p].x, m->frags[p].y, m->frags[p].width, m->frags[p].height);
      n->flattens = flat;
      flat = false; /* after the perspective, not before it */
    }
    if (!(n = node_put(m, GLAY_PAINT_NODE_TRANSFORM, node, fr, &node))) {
      return false;
    }
    if (t) {
      glay__matrix_about(n->matrix.m, t->m, f->x, f->y);
    }
    else {
      n->matrix.m[0] = n->matrix.m[5] = n->matrix.m[10] = n->matrix.m[15] = 1.0;
    }
    n->rect = rect_of(f->x, f->y, f->width, f->height);
    n->flattens = flat;
  }
  if (f->box != NONE && m->boxes[f->box].clips && glay_fragment_part(fr) != GLAY_FRAGMENT_AHEAD) {
    BoxInfo * b = &m->boxes[f->box];
    GLAY_PhysicalRect r;
    const size_t space = node;
    if (!clip_rect(m, f, &r) || !(n = node_put(m, GLAY_PAINT_NODE_CLIP_RECT, node, fr, &node))) {
      return false;
    }
    n->rect = r;
    n->clip_x = n->clip_y = true;
    n->space = space;
    n->grouped = b->unit == UNIT_CONTEXT;
    b->clip_node = b->clip_node ? b->clip_node : node;
  }
  f->node = f->content = node;
  if (f->parent == NONE) {
    GLAY_PhysicalRect area;
    if (page_of(m, &area)) {
      /* What is on a page is cut at its page area. (Its logical sides are its physical ones: page.c.) */
      GLAY_LogicalRect in;
      if (!glay__fragment_content(fr, &in) || !(n = node_put(m, GLAY_PAINT_NODE_CLIP, node, fr, &f->content))) {
        return false;
      }
      n->rect = (GLAY_PhysicalRect){in.offset.inline_offset, in.offset.block_offset, in.size.inline_size, in.size.block_size};
      n->clip_x = n->clip_y = true;
    }
  }
  if (sc) {
    GLAY_Unit width = unit_of(f->width), height = unit_of(f->height);
    GLAY_PhysicalRect r;
    bool clamped = false;
    bool horizontal = glay_flow_inline_is_horizontal(flow);
    memset(&r, 0, sizeof r);
    if (glay_logical_to_physical(flow, width, height, sc->scroll_container ? &sc->scrollport : &sc->clip, &r, &clamped) !=
        GLAY_OK) {
      m->result = GLAY_ERR_INTERNAL;
      glay__error_set(m->error, GLAY_ERR_INTERNAL, "A scrollport does not map to physical", NULL);
      return false;
    }
    if (!(n = node_put(m, sc->scroll_container ? GLAY_PAINT_NODE_SCROLL : GLAY_PAINT_NODE_CLIP, node, fr, &f->content))) {
      return false;
    }
    r.x = glay_unit_add(r.x, unit_of(f->x), &clamped);
    r.y = glay_unit_add(r.y, unit_of(f->y), &clamped);
    n->rect = r;
    if (!sc->scroll_container) {
      bool along = sc->inline_axis == GLAY_OVERFLOW_CLIP, across = sc->block_axis == GLAY_OVERFLOW_CLIP;
      n->clip_x = horizontal ? along : across;
      n->clip_y = horizontal ? across : along;
    }
    else {
      n->clip_x = n->clip_y = true;
    }
  }
  return true;
}

/* Each anchor node's anchor: the chain of the default anchor's first fragment, which may come after the box's. */
static bool anchor_chains(Make * m) {
  Ptrs first = {NULL, 0, 0}; /* each box's first fragment, made at the first anchor node */
  bool ok = true, made = false;
  for (size_t i = 0; ok && i < m->list->node_count; i++) {
    GLAY_PaintNode * n = &m->list->nodes[i];
    if (n->kind != GLAY_PAINT_NODE_ANCHOR) {
      continue;
    }
    for (size_t k = 0; ok && !made && k < m->frag_count; k++) {
      const GLAY_Box * box = glay_fragment_box(m->frags[k].f);
      ok = !box || ptrs_get(&first, box) != NONE || ptrs_put(m, &first, box, k);
    }
    made = true;
    size_t at = ok ? ptrs_get(&first, glay__box_anchor_uses(glay_fragment_box(n->fragment))->standard) : NONE;
    if (at != NONE) {
      n->anchor = m->frags[at].node;
    }
  }
  m->a->free_fn(m->a->ctx, first.slots);
  return ok;
}

/* The fragments sticky positioning shifts in scroll container `f`, noted. */
static bool note_sticky(Make * m, const GLAY_Fragment * f) {
  GLAY_StickyShift * shifts;
  size_t count = 0;
  GLAY_Result r = glay_fragment_sticky_shifts(f, NULL, NULL, 0, &count, m->error);
  if (r != GLAY_OK) {
    m->result = r;
    return false;
  }
  if (!count) {
    return true;
  }
  if (!(shifts = (GLAY_StickyShift *)m->a->calloc_fn(m->a->ctx, count, sizeof *shifts))) {
    m->result = GLAY_ERR_OOM;
    glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    return false;
  }
  r = glay_fragment_sticky_shifts(f, NULL, shifts, count, &count, m->error);
  bool ok = r == GLAY_OK;
  m->result = ok ? m->result : r;
  for (size_t i = 0; ok && i < count; i++) {
    ok = ptrs_put(m, &m->sticky, shifts[i].fragment, i);
  }
  m->a->free_fn(m->a->ctx, shifts);
  return ok;
}

/* The fragments that page `page` itself shifts, noted. (A fragment can be on several pages: what is noted is of the page that is being read.) */
static bool note_held(Make * m, const GLAY_LayoutResult * page) {
  size_t count = 0;
  GLAY_Result r = glay_page_sticky_shifts(page, NULL, 0, &count, m->error);
  if (r == GLAY_OK && count > m->shift_cap) {
    m->a->free_fn(m->a->ctx, m->shifts);
    m->shift_cap = 0;
    if ((m->shifts = (GLAY_StickyShift *)m->a->calloc_fn(m->a->ctx, count, sizeof *m->shifts)) == NULL) {
      r = GLAY_ERR_OOM;
      glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    }
    else {
      m->shift_cap = count;
    }
  }
  if (r != GLAY_OK || (count && (r = glay_page_sticky_shifts(page, m->shifts, m->shift_cap, &count, m->error)) != GLAY_OK)) {
    m->result = r;
    return false;
  }
  m->shift_count = count;
  for (size_t i = 0; i < count; i++) {
    if (!ptrs_put(m, &m->held, m->shifts[i].fragment, i)) {
      return false;
    }
  }
  return true;
}

typedef struct Pending {
  const GLAY_Fragment * f;
  size_t parent;
  double x, y;
  bool fixed;
  const GLAY_UsedEdges * used;
  bool unscrolled; /* glay_fragment_child_unscrolled() */
  bool clamped;    /* glay__fragment_child_clamped() */
  bool again;      /* glay__fragment_child_again() */
  size_t page;
  bool cut;        /* something round it, on its page, clips it */
  const GLAY_Box * within; /* glay__fragment_child_within() */
  bool sliced;     /* glay__fragment_child_sliced() */
} Pending;

/* The chain of a float in a line-clamp container, whose parent is fragment `p`: CSS Overflow 4 clips it to the container's
   block-end content edge, and to no other edge of it. The clip is the container's, so it stands outside what is between
   the two (a transform, say), whose nodes are copied under it. */
static bool clamp_chain(Make * m, size_t p, size_t * out) {
  size_t q = p, count = 0, at, * between = NULL;
  const GMARK_CSS_Flow * flow;
  GLAY_LogicalRect kept;
  GLAY_PhysicalRect r;
  GLAY_PaintNode * n;
  GLAY_Unit edge, far = glay_unit_from_raw((int64_t)CLAMP_FAR * GLAY_UNIT_PER_PX, NULL);
  while (q != NONE && !glay__fragment_clamp_edge(m->frags[q].f, &edge)) {
    q = m->frags[q].parent;
  }
  if (q == NONE) {
    m->result = GLAY_ERR_INTERNAL;
    glay__error_set(m->error, GLAY_ERR_INTERNAL, "A float is clipped by a line clamp and is in none", NULL);
    return false;
  }
  for (at = m->frags[p].content; at != m->frags[q].content; at = m->list->nodes[at].parent) {
    count++;
  }
  if (count && !(between = (size_t *)m->a->calloc_fn(m->a->ctx, count, sizeof *between))) {
    m->result = GLAY_ERR_OOM;
    glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    return false;
  }
  at = m->frags[p].content;
  for (size_t i = count; i-- > 0; at = m->list->nodes[at].parent) {
    between[i] = at;
  }
  flow = glay_fragment_flow(m->frags[q].f);
  kept.offset.inline_offset = glay_unit_zero();
  kept.offset.block_offset = glay_unit_sub(edge, far, NULL);
  kept.size.inline_size = glay_fragment_size(m->frags[q].f).inline_size;
  kept.size.block_size = far;
  bool ok = glay_logical_to_physical(flow, unit_of(m->frags[q].width), unit_of(m->frags[q].height), &kept, &r, NULL) == GLAY_OK;
  if (!ok) {
    m->result = GLAY_ERR_INTERNAL;
    glay__error_set(m->error, GLAY_ERR_INTERNAL, "A line clamp's edge does not map to physical", NULL);
  }
  else if ((ok = (n = node_put(m, GLAY_PAINT_NODE_CLIP, at, m->frags[q].f, out)) != NULL)) {
    n->rect = r;
    n->rect.x = glay_unit_add(r.x, unit_of(m->frags[q].x), NULL);
    n->rect.y = glay_unit_add(r.y, unit_of(m->frags[q].y), NULL);
    n->clip_y = glay_flow_inline_is_horizontal(flow);
    n->clip_x = !n->clip_y;
  }
  for (size_t i = 0; ok && i < count; i++) {
    size_t under = *out;
    if ((ok = (n = node_put(m, GLAY_PAINT_NODE_CLIP, under, NULL, out)) != NULL)) {
      *n = m->list->nodes[between[i]];
      n->parent = under;
    }
  }
  m->a->free_fn(m->a->ctx, between);
  return ok;
}

/* What a page's end sliced goes on whole, and as much higher as was shown: it is painted from its parent's start on, and not over
   what is before that, such as a table's repeated header, with what was on the page before. */
static bool slice_clip(Make * m, size_t p, size_t under, size_t * out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(m->frags[p].f);
  GLAY_LogicalRect kept;
  GLAY_PhysicalRect r;
  GLAY_PaintNode * n;
  kept.offset.inline_offset = glay_unit_zero();
  kept.offset.block_offset = glay_unit_zero();
  kept.size.inline_size = glay_fragment_size(m->frags[p].f).inline_size;
  kept.size.block_size = glay_unit_from_raw((int32_t)CLAMP_FAR * GLAY_UNIT_PER_PX, NULL);
  if (glay_logical_to_physical(flow, unit_of(m->frags[p].width), unit_of(m->frags[p].height), &kept, &r, NULL) != GLAY_OK) {
    m->result = GLAY_ERR_INTERNAL;
    glay__error_set(m->error, GLAY_ERR_INTERNAL, "A slice's edge does not map to physical", NULL);
    return false;
  }
  if (!(n = node_put(m, GLAY_PAINT_NODE_CLIP, under, m->frags[p].f, out))) {
    return false;
  }
  n->rect = r;
  n->rect.x = glay_unit_add(r.x, unit_of(m->frags[p].x), NULL);
  n->rect.y = glay_unit_add(r.y, unit_of(m->frags[p].y), NULL);
  n->clip_y = glay_flow_inline_is_horizontal(flow);
  n->clip_x = !n->clip_y;
  return true;
}

/* Whether fragment `i`, a box's, is a unit's own, that it is painted with: one outside a line, or an atomic inline's in one. */
static bool icb_fragment(const Make * m, const GLAY_Fragment * f) {
  return glay_fragment_box(f) == m->env->root_box;
}

/* The page area on `page`; NULL for one that is left blank. */
static const GLAY_Fragment * area_of(const Make * m, const GLAY_LayoutResult * page) {
  const GLAY_Fragment * f = glay_layout_result_fragment(page);
  const GLAY_Fragment * area = glay_fragment_child_count(f) ? glay_fragment_child(f, 0) : NULL;
  return area && icb_fragment(m, area) ? area : NULL;
}

/* Whether child `k` of `f` is the last line in it. */
static bool last_line(const GLAY_Fragment * f, size_t k) {
  for (size_t i = k + 1; i < glay_fragment_child_count(f); i++) {
    if (!glay_fragment_box(glay_fragment_child(f, i))) {
      return false;
    }
  }
  return true;
}

/* What of the page itself was shown before (Make::slices): each page has the whole of it, so one of them is enough here. */
static bool read_slices(Make * m, const GLAY_Fragment * area) {
  const bool down = gmark_css_flow_axis(glay_fragment_flow(area), true) == GMARK_CSS_AXIS_HORIZONTAL;
  const GLAY_Fragment ** stack = NULL, ** s;
  size_t depth = 0, cap = 0;
  bool ok = false;
  PUSH(m, const GLAY_Fragment *, stack, depth, cap, s);
  if (!s) {
    return false;
  }
  *s = area;
  while (depth) {
    const GLAY_Fragment * f = stack[--depth];
    if (glay__fragment_cuts_pages(f, down)) {
      continue;
    }
    for (size_t k = 0; k < glay_fragment_child_count(f); k++) {
      const GLAY_Fragment * child = glay_fragment_child(f, k);
      if (glay__fragment_child_again(f, k)) {
        const bool line = !glay_fragment_box(child);
        Ptrs * in = line ? &m->line_slices : &m->slices;
        const GLAY_Box * key = glay_fragment_box(line ? f : child);
        if (key && ptrs_get(in, key) == NONE && !ptrs_put(m, in, key, 1)) {
          goto done;
        }
        continue;
      }
      PUSH(m, const GLAY_Fragment *, stack, depth, cap, s);
      if (!s) {
        goto done;
      }
      *s = child;
    }
  }
  ok = true;
done:
  m->a->free_fn(m->a->ctx, stack);
  return ok;
}

/* Whether child `k` of `at`, a fragment of another page, is not on the one listed, or is there by another copy of it. */
static bool elsewhere(const Make * m, const Pending * at, size_t k, bool cut) {
  const GLAY_Box * box = glay_fragment_box(glay_fragment_child(at->f, k));
  if (cut) {
    return false; /* (each of the copies shows what is not cut of it on its page) */
  }
  /* (So it is with a fixed box, which each page has: what "is outside the page area will not print", CSS Positioned Layout 3, 2.1.) */
  return glay__fragment_child_again(at->f, k) ||
      (box ? ptrs_get(&m->slices, box) != NONE : ptrs_get(&m->line_slices, glay_fragment_box(at->f)) != NONE && last_line(at->f, k));
}

static bool own_fragment(const Make * m, size_t i) {
  const PFrag * f = &m->frags[i];
  const BoxInfo * b = &m->boxes[f->box];
  return b->unit != UNIT_NONE && (f->parent == NONE || !m->frags[f->parent].line || b->floats || glay__inline_atomic(m->env->inl, b->box));
}

/* Whether `f`, a fragment that is in no line, is a list item's outside marker's. */
static bool outside_marker(const GLAY_Fragment * f) {
  const GLAY_Box * box = glay_fragment_box(f);
  return box && glay__pseudo_marker(glay_box_pseudo(box));
}

/* The fragments below the root in tree order, each with its place and chains. A suppressed child is not painted. */
static bool read_fragments(Make * m) {
  Pending * stack = NULL, * s;
  size_t depth = 0, cap = 0;
  bool ok = false;
  PUSH(m, Pending, stack, depth, cap, s);
  if (!s) {
    return false;
  }
  *s = (Pending){m->list->root, NONE, 0, 0, false, NULL, false, false, false, m->page, false, NULL, false};
  while (depth) {
    Pending at = stack[--depth];
    size_t i = m->frag_count;
    PFrag * f;
    const GLAY_Box * box = glay_fragment_box(at.f);
    const GMARK_CSS_Flow * flow = glay_fragment_flow(at.f);
    GLAY_LogicalSize size = glay_fragment_size(at.f);
    bool horizontal = glay_flow_inline_is_horizontal(flow);
    if ((uint64_t)i >= m->env->limits->max_fragments) {
      m->result = GLAY_ERR_LIMIT;
      glay__error_set(m->error, GLAY_ERR_LIMIT, "The layout has more fragments than the limit allows", "max_fragments");
      goto done;
    }
    PUSH(m, PFrag, m->frags, m->frag_count, m->frag_cap, f);
    if (!f) {
      goto done;
    }
    memset(f, 0, sizeof *f);
    f->f = at.f;
    f->group = f->around = f->lead = NONE;
    f->parent = at.parent;
    f->used = at.used;
    f->x = at.x;
    f->y = at.y;
    f->width = glay_unit_to_px(horizontal ? size.inline_size : size.block_size);
    f->height = glay_unit_to_px(horizontal ? size.block_size : size.inline_size);
    f->line = !box && at.parent != NONE;
    f->page = at.page;
    f->again = at.again || (at.parent != NONE && m->frags[at.parent].again);
    /* A repeated row in a repeated row group is of that group's copy. */
    f->copy = at.parent == NONE ? 0 : m->frags[at.parent].copy;
    if (glay_fragment_part(at.f) == GLAY_FRAGMENT_REPEATED &&
        (at.parent == NONE || glay_fragment_part(m->frags[at.parent].f) != GLAY_FRAGMENT_REPEATED)) {
      f->copy = ++m->copies;
    }
    m->drawn = m->drawn || glay_fragment_math(at.f);
    if (!scope_of(m, at.parent, box, &f->scope)) {
      goto done;
    }
    f->box = box ? info_of(m, f->scope, box) : NONE;
    if (m->result != GLAY_OK) {
      goto done;
    }
    f->column = NONE;
    if (at.parent != NONE) {
      const GLAY_Box * around = glay_fragment_box(m->frags[at.parent].f);
      f->column = around && (glay__multicol_around(glay__mutable(around)) != around || (m->sheet_count && icb_fragment(m, m->frags[at.parent].f)))
          ? at.parent
          : m->frags[at.parent].column;
    }
    if (f->box != NONE && own_fragment(m, i)) {
      BoxInfo * b = &m->boxes[f->box];
      b->twice = b->twice || (b->own && b->own_page == f->page);
      b->own_page = f->page;
      b->own++;
    }
    if (f->box != NONE && !m->boxes[f->box].first_frag && glay_fragment_part(at.f) != GLAY_FRAGMENT_AHEAD) {
      m->boxes[f->box].first_frag = i + 1;
    }
    GLAY_PhysicalRect page;
    /* (What is fixed to a page and extends outside the page's area "will not print": CSS Positioned Layout 3, 2.1.) */
    size_t under = at.parent == NONE               ? 0
                   : (margin_box(m, box) && !notes_box(m, box)) || (at.unscrolled && !at.fixed) ? m->frags[at.parent].node
                   : at.fixed                      ? (page_of(m, &page) ? m->frags[0].content : 0)
                                                   : m->frags[at.parent].content;
    if (at.within) { /* its containing block's fragment is before it in the same one: what is done to what is in that is done to it */
      size_t p = i;
      while (--p > at.parent && glay_fragment_box(m->frags[p].f) != at.within) {
      }
      if (p > at.parent) {
        under = m->frags[p].content;
      }
      else if (glay__box_table(at.within)->part != GLAY_TABLE_BOX_NONE) {
        /* A row or a row group has no fragment past its own end, as a block has, though what it contains goes on: that is drawn
           through the part's first, as Chromium transforms it. */
        const size_t part = info_of(m, f->scope, at.within);
        under = part != NONE && m->boxes[part].first_frag ? m->frags[m->boxes[part].first_frag - 1].content : under;
      }
    }
    if ((at.clamped && !clamp_chain(m, at.parent, &under)) || (at.sliced && !slice_clip(m, at.parent, under, &under))) {
      goto done;
    }
    if (f->box != NONE && m->boxes[f->box].clip_above != NONE &&
        glay__box_position(m->env->props, box) == GLAY_POSITION_FIXED) {
      size_t p = at.fixed ? NONE : at.parent;
      while (p != NONE && m->frags[p].box == NONE) {
        p = m->frags[p].parent;
      }
      if (!fixed_chain(m, f->box, p == NONE ? NONE : m->frags[p].box, &under)) {
        goto done;
      }
    }
    if (!chain(m, i, under) || m->result != GLAY_OK) {
      goto done;
    }
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(at.f);
    if (sc && sc->scroll_container && !note_sticky(m, at.f)) {
      goto done;
    }
    if ((!i && !m->sheet_count) || (at.parent == 0 && m->sheet_count && at.f == area_of(m, m->pages[at.page]))) {
      if (!note_held(m, m->pages[i ? at.page : m->index])) {
        goto done;
      }
    }
    const bool cut = at.cut || (m->sheet_count && glay__fragment_cuts_pages(at.f, m->down));
    /* An outside marker is a list item's last fragment, and its content is painted over it: it is read first (the last pushed). */
    const size_t children = glay_fragment_child_count(at.f);
    const size_t marker = !f->line && children && outside_marker(glay_fragment_child(at.f, children - 1)) ? children - 1 : NONE;
    for (size_t n = children + (marker != NONE); n-- > 0;) {
      const size_t k = marker == NONE ? n : n ? n - 1 : marker;
      double x = 0, y = 0;
      if (n && k == marker) {
        continue;
      }
      if ((!i && m->sheet_count && icb_fragment(m, glay_fragment_child(at.f, k))) || (at.page != m->page && elsewhere(m, &at, k, cut))) {
        continue; /* (its page area is among the sheets) */
      }
      if (glay_fragment_child_suppressed(at.f, k) ||
          (f->line && glay__inline_atomic_hidden(at.f, glay_fragment_box(glay_fragment_child(at.f, k))))) {
        continue;
      }
      glay__fragment_child_origin(at.f, k, &x, &y);
      PUSH(m, Pending, stack, depth, cap, s);
      if (!s) {
        goto done;
      }
      *s = (Pending){glay_fragment_child(at.f, k), i, at.x + x, at.y + y, glay_fragment_child_fixed(at.f, k), glay__fragment_child_used(at.f, k),
          glay_fragment_child_unscrolled(at.f, k), glay__fragment_child_clamped(at.f, k),
          glay__fragment_child_again(at.f, k), at.page, cut, glay__fragment_child_within(at.f, k), glay__fragment_child_sliced(at.f, k)};
    }
    for (size_t k = i ? 0 : m->sheet_count; k-- > 0;) {
      const Sheet * on = &m->sheets[k];
      PUSH(m, Pending, stack, depth, cap, s);
      if (!s) {
        goto done;
      }
      *s = (Pending){on->area, 0, on->x, on->y, false, NULL, false, false, false, on->page, false, NULL, false};
    }
  }
  ok = true;
done:
  m->a->free_fn(m->a->ctx, stack);
  return ok;
}

/* ---- the pieces ---- */

/* The unit that unit `i` is painted in; NONE for the root element, a box of the top layer and what is in none. */
static size_t host_of(Make * m, size_t i) {
  if (i == m->root_box || glay__box_top(m->boxes[i].box)) {
    return NONE;
  }
  const size_t above = info_above(m, i); /* (it may move the boxes) */
  return above == NONE ? NONE : m->boxes[above].owner;
}

/* Whether unit `i` is painted fragment by fragment. */
/* A list of pages has a box's fragment here and what of the one before reaches this far. Both pinned browsers draw one group of the two for
   `mix-blend-mode`, so a box with that alone is divided only between the fragmentainers of one page. */
static bool divided(const Make * m, size_t i) {
  const BoxInfo * b = &m->boxes[i];
  return b->whole && ((b->blends ? b->twice : b->own > 1) || b->parts > 1);
}

/* BoxInfo::split of unit `i`. (The units round it are asked first, nearly always: this is a step or two.) */
static size_t split_of(Make * m, size_t i) {
  size_t found = NONE;
  for (size_t u = i; u != NONE; u = host_of(m, u)) {
    if (m->boxes[u].split != UNKNOWN || divided(m, u)) {
      found = divided(m, u) ? u : m->boxes[u].split;
      break;
    }
  }
  return m->boxes[i].split = found;
}

static size_t piece_put(Make * m, size_t unit, size_t frag, size_t in, size_t host) {
  const size_t at = m->piece_count;
  Piece * p;
  PUSH(m, Piece, m->pieces, m->piece_count, m->piece_cap, p);
  if (!p) {
    return NONE;
  }
  BoxInfo * b = &m->boxes[unit];
  *p = (Piece){unit, frag, in, unit, host, b->unit == UNIT_CONTEXT ? at : host == NONE ? NONE : m->pieces[host].context, NONE, 0, 0, 0, 0, false};
  if (b->first_piece == NONE) {
    b->first_piece = at;
  }
  else {
    m->pieces[b->last_piece].next = at;
  }
  b->last_piece = b->at_piece = at;
  return at;
}

/* The piece of `unit`, which is not divided, in piece `in` of the divided context or the first line's group round it; NONE when there is none yet. They are asked for
   in the order they were made in, or nearly, so the search goes on from the last one found. */
static size_t piece_get(Make * m, size_t unit, size_t in) {
  BoxInfo * b = &m->boxes[unit];
  size_t at = b->at_piece;
  while (at != NONE && m->pieces[at].in != in) {
    at = m->pieces[at].next == NONE ? b->first_piece : m->pieces[at].next;
    if (at == b->at_piece) {
      return NONE;
    }
  }
  return at == NONE ? NONE : (b->at_piece = at);
}

/* The same, made where there is none yet, and those of the units round it that it is in with it. */
static size_t piece_at(Make * m, size_t unit, size_t in) {
  size_t host = NONE;
  m->chain_count = 0;
  for (size_t u = unit; u != NONE; u = host_of(m, u)) {
    size_t * c;
    host = in != NONE && m->pieces[in].as == u ? in : piece_get(m, u, in);
    if (host != NONE) {
      break;
    }
    PUSH(m, size_t, m->chain, m->chain_count, m->chain_cap, c);
    if (!c) {
      return NONE;
    }
    *c = u;
  }
  while (m->result == GLAY_OK && m->chain_count) {
    host = piece_put(m, m->chain[--m->chain_count], NONE, in, host);
  }
  return m->result == GLAY_OK ? host : NONE;
}

static int by_side(const void * a, const void * b) {
  const Side * x = (const Side *)a, * y = (const Side *)b;
  return x->unit != y->unit ? (x->unit > y->unit) - (x->unit < y->unit)
         : x->at != y->at   ? (x->at > y->at) - (x->at < y->at)
                            : (x->piece > y->piece) - (x->piece < y->piece);
}

/* The first Side of `unit` at `at`; the number of them all where there is none. */
static size_t side_at(const Make * m, size_t unit, size_t at) {
  size_t low = 0, high = m->side_count;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    const Side * s = &m->sides[mid];
    if (s->unit < unit || (s->unit == unit && s->at < at)) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  return low < m->side_count && m->sides[low].unit == unit && m->sides[low].at == at ? low : m->side_count;
}

/* How far a point is from fragment `i`, squared: 0 in it. */
static double far_from(const Make * m, size_t i, double x, double y) {
  const PFrag * f = &m->frags[i];
  const double dx = x < f->x ? f->x - x : x > f->x + f->width ? x - f->x - f->width : 0;
  const double dy = y < f->y ? f->y - y : y > f->y + f->height ? y - f->y - f->height : 0;
  return dx * dx + dy * dy;
}

/* Of the Sides from `k` on that a cut box has on one line, more than one where text of the other direction parts it, the one that the
   fragment `lead` on the line is in, or, for NONE, the text round the point. */
static size_t stretch_at(const Make * m, size_t k, size_t lead, double x, double y) {
  const Side * s = &m->sides[k];
  size_t best = k;
  double least = 0;
  if (lead != NONE) {
    x = m->frags[lead].x + m->frags[lead].width / 2;
    y = m->frags[lead].y + m->frags[lead].height / 2;
  }
  for (size_t i = k; i < m->side_count && m->sides[i].unit == s->unit && m->sides[i].at == s->at; i++) {
    const double far = far_from(m, m->sides[i].frag, x, y);
    if (m->sides[i].frag == lead) {
      return i;
    }
    if (i == k || far < least) {
      best = i;
      least = far;
    }
  }
  return best;
}

/* The piece of the divided context `split` that fragment `i`, or something in it round the point, is painted in: that of the context's
   fragment in the same fragmentainer, of which a box has one at the most, or in one round that; or, of an inline box that is cut, on the
   same line, or in the same block that broke it. The context's first for what is in none of those: a box that one outside
   the columns contains. */
static size_t piece_beside(const Make * m, size_t split, size_t i, double x, double y) {
  if (m->boxes[split].cut) {
    const PFrag * f = &m->frags[i];
    size_t lead = f->sides ? NONE : f->lead;
    for (size_t at = f->sides ? i : f->around; at != NONE; lead = m->frags[at].lead, at = m->frags[at].around) {
      const size_t k = side_at(m, split, at);
      if (k != m->side_count) {
        return m->sides[stretch_at(m, k, lead, x, y)].piece;
      }
    }
    return m->boxes[split].first_piece;
  }
  for (size_t at = m->frags[i].column; at != NONE; at = m->frags[at].column) {
    const size_t k = side_at(m, split, at);
    if (k != m->side_count) {
      return m->sides[k].piece;
    }
  }
  return m->boxes[split].first_piece;
}

/* The piece of `unit` that fragment `i`, or something in it round the point, is painted in, where the innermost first line's group round that
   is `group`; NONE with a failure. */
static size_t piece_within(Make * m, size_t unit, size_t i, size_t group, double x, double y) {
  const size_t split = split_of(m, unit);
  if (m->result != GLAY_OK) {
    return NONE;
  }
  size_t in = split == NONE ? NONE : piece_beside(m, split, i, x, y);
  /* The divided context is in the group, and not the group in it, where its fragment is. */
  if (group != NONE && (in == NONE || m->frags[m->pieces[in].frag].group != group)) {
    in = m->groups[group].piece;
  }
  else if (split == unit) {
    return in;
  }
  return piece_at(m, unit, in);
}

static size_t piece_of(Make * m, size_t unit, size_t i, double x, double y) {
  return piece_within(m, unit, i, m->frags[i].group, x, y);
}

/* The nearest box round line `i`: the block container's it is in; NONE for none. */
static size_t line_container(const Make * m, size_t i) {
  size_t of = m->frags[i].parent;
  while (of != NONE && m->frags[of].box == NONE) {
    of = m->frags[of].parent;
  }
  return of == NONE ? NONE : m->frags[of].box;
}

/* `i`, a group's line or a Side's `at`, or the same in the place `copy`, where a repeated header shows it over again. */
static size_t in_copy(const Make * m, size_t i, size_t copy) {
  const GLAY_Fragment * f = m->frags[i].f;
  if (m->frags[i].copy != copy) {
    for (size_t k = 0; k < m->group_count; k++) {
      if (m->frags[m->groups[k].frag].f == f && m->frags[m->groups[k].frag].copy == copy) {
        return m->groups[k].frag;
      }
    }
    for (size_t k = 0; k < m->side_count; k++) {
      if (m->frags[m->sides[k].at].f == f && m->frags[m->sides[k].at].copy == copy) {
        return m->sides[k].at;
      }
    }
  }
  return i;
}

/* The nearest place at or above fragment `i` that is in a group, or for `sides` is a cut box's Side::at; NONE for none. A box out
   of the flow is not where its fragment is, in its containing block, but in the place the box is taken from. */
static size_t place_in_flow(Make * m, size_t i, bool sides) {
  const size_t copy = m->frags[i].copy;
  while (i != NONE) {
    const PFrag * f = &m->frags[i];
    if (sides ? f->sides : f->line && f->group != NONE) {
      return in_copy(m, i, copy);
    }
    if (f->box == NONE || !glay__box_out_of_flow(m->boxes[f->box].box)) {
      i = f->parent;
      continue;
    }
    /* The line its box is in the text of, or the nearest box round that which is no inline box, one of those being on several lines. */
    const size_t self = f->box;
    i = NONE;
    for (size_t u = self; u != NONE && i == NONE && !glay__box_top(m->boxes[u].box); u = info_above(m, u)) {
      const BoxInfo * b = &m->boxes[u];
      if (b->flow_line) {
        i = b->flow_line - 1;
      }
      else if (u != self && b->first_frag && glay_box_mode(b->box) != &m->env->inl->inline_mode) {
        i = b->first_frag - 1;
      }
    }
  }
  return NONE;
}

/* The first lines whose `::first-line` has an effect. */
static bool read_line_groups(Make * m) {
  for (size_t i = 0; i < m->frag_count; i++) {
    LineGroup * g;
    BoxInfo * b;
    if (!m->frags[i].line || !glay__inline_first_line(m->frags[i].f)) {
      continue;
    }
    const size_t in = line_container(m, i);
    const GMARK_CSS_Computed_Style * style = in == NONE ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_first_line_style(m->boxes[in].box);
    if (!style || !see_through(m->env->props, style)) {
      continue;
    }
    const size_t unit = m->box_count;
    PUSH(m, BoxInfo, m->boxes, m->box_count, m->box_cap, b);
    if (!b) {
      return false;
    }
    const BoxInfo * of = &m->boxes[in];
    memset(b, 0, sizeof *b);
    b->box = of->box;
    b->scope = of->scope;
    b->tree = of->tree;
    b->rank = of->rank;
    b->place = of->place;
    b->rc = of->rc;
    b->owner = b->context = unit;
    b->unit = UNIT_CONTEXT;
    b->line = true;
    b->split = b->clip_above = b->ord_first = b->ord_next = b->first_piece = b->last_piece = b->at_piece = NONE;
    PUSH(m, LineGroup, m->groups, m->group_count, m->group_cap, g);
    if (!g) {
      return false;
    }
    *g = (LineGroup){i, NONE, unit, NONE};
    m->frags[i].group = m->group_count - 1;
  }
  return true;
}

static bool side_put(Make * m, size_t unit, size_t at, size_t frag) {
  Side * s;
  PUSH(m, Side, m->sides, m->side_count, m->side_cap, s);
  if (!s) {
    return false;
  }
  *s = (Side){unit, at, frag, NONE};
  m->boxes[unit].parts++;
  return true;
}

/* The parts of the inline boxes that are cut: those on lines, and the blocks that broke them (CSS 2, 9.2.1.1, has a property of the inline
   box affect such a block too). One in a single part is a group like any other. */
static bool read_cuts(Make * m) {
  size_t kept = 0;
  bool any = false;
  for (size_t i = 0; i < m->box_count && !any; i++) {
    any = m->boxes[i].cut;
  }
  for (size_t i = 0; i < m->frag_count && any; i++) {
    const PFrag * f = &m->frags[i];
    if (f->box == NONE || f->parent == NONE) {
      continue;
    }
    if (m->frags[f->parent].line) {
      if (m->boxes[f->box].cut && !side_put(m, f->box, f->parent, i)) {
        return false;
      }
      continue;
    }
    if (glay__box_out_of_flow(m->boxes[f->box].box)) {
      continue;
    }
    const size_t parent = m->frags[f->parent].box;
    for (size_t u = info_above(m, m->frags[i].box);
         u != NONE && u != parent && (!m->boxes[u].styled || glay_box_mode(m->boxes[u].box) == &m->env->inl->inline_mode); u = info_above(m, u)) {
      if (m->boxes[u].cut && !side_put(m, u, i, i)) {
        return false;
      }
    }
  }
  for (size_t k = 0; k < m->side_count; k++) {
    if (divided(m, m->sides[k].unit)) {
      m->frags[m->sides[k].at].sides = true;
      m->sides[kept++] = m->sides[k];
    }
  }
  m->side_count = kept;
  return m->result == GLAY_OK;
}

/* What each fragment is in of the groups of first lines and of the parts of inline boxes that are cut. */
static bool read_places(Make * m) {
  if (!m->group_count && !m->side_count) {
    return true;
  }
  for (size_t i = 0; i < m->frag_count; i++) {
    size_t at = 0;
    if (!m->frags[i].line || (m->frags[i].group == NONE && !m->frags[i].sides)) {
      continue;
    }
    for (const GLAY_Box * o; (o = glay__inline_line_out_of_flow(m->frags[i].f, &at)) != NULL;) {
      const size_t k = info_of(m, m->frags[i].scope, o);
      if (m->result != GLAY_OK) {
        return false;
      }
      if (k != NONE && m->boxes[k].box == o) {
        m->boxes[k].flow_line = i + 1;
      }
    }
  }
  for (size_t i = 0; i < m->frag_count; i++) {
    const size_t parent = m->frags[i].parent;
    if (m->frags[i].box != NONE && glay__box_out_of_flow(m->boxes[m->frags[i].box].box)) {
      const size_t line = place_in_flow(m, i, false), side = place_in_flow(m, i, true);
      m->frags[i].group = line == NONE ? NONE : m->frags[line].group;
      m->frags[i].around = side;
      m->frags[i].lead = i;
    }
    else {
      const size_t above = parent == NONE ? NONE : m->frags[parent].group;
      const bool own = m->frags[i].line && m->frags[i].group != NONE;
      if (own) {
        m->groups[m->frags[i].group].outer = above;
      }
      else {
        m->frags[i].group = above;
      }
      if (parent != NONE) {
        m->frags[i].around = m->frags[parent].sides ? parent : m->frags[parent].around;
        m->frags[i].lead = m->frags[parent].sides ? i : m->frags[parent].lead;
      }
    }
    if (m->result != GLAY_OK) {
      return false;
    }
  }
  return true;
}

/* The pieces of the divided contexts, one for each of their fragments, those of the first lines' groups, and then the pieces those are
   painted in. */
static bool read_pieces(Make * m) {
  if (!read_line_groups(m) || !read_cuts(m) || !read_places(m)) {
    return false;
  }
  for (size_t k = 0; k < m->side_count; k++) {
    if ((m->sides[k].piece = piece_put(m, m->sides[k].unit, m->sides[k].frag, NONE, NONE)) == NONE) {
      return false;
    }
  }
  for (size_t i = 0; i < m->frag_count; i++) {
    const PFrag * f = &m->frags[i];
    Side * s;
    if (f->box == NONE || !divided(m, f->box) || !own_fragment(m, i)) {
      continue;
    }
    const size_t piece = piece_put(m, f->box, i, NONE, NONE);
    if (piece == NONE) {
      return false;
    }
    PUSH(m, Side, m->sides, m->side_count, m->side_cap, s);
    if (!s) {
      return false;
    }
    *s = (Side){f->box, f->column, i, piece};
  }
  if (m->side_count) {
    qsort(m->sides, m->side_count, sizeof *m->sides, by_side);
  }
  for (size_t k = 0; k < m->group_count; k++) {
    LineGroup * g = &m->groups[k];
    if ((g->piece = piece_put(m, g->unit, g->frag, NONE, NONE)) == NONE) {
      return false;
    }
    m->pieces[g->piece].as = m->boxes[line_container(m, g->frag)].owner;
  }
  for (size_t k = 0, n = m->piece_count; k < n; k++) {
    const Piece * p = &m->pieces[k];
    const size_t frag = p->frag, group = p->as != p->unit ? m->groups[m->frags[frag].group].outer : m->frags[frag].group;
    const size_t host = p->as != p->unit ? p->as : host_of(m, p->unit);
    const size_t in = host == NONE ? NONE : piece_within(m, host, frag, group, m->frags[frag].x + m->frags[frag].width / 2, m->frags[frag].y + m->frags[frag].height / 2);
    if (m->result != GLAY_OK) {
      return false;
    }
    m->pieces[k].host = in;
  }
  return m->result == GLAY_OK;
}

/* ---- the entries ---- */

static bool entry(Make * m, size_t unit, GLAY_PaintPhase phase, EntryKind kind, size_t carrier, size_t order, size_t frag,
    size_t box, size_t node, double x, double y, double width, double height) {
  Entry * e;
  const size_t seq = m->entry_count, piece = piece_of(m, unit, frag, x + width / 2, y + height / 2);
  if (piece == NONE) {
    return false;
  }
  PUSH(m, Entry, m->entries, m->entry_count, m->entry_cap, e);
  if (!e) {
    return false;
  }
  *e = (Entry){piece, (uint8_t)phase, (uint8_t)kind, carrier, false, order, false, seq, frag, box, NULL, NONE, node, 0, 0, x, y, width, height};
  return true;
}

/* The rules in the gaps of fragment `i`, right after its decorations: they are drawn in its content's chain. */
static bool gap_entry(Make * m, size_t unit, GLAY_PaintPhase phase, size_t carrier, size_t order, size_t i) {
  const PFrag * f = &m->frags[i];
  return !glay_fragment_gaps(f->f) ||
         entry(m, unit, phase, ENTRY_GAPS, carrier, order, i, f->box, f->content, f->x, f->y, f->width, f->height);
}

/* The items the mode of fragment `i` draws of its own, after all that is in the fragment: the last fragment below it orders
   them. */
static bool mode_entries(Make * m, size_t i) {
  const PFrag * f = &m->frags[i];
  const GLAY_FragmentMath * math = glay_fragment_math(f->f);
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f->f);
  GLAY_Unit width = unit_of(f->width), height = unit_of(f->height);
  if (!math) {
    return true;
  }
  for (size_t k = 0; k < math->count; k++) {
    GLAY_PhysicalRect r;
    if (glay_logical_to_physical(flow, width, height, &math->items[k].rect, &r, NULL) != GLAY_OK) {
      m->result = GLAY_ERR_INTERNAL;
      glay__error_set(m->error, GLAY_ERR_INTERNAL, "A graphical item does not map to physical", NULL);
      return false;
    }
    if (!entry(m, m->boxes[f->box].owner, GLAY_PAINT_PHASE_CONTENT, ENTRY_MODE, f->last, f->box, i, f->box, f->content,
            f->x + glay_unit_to_px(r.x), f->y + glay_unit_to_px(r.y), glay_unit_to_px(r.width),
            glay_unit_to_px(r.height))) {
      return false;
    }
    m->entries[m->entry_count - 1].after = true;
    m->entries[m->entry_count - 1].annotation = k;
  }
  return true;
}

/* An entry of fragment `i`, a box's. */
static bool own_entry(Make * m, size_t unit, GLAY_PaintPhase phase, EntryKind kind, size_t carrier, size_t order, size_t i) {
  const PFrag * f = &m->frags[i];
  return entry(m, unit, phase, kind, carrier, order, i, f->box, f->node, f->x, f->y, f->width, f->height);
}

/* Whether `box` is a table's grid whose wrapper holds captions as well. */
static bool captioned_grid(const GLAY_Box * box) {
  return glay__box_table(box)->part == GLAY_TABLE_BOX_GRID && glay_box_next_sibling(box);
}

/* What is under the content of fragment `i`, a box's: its decorations, the rules in its gaps, and the borders of a frameset's
   frames, where it has a space to draw one in. */
static bool under_entries(Make * m, size_t unit, GLAY_PaintPhase phase, size_t carrier, size_t order, size_t i) {
  const GLAY_FragmentFrameset * g = glay_fragment_frameset(m->frags[i].f);
  const BoxInfo b = m->boxes[m->frags[i].box]; /* (a copy: putting an entry may move the boxes) */
  const GLAY_TableBoxPart part = glay__box_table(b.box)->part;
  const bool layer = part >= GLAY_TABLE_BOX_ROW_GROUP && part <= GLAY_TABLE_BOX_COLUMN && part != GLAY_TABLE_BOX_CELL;
  /* (A table's background and borders are its grid's, which is in the wrapper.) */
  if ((b.styled && part == GLAY_TABLE_BOX_WRAPPER && glay_box_first_child(b.box) && captioned_grid(glay_box_first_child(b.box)) &&
          !own_entry(m, unit, phase, ENTRY_TABLE_OUTLINE, carrier, order, i)) ||
      (b.styled && part != GLAY_TABLE_BOX_WRAPPER &&
          !own_entry(m, unit, phase, layer ? ENTRY_TABLE_PART : ENTRY_DECORATIONS, carrier, order, i)) ||
      !gap_entry(m, unit, phase, carrier, order, i)) {
    return false;
  }
  /* The collapsed borders of a table go over the backgrounds of its parts, and over the blocks in it (csswg-drafts 11570: all
     browsers but for Firefox where the table is a stacking context). */
  const GLAY_FragmentTable * t = glay_fragment_table(m->frags[i].f);
  if (t && t->border_count) {
    const size_t wrapper = info_of(m, b.scope, glay_box_parent(b.box));
    if (!own_entry(m, unit, GLAY_PAINT_PHASE_BLOCKS, ENTRY_TABLE, i, order, i)) {
      return false;
    }
    if (wrapper != NONE) {
      m->entries[m->entry_count - 1].order = wrapper;
      m->entries[m->entry_count - 1].ends = true;
    }
  }
  return !g || glay_unit_cmp(g->border_width, glay_unit_zero()) <= 0 || (g->column_count < 2 && g->row_count < 2) ||
         own_entry(m, unit, phase, ENTRY_FRAMES, carrier, order, i);
}

/* Whether `box` is a part of the table whose wrapper is `unit`: painted with the unit's own background, under all that has a
   negative `z-index` in it (CSS Positioned Layout 4, "paint a stacking context", step 4: a table's decorations are its parts'). */
static bool part_of(const Make * m, const GLAY_Box * box, size_t unit) {
  if (glay__box_roots(m->boxes[unit].box)) {
    return glay_box_parent(box) == m->boxes[unit].box; /* the boxes of the root element are what its stacking context begins with */
  }
  if (glay__box_table(m->boxes[unit].box)->part != GLAY_TABLE_BOX_WRAPPER) {
    return false;
  }
  while (box && glay__box_table(box)->part >= GLAY_TABLE_BOX_GRID && glay__box_table(box)->part <= GLAY_TABLE_BOX_COLUMN) {
    box = glay_box_parent(box);
  }
  return box == m->boxes[unit].box;
}

/* The entries of box fragment `i`. */
static bool box_entries(Make * m, size_t i) {
  const PFrag * f = &m->frags[i];
  const PFrag * parent = &m->frags[f->parent];
  size_t self = f->box;
  if (glay_fragment_part(f->f) == GLAY_FRAGMENT_AHEAD) {
    return true;
  }
  size_t above = info_above(m, self); /* (it may move the boxes) */
  const BoxInfo b = m->boxes[self]; /* (a copy: putting an entry may move the boxes) */
  size_t host = above != NONE ? m->boxes[above].owner : b.owner;
  bool in_line = parent->line;
  if (own_fragment(m, i)) {
    if (!under_entries(m, self, GLAY_PAINT_PHASE_ROOT, i, self, i)) {
      return false;
    }
    if (b.replaced && !own_entry(m, self, GLAY_PAINT_PHASE_CONTENT, ENTRY_CONTENT, i, self, i)) {
      return false;
    }
    if (b.unit != UNIT_ATOMIC || (!b.floats && !in_line && !b.item)) {
      return true;
    }
    /* (Items go by their order in all of the container, which where they lie in its fragments may not be.) */
    const size_t carrier = b.floats ? i : b.item && parent->box != NONE ? m->boxes[parent->box].first_frag - 1 : f->parent;
    const size_t piece = piece_of(m, self, i, f->x + f->width / 2, f->y + f->height / 2);
    if (piece == NONE || !entry(m, host, b.floats ? GLAY_PAINT_PHASE_FLOATS : GLAY_PAINT_PHASE_CONTENT, ENTRY_UNIT, carrier, self, i, self, f->node,
                             f->x, f->y, f->width, f->height)) {
      return false;
    }
    m->entries[m->entry_count - 1].child = piece;
    return true;
  }
  size_t unit = b.owner;
  if (in_line) {
    /* In its line, in tree order with the text round it. */
    if (!under_entries(m, unit, GLAY_PAINT_PHASE_CONTENT, f->parent, self, i)) {
      return false;
    }
    return !b.replaced || own_entry(m, unit, GLAY_PAINT_PHASE_CONTENT, ENTRY_CONTENT, f->parent, self, i);
  }
  if (!under_entries(m, unit, part_of(m, b.box, unit) ? GLAY_PAINT_PHASE_ROOT : GLAY_PAINT_PHASE_BLOCKS, i, self, i)) {
    return false;
  }
  return !b.replaced || own_entry(m, unit, GLAY_PAINT_PHASE_CONTENT, ENTRY_CONTENT, i, self, i);
}

/* A line's text entries (glay__inline_text_runs()). */
typedef struct LineText {
  Make * m;
  size_t line;
  bool ok;
  bool any; /* the line has text */
} LineText;

/* The chain text of box `self` on line `i` is drawn through: that of the nearest inline box round it that has a fragment
   on the line (a sticky one moves its text with it). */
static size_t text_node(Make * m, size_t i, size_t self) {
  for (size_t at = self; at != NONE; at = info_above(m, at)) {
    if (m->boxes[at].line_stamp == i + 1) {
      return m->boxes[at].line_node;
    }
    if (at == m->frags[i].box) {
      break;
    }
  }
  return m->frags[i].content;
}

static void text_entry(void * ctx, const GLAY_Box * box, double x, double y, double width, double height) {
  LineText * t = (LineText *)ctx;
  Make * m = t->m;
  const PFrag * line = &m->frags[t->line];
  size_t self = info_of(m, line->scope, box), node;
  if (!t->ok || self == NONE) {
    return;
  }
  t->any = true;
  node = text_node(m, t->line, self);
  t->ok = entry(m, m->boxes[self].owner, GLAY_PAINT_PHASE_CONTENT, ENTRY_TEXT, t->line, self, t->line, self, node,
      line->x + x, line->y + y, width, height);
  if (t->ok) {
    m->entries[m->entry_count - 1].text = box;
  }
}

/* The text of the ruby annotations of line `i`, each run of it its box's as the line's own text is: in tree order, so after the text of its
   base and before what follows the annotation (CSS Positioned Layout 4, "Painting order", paints a line's boxes and text in tree
   order; CSS Ruby 1 says no other), and with the box that is positioned or makes a stacking context round it. */
static bool annotation_entries(Make * m, size_t i) {
  const PFrag * line = &m->frags[i];
  GLAY_InlineLineView lv;
  if (!glay__inline_line_view(line->f, &lv)) {
    return true;
  }
  for (size_t k = 0; k < lv.line->annotation_count; k++) {
    GLAY_InlineAnnotationView v;
    if (!glay__inline_annotation_view(line->f, k, &v)) {
      continue;
    }
    for (size_t j = 0; j < v.run_count; j++) {
      GLAY_InlineAnnotationRunView a;
      size_t self;
      if (!glay__inline_annotation_run_view(line->f, k, j, &a) || !a.run.run->glyph_count || a.run.run->object || !a.run.box ||
          (self = info_of(m, line->scope, a.run.box)) == NONE) {
        continue;
      }
      if (!entry(m, m->boxes[self].owner, GLAY_PAINT_PHASE_CONTENT, ENTRY_ANNOTATION, i, self, i, self, text_node(m, i, self),
              line->x + a.run.x + a.run.dx, line->y + a.run.y + a.run.dy, a.run.width, a.run.height)) {
        return false;
      }
      m->entries[m->entry_count - 1].text = a.run.box;
      m->entries[m->entry_count - 1].annotation = k;
      m->entries[m->entry_count - 1].run = j;
    }
  }
  return true;
}

/* The box a `::first-line` makes round the content of line `i`: first on its line, with the place of the block container the line
   is in. */
static bool first_line_entry(Make * m, size_t i) {
  const PFrag * line = &m->frags[i];
  double x, y, width, height;
  size_t in;
  if (!glay__inline_first_line_box(line->f, &x, &y, &width, &height)) {
    return true;
  }
  in = line_container(m, i);
  /* Where it is a stacking context, it is that one's own background, under what has a negative `z-index`. */
  const bool own = line->group != NONE && m->groups[line->group].frag == i;
  return in == NONE ||
         entry(m, m->boxes[in].owner, own ? GLAY_PAINT_PHASE_ROOT : GLAY_PAINT_PHASE_CONTENT, ENTRY_FIRST_LINE, i, in, i, in, line->content, line->x + x, line->y + y, width, height);
}

static bool read_entries(Make * m) {
  /* The fragments are in tree order, so one pass from the end finds the last below each. */
  for (size_t i = m->drawn ? m->frag_count : 0; i-- > 0;) {
    PFrag * f = &m->frags[i];
    f->last = f->last > i ? f->last : i;
    if (f->parent != NONE && m->frags[f->parent].last < f->last) {
      m->frags[f->parent].last = f->last;
    }
  }
  /* Each box's fragments; then each line's text, which is drawn through the chains its inline boxes have on it. */
  for (size_t i = 1; i < m->frag_count; i++) {
    if (m->frags[i].box != NONE && (!box_entries(m, i) || !mode_entries(m, i))) {
      return false;
    }
  }
  if (m->frags[0].box != NONE && m->root_box == m->frags[0].box) {
    /* An embedded layout's root fragment is the root element's. */
    if (!own_entry(m, m->root_box, GLAY_PAINT_PHASE_ROOT, ENTRY_DECORATIONS, 0, m->root_box, 0) ||
        !gap_entry(m, m->root_box, GLAY_PAINT_PHASE_ROOT, 0, m->root_box, 0) || !mode_entries(m, 0)) {
      return false;
    }
  }
  /* A line's children follow it, before the next line: stamp them, then read its text. */
  for (size_t i = 0; i < m->frag_count; i++) {
    LineText t = {m, i, true, false};
    if (!m->frags[i].line) {
      continue;
    }
    for (size_t k = i + 1; k < m->frag_count && m->frags[k].parent >= i && m->frags[k].parent != NONE; k++) {
      if (m->frags[k].parent == i && m->frags[k].box != NONE) {
        BoxInfo * b = &m->boxes[m->frags[k].box];
        b->line_stamp = i + 1;
        b->line_node = m->frags[k].content;
      }
    }
    if (!first_line_entry(m, i)) {
      return false;
    }
    glay__inline_text_runs(m->frags[i].f, text_entry, &t);
    if (t.ok && !t.any && glay__inline_line_marked(m->frags[i].f)) {
      /* No text to draw the line's marks with: they are their block's own item. */
      const size_t self = line_container(m, i);
      if (self != NONE) {
        t.ok = entry(m, m->boxes[self].owner, GLAY_PAINT_PHASE_CONTENT, ENTRY_TEXT, i, self, i, self, m->frags[i].content,
            m->frags[i].x, m->frags[i].y, m->frags[i].width, m->frags[i].height);
      }
    }
    if (!t.ok || !annotation_entries(m, i)) {
      return false;
    }
  }
  return m->result == GLAY_OK;
}

static int by_entry(const void * a, const void * b) {
  const Entry * x = (const Entry *)a, * y = (const Entry *)b;
#define BY(field) \
  if (x->field != y->field) { \
    return x->field < y->field ? -1 : 1; \
  }
  BY(piece)
  BY(phase)
  if (x->phase == GLAY_PAINT_PHASE_CONTENT) {
    BY(carrier)
    BY(after)
  }
  BY(order)
  /* A box that holds its text itself, a ::first-letter's, is drawn under it: the text's fragment is the line, which is before the
     box's. */
  if ((x->kind == ENTRY_TEXT) != (y->kind == ENTRY_TEXT)) {
    return x->kind == ENTRY_TEXT ? 1 : -1;
  }
  BY(frag)
  BY(seq)
  return 0;
}

static int by_child(const void * a, const void * b) {
  const Child * x = (const Child *)a, * y = (const Child *)b;
  BY(context)
  BY(layer)
  BY(z)
  BY(rank)
  BY(line)
  BY(piece)
#undef BY
  return 0;
}

/* One of the numbers of a box, among those of its scope. */
typedef struct Number {
  size_t scope, value;
  size_t * at;  /* where it is */
  size_t inner; /* the scope that is shown in the box, to come right after this one; NONE */
} Number;

static int by_number(const void * a, const void * b) {
  const Number * x = (const Number *)a, * y = (const Number *)b;
  return x->scope != y->scope ? (x->scope < y->scope ? -1 : 1) : x->value != y->value ? (x->value < y->value ? -1 : 1) : 0;
}

/* Number the `count` boxes' numbers in `list` anew, those of every scope right after the box it is shown in: the numbers of a scope say
   nothing of the boxes in another, and a fragment box is in no stacking context of its own. `at` has a place for each scope. */
static void renumber(Make * m, Number * list, size_t count, size_t * at) {
  size_t next = 0, scope = 0;
  qsort(list, count, sizeof *list, by_number);
  for (size_t s = 0, i = 0; s < m->scope_count; s++) {
    at[s] = i;
    while (i < count && list[i].scope == s) {
      i++;
    }
  }
  for (;;) {
    const size_t i = at[scope];
    if (i == count || list[i].scope != scope) {
      if (!scope) {
        return;
      }
      scope = m->boxes[m->scopes[scope].around].scope;
      continue;
    }
    /* (Those that had one number have one still.) */
    *list[i].at = i && list[i - 1].scope == scope && list[i - 1].value == list[i].value ? *list[i - 1].at : ++next;
    at[scope]++;
    if (list[i].inner != NONE) {
      scope = list[i].inner;
    }
  }
}

/* Give the boxes of all scopes ranks and places that can be compared. */
static bool number_scopes(Make * m) {
  if (m->scope_count == 1) {
    return true;
  }
  Number * list = (Number *)m->a->calloc_fn(m->a->ctx, m->box_count * 2, sizeof *list);
  size_t * inner = (size_t *)m->a->calloc_fn(m->a->ctx, m->box_count + m->scope_count, sizeof *inner); /* 1 + a scope */
  const bool ok = list && inner;
  for (size_t s = 1; ok && s < m->scope_count; s++) {
    if (m->scopes[s].around != NONE) {
      inner[m->scopes[s].around] = s + 1;
    }
  }
  for (int pass = 0; ok && pass < 2; pass++) {
    size_t n = 0;
    for (size_t i = 0; i < m->box_count; i++) {
      BoxInfo * b = &m->boxes[i];
      const size_t in = inner[i] ? inner[i] - 1 : NONE;
      list[n++] = pass ? (Number){b->scope, b->place, &b->place, in} : (Number){b->scope, b->rank, &b->rank, in};
      if (pass && b->end) {
        list[n++] = (Number){b->scope, b->end, &b->end, NONE};
      }
    }
    renumber(m, list, n, inner + m->box_count);
  }
  m->a->free_fn(m->a->ctx, list);
  m->a->free_fn(m->a->ctx, inner);
  if (!ok) {
    glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory ordering what is painted", NULL);
    m->result = GLAY_ERR_OOM;
  }
  return ok;
}

/* Each piece's entries and each context's children, in order. */
static bool order(Make * m) {
  if (!number_scopes(m)) {
    return false;
  }
  for (size_t i = 0; i < m->entry_count; i++) {
    Entry * e = &m->entries[i];
    const BoxInfo * b = &m->boxes[e->order];
    e->order = e->ends ? b->end : e->phase == GLAY_PAINT_PHASE_CONTENT ? b->rank : b->place;
  }
  if (m->entry_count) {
    qsort(m->entries, m->entry_count, sizeof *m->entries, by_entry);
  }
  for (size_t i = 0; i < m->entry_count; i++) {
    Piece * p = &m->pieces[m->entries[i].piece];
    if (!p->items++) {
      p->first_item = i;
    }
  }
  for (size_t i = 0; i < m->piece_count; i++) {
    const Piece * p = &m->pieces[i];
    const BoxInfo * b = &m->boxes[p->unit];
    Child * c;
    /* (A twin maps to its original and has no number of its own, so each unit is met once. The root element and the top layer's boxes
       are in no other's context: walk().) */
    if ((b->unit != UNIT_CONTEXT && b->unit != UNIT_CONTAINER) || p->host == NONE) {
      continue;
    }
    PUSH(m, Child, m->children, m->child_count, m->child_cap, c);
    if (!c) {
      return false;
    }
    c->context = m->pieces[p->host].context;
    c->piece = i;
    c->rank = b->rank;
    c->line = b->line;
    c->z = b->unit == UNIT_CONTEXT ? b->z : 0;
    c->layer = c->z < 0 ? LAYER_NEGATIVE : c->z > 0 ? LAYER_POSITIVE : LAYER_ZERO;
  }
  if (m->child_count) {
    qsort(m->children, m->child_count, sizeof *m->children, by_child);
  }
  for (size_t i = 0; i < m->child_count; i++) {
    Piece * p = &m->pieces[m->children[i].context];
    if (!p->children++) {
      p->first_child = i;
    }
  }
  return m->result == GLAY_OK;
}

/* ---- the list ---- */

static bool item(Make * m, GLAY_PaintKind kind, GLAY_PaintPhase phase, int32_t z, size_t box, const GLAY_Fragment * f,
    size_t node, GLAY_PhysicalRect rect) {
  GLAY_PaintList * l = m->list;
  GLAY_PaintItem * it;
  PUSH(m, GLAY_PaintItem, l->items, l->count, l->cap, it);
  if (!it) {
    return false;
  }
  memset(it, 0, sizeof *it);
  it->kind = kind;
  it->phase = phase;
  it->z_index = z;
  it->box = m->boxes[box].box;
  it->fragment = f;
  it->node = node;
  it->rect = rect;
  it->page = m->page;
  it->rendering_context = m->boxes[box].rc != NONE ? m->boxes[m->boxes[box].rc].box : NULL;
  return true;
}

/* The margins the layout used for the last item's box, when its fragment records them. */
static bool used_margins(Make * m, const GLAY_UsedEdges * used) {
  GLAY_PaintItem * it = &m->list->items[m->list->count - 1];
  if (used && used->has_margin) {
    it->has_margin = true;
    memcpy(it->margin, used->margin, sizeof it->margin);
  }
  return true;
}

/* `shown` for the box of the last item, which is of `self` in `scope`: on the line of a ::first-line it is the copy of that box in
   the styles it has there (glay__box_line_twin()), whose text the line's runs name. */
static void as_on_line(Make * m, size_t scope, size_t self, const GLAY_Box * shown) {
  if (shown && ptrs_get(&m->scopes[m->scopes[scope].pattern].map, shown) != NONE && info_of(m, scope, shown) == self) {
    m->list->items[m->list->count - 1].box = shown;
  }
}

static bool put_entry(Make * m, const Entry * e) {
  GLAY_PaintKind kind = e->kind == ENTRY_DECORATIONS ? GLAY_PAINT_DECORATIONS
                        : e->kind == ENTRY_TABLE_PART ? GLAY_PAINT_TABLE_PART
                        : e->kind == ENTRY_GAPS      ? GLAY_PAINT_GAPS
                        : e->kind == ENTRY_FIRST_LINE ? GLAY_PAINT_FIRST_LINE
                        : e->kind == ENTRY_FRAMES    ? GLAY_PAINT_FRAME_BORDERS
                        : e->kind == ENTRY_TABLE     ? GLAY_PAINT_TABLE_BORDERS
                        : e->kind == ENTRY_TABLE_OUTLINE ? GLAY_PAINT_TABLE_OUTLINE
                        : e->kind == ENTRY_TEXT      ? GLAY_PAINT_TEXT
                        : e->kind == ENTRY_ANNOTATION ? GLAY_PAINT_ANNOTATION
                        : e->kind == ENTRY_MODE       ? GLAY_PAINT_MODE
                                                     : GLAY_PAINT_CONTENT;
  if (!item(m, kind, (GLAY_PaintPhase)e->phase, 0, e->box, m->frags[e->frag].f, e->node,
          rect_of(e->x, e->y, e->width, e->height))) {
    return false;
  }
  as_on_line(m, m->frags[e->frag].scope, e->box, e->text ? e->text : glay_fragment_box(m->frags[e->frag].f));
  m->list->items[m->list->count - 1].annotation = e->kind == ENTRY_ANNOTATION ? e->annotation : 0;
  m->list->items[m->list->count - 1].index = e->kind == ENTRY_MODE ? e->annotation : e->kind == ENTRY_ANNOTATION ? e->run : 0;
  m->list->items[m->list->count - 1].copy = m->frags[e->frag].copy;
  m->list->items[m->list->count - 1].again = m->frags[e->frag].again;
  m->list->items[m->list->count - 1].captioned = kind == GLAY_PAINT_DECORATIONS && captioned_grid(glay_fragment_box(m->frags[e->frag].f));
  m->list->items[m->list->count - 1].page = m->frags[e->frag].page;
  return used_margins(m, m->frags[e->frag].used);
}

typedef struct Frame {
  size_t piece;
  GLAY_PaintPhase phase; /* the step of the group round it that it is painted in */
  int stage;
  size_t entry, child;   /* cursors */
  size_t outlines;       /* where the group's outlines item is */
} Frame;

/* The begin or end item of the group of piece `at`. */
static bool group(Make * m, size_t at, GLAY_PaintPhase phase, bool begin) {
  const Piece * p = &m->pieces[at];
  const size_t u = p->unit;
  const BoxInfo * b = &m->boxes[u];
  const Entry * first = NULL;
  for (size_t i = 0; i < p->items && !first; i++) {
    const Entry * e = &m->entries[p->first_item + i];
    first = e->box == u || (b->line && e->kind == ENTRY_FIRST_LINE && e->frag == p->frag) ? e : NULL;
  }
  if (b->line) {
    const PFrag * f = &m->frags[p->frag];
    if (!item(m, begin ? GLAY_PAINT_CONTEXT_BEGIN : GLAY_PAINT_CONTEXT_END, phase, 0, u, f->f, f->content,
            first ? rect_of(first->x, first->y, first->width, first->height) : rect_of(f->x, f->y, f->width, f->height))) {
      return false;
    }
    GLAY_PaintItem * it = &m->list->items[m->list->count - 1];
    it->first_line = true;
    it->copy = f->copy;
    it->again = f->again;
    it->page = f->page;
    return true;
  }
  GLAY_PhysicalRect where;
  memset(&where, 0, sizeof where);
  /* A box that is itself nothing in the list, a table's wrapper, is where its fragment is; so is a part of an inline box that is
     a block that broke it. */
  const PFrag * f = first ? &m->frags[first->frag] : p->frag != NONE ? &m->frags[p->frag]
                                                       : b->first_frag ? &m->frags[b->first_frag - 1] : NULL;
  if (first) {
    where = rect_of(first->x, first->y, first->width, first->height);
  }
  else if (f) {
    where = rect_of(f->x, f->y, f->width, f->height);
  }
  GLAY_PaintKind kind = b->unit == UNIT_CONTEXT ? (begin ? GLAY_PAINT_CONTEXT_BEGIN : GLAY_PAINT_CONTEXT_END)
                                                : (begin ? GLAY_PAINT_CONTAINER_BEGIN : GLAY_PAINT_CONTAINER_END);
  if (!item(m, kind, phase, b->unit == UNIT_CONTEXT ? b->z : 0, u, f ? f->f : NULL, first ? first->node : f ? f->node : 0, where)) {
    return false;
  }
  if (f) {
    as_on_line(m, f->scope, u, glay_fragment_box(f->f));
  }
  m->list->items[m->list->count - 1].copy = f ? f->copy : 0;
  m->list->items[m->list->count - 1].again = f && f->again;
  m->list->items[m->list->count - 1].page = f ? f->page : m->page;
  return used_margins(m, f ? f->used : NULL);
}

/* The page box's own items: `kind` over `rect`. It is none of the document's boxes. */
static bool page_item(Make * m, GLAY_PaintKind kind, GLAY_PhysicalRect rect) {
  GLAY_PaintItem * it;
  if (!item(m, kind, GLAY_PAINT_PHASE_ROOT, 0, m->root_box, m->list->root, 0, rect)) {
    return false;
  }
  it = &m->list->items[m->list->count - 1];
  it->box = glay_fragment_box(m->list->root);
  it->rendering_context = NULL;
  return true;
}

/* Whether the list is a page's, and the page's border box. */
static bool page_of(const Make * m, GLAY_PhysicalRect * border) {
  const GLAY_Fragment * f = m->list->root;
  const GLAY_Box * box = glay_fragment_box(f);
  if (!box || glay_box_pseudo(box) != GLAY_PSEUDO_PAGE) {
    return false;
  }
  /* (its logical sides are its physical ones: page.c) */
  const GLAY_LogicalRect own = glay__fragment_bare(f);
  *border = (GLAY_PhysicalRect){own.offset.inline_offset, own.offset.block_offset, own.size.inline_size, own.size.block_size};
  return true;
}

/* The root element's background over the canvas, and a page's borders. */
static bool canvas_items(Make * m) {
  const PFrag * root = &m->frags[0];
  GLAY_PhysicalRect canvas = rect_of(root->x, root->y, root->width, root->height);
  const bool page = page_of(m, &canvas);
  if (!item(m, GLAY_PAINT_CANVAS, GLAY_PAINT_PHASE_ROOT, 0, m->root_box, root->f, 0, canvas)) {
    return false;
  }
  if (glay__box_roots(m->boxes[m->root_box].box)) {
    m->list->items[m->list->count - 1].box = glay__box_root_element(m->env->root_box);
  }
  return !page || page_item(m, GLAY_PAINT_PAGE_BORDERS, canvas);
}

/* The painting of piece `piece`, a stacking context's, and of all that is in it. */
static bool walk_context(Make * m, size_t piece) {
  Frame * stack = NULL, * s;
  size_t depth = 0, cap = 0;
  bool ok = false;
  PUSH(m, Frame, stack, depth, cap, s);
  if (!s) {
    return false;
  }
  *s = (Frame){piece, GLAY_PAINT_PHASE_ROOT, 0, 0, 0, 0};
  while (depth) {
    Frame * f = &stack[depth - 1];
    const Piece * b = &m->pieces[f->piece];
    size_t items = b->first_item + b->items, children = b->first_child + b->children;
    size_t child = NONE;
    GLAY_PaintPhase phase = GLAY_PAINT_PHASE_CONTENT;
    switch (f->stage) {
      case 0: /* the unit's own box */
        f->entry = b->first_item;
        f->child = b->first_child;
        if (!group(m, f->piece, f->phase, true)) {
          goto done;
        }
        if (b->unit == m->root_box && !m->canvased) {
          m->canvased = true;
          if (!canvas_items(m)) {
            goto done;
          }
        }
        while (f->entry < items && m->entries[f->entry].phase == GLAY_PAINT_PHASE_ROOT) {
          if (!put_entry(m, &m->entries[f->entry++])) {
            goto done;
          }
        }
        f->stage = 1;
        break;
      case 1: /* negative z-index */
        if (f->child < children && m->children[f->child].layer == LAYER_NEGATIVE) {
          child = m->children[f->child++].piece;
          phase = GLAY_PAINT_PHASE_NEGATIVE;
          break;
        }
        f->stage = 2;
        break;
      case 2: /* block-level decorations */
        while (f->entry < items && m->entries[f->entry].phase == GLAY_PAINT_PHASE_BLOCKS) {
          if (!put_entry(m, &m->entries[f->entry++])) {
            goto done;
          }
        }
        f->stage = 3;
        break;
      case 3: /* floats, then lines and replaced content */
        if (f->entry < items) {
          const Entry * e = &m->entries[f->entry++];
          if (e->kind == ENTRY_UNIT) {
            /* One that breaks has an entry for each of its fragments, and is painted as one, all of them, at the first. */
            if (m->pieces[e->child].walked) {
              break;
            }
            m->pieces[e->child].walked = true;
            child = e->child;
            phase = (GLAY_PaintPhase)e->phase;
          }
          else if (!put_entry(m, e)) {
            goto done;
          }
          break;
        }
        {
          /* The outlines are over what is in flow and under what is positioned or at a z-index of zero or more, as both browsers have them. */
          GLAY_PhysicalRect none;
          memset(&none, 0, sizeof none);
          f->outlines = m->list->count;
          if (!item(m, GLAY_PAINT_OUTLINES, GLAY_PAINT_PHASE_OUTLINES, 0, b->unit, NULL, 0, none)) {
            goto done;
          }
        }
        f->stage = 4;
        break;
      case 4: /* positioned, z-index auto and 0 */
        if (f->child < children && m->children[f->child].layer == LAYER_ZERO) {
          child = m->children[f->child++].piece;
          phase = GLAY_PAINT_PHASE_POSITIONED;
          break;
        }
        f->stage = 5;
        break;
      case 5: /* positive z-index */
        if (f->child < children) {
          child = m->children[f->child++].piece;
          phase = GLAY_PAINT_PHASE_POSITIVE;
          break;
        }
        f->stage = 6;
        break;
      default:
        if (!group(m, f->piece, f->phase, false)) {
          goto done;
        }
        m->list->items[f->outlines].page = m->list->items[m->list->count - 1].page; /* (they are of the group's page) */
        depth--;
        break;
    }
    if (child != NONE) {
      PUSH(m, Frame, stack, depth, cap, s);
      if (!s) {
        goto done;
      }
      *s = (Frame){child, phase, 0, 0, 0, 0};
    }
  }
  ok = true;
done:
  m->a->free_fn(m->a->ctx, stack);
  return ok;
}

/* A stacking context painted on its own: the document's, or one of the top layer. */
typedef struct Outer {
  uint32_t rank; /* 0: the document's */
  size_t unit;
} Outer;

/* A margin box of a page. */
typedef struct Margin {
  int32_t z;
  size_t unit;
} Margin;

static int by_outer(const void * a, const void * b) {
  uint32_t x = ((const Outer *)a)->rank, y = ((const Outer *)b)->rank;
  return (x > y) - (x < y);
}

static int by_margin(const void * a, const void * b) {
  const Margin * x = (const Margin *)a, * y = (const Margin *)b;
  return x->z != y->z ? (x->z < y->z ? -1 : 1) : (x->unit > y->unit) - (x->unit < y->unit);
}

/* Paint the margin boxes of a page that go under the document, or over it: "the document canvas, page borders, and all of the document
   contents are treated as a single element with a z-index value of '0'" (CSS Paged Media 3), which is before them in tree order. Theirs is
   "clockwise" from the top left corner, which is that of the boxes here. */
static bool walk_margins(Make * m, bool under) {
  Margin * list = NULL, * o;
  size_t count = 0, cap = 0;
  bool ok = false;
  for (size_t i = 0; i < m->box_count; i++) {
    if (margin_box(m, m->boxes[i].box) && (m->boxes[i].z < 0) == under && m->boxes[i].first_piece != NONE) {
      PUSH(m, Margin, list, count, cap, o);
      if (!o) {
        goto done;
      }
      *o = (Margin){m->boxes[i].z, i};
    }
  }
  if (count > 1) {
    qsort(list, count, sizeof *list, by_margin);
  }
  ok = true;
  for (size_t i = 0; ok && i < count; i++) {
    ok = walk_context(m, m->boxes[list[i].unit].first_piece);
  }
done:
  m->a->free_fn(m->a->ctx, list);
  return ok;
}

/* The page box, `by` larger on its sides. */
static GLAY_PhysicalRect past(const Make * m, const GLAY_Unit by[4]) {
  const PFrag * f = &m->frags[0];
  const GLAY_PhysicalRect all = rect_of(f->x, f->y, f->width, f->height);
  bool clamped = false;
  GLAY_PhysicalRect out;
  out.x = glay_unit_sub(all.x, by[GMARK_CSS_SIDE_LEFT], &clamped);
  out.y = glay_unit_sub(all.y, by[GMARK_CSS_SIDE_TOP], &clamped);
  out.width = glay_unit_max_of(glay_unit_zero(), glay_unit_add(glay_unit_add(all.width, by[GMARK_CSS_SIDE_LEFT], &clamped), by[GMARK_CSS_SIDE_RIGHT], &clamped));
  out.height = glay_unit_max_of(glay_unit_zero(), glay_unit_add(glay_unit_add(all.height, by[GMARK_CSS_SIDE_TOP], &clamped), by[GMARK_CSS_SIDE_BOTTOM], &clamped));
  return out;
}

/* Whether the sheet has room outside the bleed area and the page box, and marks to go there. */
static bool marks_show(const GLAY_PageSheet * sheet) {
  bool room = false;
  for (int k = 0; k < 4; k++) {
    room = room || glay_unit_cmp(sheet->room[k], glay_unit_max_of(sheet->bleed[k], glay_unit_zero())) > 0;
  }
  return room && (sheet->crop || sheet->cross);
}

/* CSS Positioned Layout 4, "paint a document": the root element's stacking context, then each element of the top layer
   in order, its ::backdrop first. A root element that is itself in the top layer is painted once, over its own
   ::backdrop. */
static bool walk(Make * m) {
  Outer * outer = NULL, * o;
  size_t count = 0, cap = 0;
  bool ok = false;
  if (m->root_box == NONE) {
    return true;
  }
  for (size_t i = 0; i < m->box_count; i++) {
    uint32_t rank = m->boxes[i].line ? 0 : glay__box_top(m->boxes[i].box);
    if (i != m->root_box && !rank) {
      continue;
    }
    PUSH(m, Outer, outer, count, cap, o);
    if (!o) {
      goto done;
    }
    *o = (Outer){i == m->root_box ? 0 : rank, i};
  }
  if (count > 1) {
    qsort(outer, count, sizeof *outer, by_outer);
  }
  if (glay__box_top(m->boxes[m->root_box].box) && count > 1) {
    /* Its ::backdrop, the rank below its own, before the document's. */
    uint32_t own = glay__box_top(m->boxes[m->root_box].box);
    for (size_t i = 1; i < count; i++) {
      if (outer[i].rank == own - 1) {
        Outer backdrop = outer[i];
        memmove(&outer[1], &outer[0], i * sizeof *outer);
        outer[0] = backdrop;
        break;
      }
    }
  }
  GLAY_PhysicalRect border;
  const bool page = page_of(m, &border);
  ok = !page || page_item(m, GLAY_PAINT_PAGE_BACKGROUND, past(m, m->sheet->bleed));
  ok = ok && walk_margins(m, true);
  if (page) {
    /* "The document canvas background is drawn as the page box's background" (CSS Paged Media 3), so what the root element's style does to its group
       does nothing to it, in both pinned browsers, nor to the page's borders; and both are on a page that is left blank. */
    m->canvased = true;
    ok = ok && canvas_items(m);
  }
  for (size_t i = 0; ok && i < count; i++) {
    size_t piece = m->boxes[outer[i].unit].first_piece;
    for (; ok && piece != NONE; piece = m->pieces[piece].next) {
      ok = walk_context(m, piece); /* (one for each page, where it is divided and has an effect) */
    }
  }
  ok = ok && walk_margins(m, false) && (!page || !marks_show(m->sheet) || page_item(m, GLAY_PAINT_PAGE_MARKS, past(m, m->sheet->room)));
done:
  m->a->free_fn(m->a->ctx, outer);
  return ok;
}

/* Whether a fragment of `box` is `top` or below it. False too when memory runs out, which the result then says. */
static bool has_fragment(Make * m, const GLAY_Fragment * top, const GLAY_Box * box) {
  const GLAY_Fragment ** stack = NULL, ** s;
  size_t depth = 0, cap = 0;
  bool found = false;
  PUSH(m, const GLAY_Fragment *, stack, depth, cap, s);
  if (s) {
    *s = top;
  }
  while (s && !found && depth) {
    const GLAY_Fragment * f = stack[--depth];
    found = glay_fragment_box(f) == box;
    for (size_t k = 0; !found && s && k < glay_fragment_child_count(f); k++) {
      PUSH(m, const GLAY_Fragment *, stack, depth, cap, s);
      if (s) {
        *s = glay_fragment_child(f, k);
      }
    }
  }
  m->a->free_fn(m->a->ctx, stack);
  return found;
}

/* The earlier pages that page `index` borrows from: what a row or a row group contains (glay__fragment_child_within()) can be on a
   page that the part itself has no fragment on, and is painted through the part's first, which is on one of these. Their places in
   `pages` go to `*lenders`, which the caller frees. */
static bool read_lenders(Make * m, const GLAY_LayoutResult * const * pages, size_t index, size_t ** lenders, size_t * count) {
  const GLAY_Fragment ** stack = NULL, ** s;
  size_t depth = 0, cap = 0, lender_cap = 0, * l;
  const GLAY_Fragment * area = area_of(m, pages[index]);
  if (!area) {
    return true;
  }
  PUSH(m, const GLAY_Fragment *, stack, depth, cap, s);
  if (s) {
    *s = area;
  }
  while (s && depth && m->result == GLAY_OK) {
    const GLAY_Fragment * f = stack[--depth];
    for (size_t k = 0; s && k < glay_fragment_child_count(f); k++) {
      const GLAY_Box * within = glay__fragment_child_within(f, k);
      if (within && glay__box_table(within)->part != GLAY_TABLE_BOX_NONE && !has_fragment(m, area, within)) {
        for (size_t i = 0; i < index && m->result == GLAY_OK; i++) {
          if (!area_of(m, pages[i]) || !has_fragment(m, area_of(m, pages[i]), within)) {
            continue;
          }
          size_t n = 0;
          while (n < *count && (*lenders)[n] != i) {
            n++;
          }
          if (n == *count) {
            PUSH(m, size_t, *lenders, *count, lender_cap, l);
            if (l) {
              *l = i;
            }
          }
          break;
        }
      }
      PUSH(m, const GLAY_Fragment *, stack, depth, cap, s);
      if (s) {
        *s = glay_fragment_child(f, k);
      }
    }
  }
  m->a->free_fn(m->a->ctx, stack);
  return m->result == GLAY_OK;
}

/* What read_sheets() asks of page `i`, from its layout or, where it is not given, from the ledger. */
static void page_lies(const Make * m, size_t i, GLAY_LedgerPage * out) {
  const GLAY_LayoutResult * page = m->pages[i];
  if (!page) {
    *out = *glay__page_ledger_page(m->ledger, i);
    return;
  }
  const GLAY_Fragment * area = area_of(m, page);
  memset(out, 0, sizeof *out);
  out->area = area != NULL;
  if (area) {
    out->flow = *glay_fragment_flow(area);
  }
  out->has_content = glay__fragment_content(glay_layout_result_fragment(page), &out->content);
  out->reach = glay_layout_result_outputs(page)->page_reach;
}

/* The pages that have something on page `index` (GLAY_PageReach), those it borrows from (read_lenders()), and that itself, as they lie in the one picture that the pages are. */
static bool read_sheets(Make * m, const GLAY_LayoutResult * const * pages, size_t count, size_t index) {
  GLAY_LedgerPage lies;
  GLAY_LogicalRect here, there;
  size_t kept = 0;
  double at = 0, start = 0, end = 0;
  memset(&lies, 0, sizeof lies);
  for (size_t i = 0; !lies.area && i < count; i++) {
    page_lies(m, i, &lies);
  }
  if (count < 2 || !lies.area) {
    return true;
  }
  size_t * lenders = NULL, lender_count = 0;
  if (m->ledger) {
    const GLAY_LedgerPage * on = glay__page_ledger_page(m->ledger, index);
    if (on->lender_count && !(lenders = (size_t *)m->a->calloc_fn(m->a->ctx, on->lender_count, sizeof *lenders))) {
      m->result = GLAY_ERR_OOM;
      glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
      return false;
    }
    if (on->lender_count) {
      memcpy(lenders, on->lenders, on->lender_count * sizeof *lenders);
    }
    lender_count = on->lender_count;
  }
  else if (!read_lenders(m, pages, index, &lenders, &lender_count)) {
    m->a->free_fn(m->a->ctx, lenders);
    return false;
  }
  const GMARK_CSS_Flow first = lies.flow;
  const GMARK_CSS_Flow * flow = &first;
  const bool lines = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL, back = !lines && !glay__start_is_low(flow, 0);
#define EXTENT(r) glay_unit_to_px(lines ? (r).size.block_size : (r).size.inline_size) /* (a page's logical sides are its physical ones) */
#define CONTENT(i, r) \
  page_lies(m, (i), &lies); \
  (r) = lies.content; \
  if (!lies.has_content) { \
    m->result = GLAY_ERR_INTERNAL; \
    glay__error_set(m->error, GLAY_ERR_INTERNAL, "A page has no page area", NULL); \
    m->a->free_fn(m->a->ctx, lenders); \
    return false; \
  }
  for (size_t i = 0; i <= index; i++) {
    CONTENT(i, here)
    start = end;
    end += EXTENT(here);
  }
  for (int pass = 0; pass < 2; pass++) {
    at = 0;
    kept = 0;
    for (size_t i = 0; i < count; i++) {
      CONTENT(i, there)
      const GLAY_PageReach reach = lies.reach;
      size_t lends = 0;
      while (lends < lender_count && lenders[lends] != i) {
        lends++;
      }
      if (lies.area && (i == index || lends < lender_count || (i < index ? at + reach.high > start + 1.0 / 32 : at + reach.low < end - 1.0 / 32))) {
        if (!pages[i]) {
          m->result = GLAY_ERR_INVALID;
          glay__error_set(m->error, GLAY_ERR_INVALID, "A page that has something on the one listed was not given", "pages");
          m->a->free_fn(m->a->ctx, lenders);
          return false;
        }
        if (pass) {
          const double x = glay_unit_to_px(here.offset.inline_offset), y = glay_unit_to_px(here.offset.block_offset),
                       wider = glay_unit_to_px(here.size.inline_size) - glay_unit_to_px(there.size.inline_size);
          const GLAY_Fragment * on = area_of(m, pages[i]);
          m->sheets[kept] = (Sheet){on, i, lines ? x : back ? x + wider - (at - start) : x + (at - start), lines ? y + (at - start) : y};
          if (i != index) {
            m->list->others[m->list->other_count++] = glay_fragment_ref((GLAY_Fragment *)glay__mutable(on));
          }
        }
        kept++;
      }
      at += EXTENT(there);
    }
    if (!kept || (kept == 1 && area_of(m, pages[index]))) {
      m->a->free_fn(m->a->ctx, lenders);
      return true; /* it is alone */
    }
    if (!pass && (!(m->sheets = (Sheet *)m->a->calloc_fn(m->a->ctx, kept, sizeof *m->sheets)) ||
                     !(m->list->others = (GLAY_Fragment **)m->a->calloc_fn(m->a->ctx, kept, sizeof *m->list->others)))) {
      m->result = GLAY_ERR_OOM;
      glay__error_set(m->error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
      m->a->free_fn(m->a->ctx, lenders);
      return false;
    }
  }
  m->a->free_fn(m->a->ctx, lenders);
#undef CONTENT
#undef EXTENT
  m->sheet_count = kept;
  m->down = lines;
  return !area_of(m, pages[index]) || read_slices(m, area_of(m, pages[index]));
}

GLAY_Result glay__paint_list_make(const GLAY_PaintEnv * env, const GLAY_LayoutResult * const * pages, const GLAY_PageLedger * ledger, size_t count,
    size_t index, GLAY_PaintList ** out, GLAY_Error * error) {
  Make m;
  GLAY_Error found;
  size_t root;
  memset(&m, 0, sizeof m);
  memset(&found, 0, sizeof found);
  m.env = env;
  m.a = env->a;
  m.error = &found;
  m.result = GLAY_OK;
  *out = NULL;
  if ((m.list = (GLAY_PaintList *)m.a->calloc_fn(m.a->ctx, 1, sizeof *m.list)) == NULL) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory listing a layout's paint order", NULL);
    return GLAY_ERR_OOM;
  }
  m.list->a = m.a;
  m.list->root = glay_fragment_ref((GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(pages[index])));
  m.page = count > 1 ? index : 0;
  m.pages = pages;
  m.ledger = ledger;
  m.index = index;
  m.sheet = &glay_layout_result_outputs(pages[index])->page_sheet;
  if (node_put(&m, GLAY_PAINT_NODE_ROOT, 0, NULL, &root) && read_document(&m) && read_sheets(&m, pages, count, index) && read_fragments(&m) &&
      anchor_chains(&m) &&
      (!env->root_box || (read_pieces(&m) && read_entries(&m) && order(&m) && walk(&m)))) {
    *out = m.list;
    m.list = NULL;
  }
  glay_paint_list_destroy(m.list);
  m.a->free_fn(m.a->ctx, m.boxes);
  for (size_t i = 0; i < m.scope_count; i++) {
    m.a->free_fn(m.a->ctx, m.scopes[i].map.slots);
  }
  m.a->free_fn(m.a->ctx, m.scopes);
  m.a->free_fn(m.a->ctx, m.patterns.slots);
  m.a->free_fn(m.a->ctx, m.frags);
  m.a->free_fn(m.a->ctx, m.sticky.slots);
  m.a->free_fn(m.a->ctx, m.held.slots);
  m.a->free_fn(m.a->ctx, m.shifts);
  m.a->free_fn(m.a->ctx, m.slices.slots);
  m.a->free_fn(m.a->ctx, m.line_slices.slots);
  m.a->free_fn(m.a->ctx, m.sheets);
  m.a->free_fn(m.a->ctx, m.pieces);
  m.a->free_fn(m.a->ctx, m.groups);
  m.a->free_fn(m.a->ctx, m.sides);
  m.a->free_fn(m.a->ctx, m.chain);
  m.a->free_fn(m.a->ctx, m.entries);
  m.a->free_fn(m.a->ctx, m.children);
  if (m.result != GLAY_OK && error) {
    *error = found;
  }
  return m.result;
}

size_t glay_paint_list_count(const GLAY_PaintList * list) {
  return list ? list->count : 0;
}

const GLAY_PaintItem * glay_paint_list_item(const GLAY_PaintList * list, size_t index) {
  return list && index < list->count ? &list->items[index] : NULL;
}

size_t glay_paint_list_node_count(const GLAY_PaintList * list) {
  return list ? list->node_count : 0;
}

const GLAY_PaintNode * glay_paint_list_node(const GLAY_PaintList * list, size_t index) {
  return list && index < list->node_count ? &list->nodes[index] : NULL;
}

void glay_paint_list_destroy(GLAY_PaintList * list) {
  if (!list) {
    return;
  }
  glay_fragment_unref(list->root);
  for (size_t i = 0; i < list->other_count; i++) {
    glay_fragment_unref(list->others[i]);
  }
  list->a->free_fn(list->a->ctx, list->others);
  list->a->free_fn(list->a->ctx, list->items);
  list->a->free_fn(list->a->ctx, list->nodes);
  list->a->free_fn(list->a->ctx, list);
}
