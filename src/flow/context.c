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
 * The layout context (context.h): box generation from the styled tree, the refusals it finds, the changes
 * the caller reports, and the entry into the run with each box's cached result (design.md §12).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/font_metrics.h>
#include <ghoti.io/layout/ledger.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/refusal.h>
#include <ghoti.io/layout/run.h>

#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/markup/css/css_cascade.h>
#include <ghoti.io/markup/css/css_container.h>
#include <ghoti.io/markup/css/css_style.h>
#include <ghoti.io/markup/tree/tree_document.h>
#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/enums.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "align.h"
#include "paint_internal.h"
#include "inline_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- node to box ---- */

typedef struct MapSlot {
  GLAY_Node node;
  GLAY_Box * box;
} MapSlot;

typedef struct Map {
  MapSlot * slots;
  size_t cap; /* a power of two, or 0 */
  size_t count;
} Map;

static size_t map_hash(GLAY_Node n, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)n;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return (size_t)x & (cap - 1);
}

static void map_clear(const GLAY_Allocator * a, Map * m) {
  a->free_fn(a->ctx, m->slots);
  memset(m, 0, sizeof *m);
}

static bool map_put(const GLAY_Allocator * a, Map * m, GLAY_Node node, GLAY_Box * box) {
  if ((m->count + 1) * 2 > m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 64;
    MapSlot * s = (MapSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
    if (!s) {
      return false;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].node) {
        size_t j = map_hash(m->slots[i].node, cap);
        while (s[j].node) {
          j = (j + 1) & (cap - 1);
        }
        s[j] = m->slots[i];
      }
    }
    a->free_fn(a->ctx, m->slots);
    m->slots = s;
    m->cap = cap;
  }
  {
    size_t j = map_hash(node, m->cap);
    while (m->slots[j].node && m->slots[j].node != node) {
      j = (j + 1) & (m->cap - 1);
    }
    if (!m->slots[j].node) {
      m->count++;
    }
    m->slots[j].node = node;
    m->slots[j].box = box;
  }
  return true;
}

static GLAY_Box * map_get(const Map * m, GLAY_Node node) {
  if (!m->cap || !node) {
    return NULL;
  }
  for (size_t j = map_hash(node, m->cap);; j = (j + 1) & (m->cap - 1)) {
    if (!m->slots[j].node) {
      return NULL;
    }
    if (m->slots[j].node == node) {
      return m->slots[j].box;
    }
  }
}

/* Whether `pseudo` is a ::scroll-marker-group, a ::scroll-marker or a ::scroll-button(), an element's or a slot's. */
static bool scroll_pseudo(GLAY_Pseudo pseudo) {
  return (pseudo >= GLAY_PSEUDO_SCROLL_MARKER_GROUP && pseudo <= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END) ||
      pseudo >= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP;
}

/* ---- a set of bits by node ---- */

typedef struct SeenSlot {
  GLAY_Node node;
  unsigned bits;
} SeenSlot;

typedef struct Seen {
  SeenSlot * slots;
  size_t cap; /* a power of two, or 0 */
  size_t count;
} Seen;

static void seen_clear(const GLAY_Allocator * a, Seen * m) {
  a->free_fn(a->ctx, m->slots);
  memset(m, 0, sizeof *m);
}

static unsigned seen_get(const Seen * m, GLAY_Node node) {
  if (!m->cap) {
    return 0;
  }
  for (size_t j = map_hash(node, m->cap);; j = (j + 1) & (m->cap - 1)) {
    if (!m->slots[j].node) {
      return 0;
    }
    if (m->slots[j].node == node) {
      return m->slots[j].bits;
    }
  }
}

static bool seen_add(const GLAY_Allocator * a, Seen * m, GLAY_Node node, unsigned bits) {
  size_t j;
  if ((m->count + 1) * 2 > m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 16;
    SeenSlot * s = (SeenSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
    if (!s) {
      return false;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].node) {
        size_t k = map_hash(m->slots[i].node, cap);
        while (s[k].node) {
          k = (k + 1) & (cap - 1);
        }
        s[k] = m->slots[i];
      }
    }
    a->free_fn(a->ctx, m->slots);
    m->slots = s;
    m->cap = cap;
  }
  j = map_hash(node, m->cap);
  while (m->slots[j].node && m->slots[j].node != node) {
    j = (j + 1) & (m->cap - 1);
  }
  if (!m->slots[j].node) {
    m->slots[j].node = node;
    m->count++;
  }
  m->slots[j].bits |= bits;
  return true;
}

/* ---- query containers' answers ---- */

/* What one container's box answered (CSS px), by its element: its content box when it is a size container whose box is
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

/* The answers, sorted by node. */
typedef struct CQSnap {
  CQEntry * e;
  size_t n, cap;
} CQSnap;

/* The order of the answers: by node, then by box (the element's own first). */
static int cq_key(GLAY_Node an, GMARK_CSS_Container_Pseudo ap, GLAY_Node bn, GMARK_CSS_Container_Pseudo bp) {
  uintptr_t x = (uintptr_t)an, y = (uintptr_t)bn;
  if (x != y) {
    return x < y ? -1 : 1;
  }
  return (int)ap < (int)bp ? -1 : (int)ap > (int)bp;
}

static int cq_order(const void * a, const void * b) {
  const CQEntry * x = (const CQEntry *)a, * y = (const CQEntry *)b;
  return cq_key(x->node, x->pseudo, y->node, y->pseudo);
}

static const CQEntry * cq_find(const CQSnap * s, GLAY_Node node, GMARK_CSS_Container_Pseudo pseudo) {
  size_t lo = 0, hi = s->n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int k = cq_key(s->e[mid].node, s->e[mid].pseudo, node, pseudo);
    if (k == 0) {
      return &s->e[mid];
    }
    if (k < 0) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return NULL;
}

static bool cq_states_equal(const GMARK_CSS_Container_Scroll_State * a, const GMARK_CSS_Container_Scroll_State * b) {
  return a->sticky == b->sticky && a->scroll_container == b->scroll_container && a->snap_target == b->snap_target &&
         a->stuck == b->stuck && a->snapped == b->snapped && a->scrollable == b->scrollable && a->scrolled == b->scrolled;
}

static bool cq_anchored_equal(const GLAY_AnchoredOption * a, const GLAY_AnchoredOption * b) {
  return a->applied == b->applied && a->name == b->name && a->tactics == b->tactics &&
         !memcmp(a->tactic, b->tactic, a->tactics) && a->area == b->area &&
         (!a->area || (!memcmp(a->tracks.first, b->tracks.first, sizeof a->tracks.first) &&
                          !memcmp(a->tracks.last, b->tracks.last, sizeof a->tracks.last) &&
                          a->cb_flow.writing_mode == b->cb_flow.writing_mode && a->cb_flow.direction == b->cb_flow.direction &&
                          a->own.writing_mode == b->own.writing_mode && a->own.direction == b->own.direction));
}

/* What changed of a container between two answers: GMARK_CSS_CONTAINER_READ_* of the readers it makes stale. */
static uint32_t cq_changed(const CQEntry * a, const CQEntry * b) {
  uint32_t kinds = 0;
  if (!a || !b) {
    return GMARK_CSS_CONTAINER_READ_SIZE | GMARK_CSS_CONTAINER_READ_UNIT | GMARK_CSS_CONTAINER_READ_SCROLL_STATE |
           GMARK_CSS_CONTAINER_READ_ANCHORED;
  }
  if (a->has_box != b->has_box || (a->has_box && (a->width != b->width || a->height != b->height))) {
    kinds |= GMARK_CSS_CONTAINER_READ_SIZE | GMARK_CSS_CONTAINER_READ_UNIT;
  }
  if (a->has_state != b->has_state || (a->has_state && !cq_states_equal(&a->state, &b->state))) {
    kinds |= GMARK_CSS_CONTAINER_READ_SCROLL_STATE;
  }
  if (a->has_anchored != b->has_anchored || (a->has_anchored && !cq_anchored_equal(&a->anchored, &b->anchored))) {
    kinds |= GMARK_CSS_CONTAINER_READ_ANCHORED;
  }
  return kinds;
}

static bool cq_snaps_equal(const CQSnap * a, const CQSnap * b) {
  if (a->n != b->n) {
    return false;
  }
  for (size_t i = 0; i < a->n; i++) {
    if (a->e[i].node != b->e[i].node || a->e[i].pseudo != b->e[i].pseudo || cq_changed(&a->e[i], &b->e[i])) {
      return false;
    }
  }
  return true;
}

/* ---- the context ---- */

/* The container types whose containers answer from layout. */
#define CQ_TYPES                                                                                                        \
  (GMARK_CSS_CONTAINER_TYPE_SIZE | GMARK_CSS_CONTAINER_TYPE_INLINE_SIZE | GMARK_CSS_CONTAINER_TYPE_SCROLL_STATE |       \
      GMARK_CSS_CONTAINER_TYPE_ANCHORED)

/* Where a box would go: the inline formatting context its inline content would join. */
typedef struct Place {
  const GMARK_CSS_Computed_Style * container; /* the block container's style; NULL for the root */
  const GMARK_CSS_Computed_Style * parent;    /* the inline box it would be in; NULL for the root inline box */
  size_t block;                               /* the block container's frame, or SIZE_MAX when the caller checked it */
  const GMARK_CSS_Computed_Style * shifted;   /* the nearest inline box it would be in whose vertical-align moves it */
  bool ruby; /* it would be in a ruby box (CSS Ruby 1, 2.1), at any depth inside its block container */
  bool annotation; /* ... in a ruby annotation or annotation container, whose text is set in a track of its own */
  bool item;       /* it would be a flex item: the box it goes into is a flex container */
  bool legacy;     /* ... a legacy `-webkit-box`, which makes items of block-level boxes alone */
} Place;

/* One question box generation asked the view source (GLAY_Context::asked). */
typedef struct ViewAsk {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  bool remembered;      /* asked for its last remembered size; else whether it is relevant to the user */
  bool answer;          /* relevant, or has a remembered size */
  GLAY_Unit width, height; /* that size */
} ViewAsk;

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
  GLAY_Mode anon_mode;
  GLAY_InlineEnv inl;       /* inline layout's: the fonts, the modes of inline-level boxes, the parts of split inline boxes */
  const GLAY_Box * split_host; /* the inline box the next block-level box breaks (block_target()); NULL: none */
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
  const GLAY_Box ** twin_blocks; /* the block containers whose atomic inlines get line twins once the boxes are checked */
  size_t twin_count, twin_cap;
  GMARK_CSS_Property_Id * inherited; /* the inherited properties layout or layout-inline reads (the ledger's) */
  size_t inherited_count;

  GLAY_BoxTree * boxes; /* NULL until built, and after a failed build */
  bool root_is_html;    /* the root is an HTML html element, in quirks mode (§3.6 fills it) */
  GLAY_Node body;       /* the document's body element, in quirks mode (§3.7 fills it); NULL for none */
  GMARK_CSS_Flow icb_flow;
  Map map;
  bool rebuild;
  /* A box of the tree holds a style made from parents layout gave (the styled tree's style_with_parents): it has no
     version of its own, so the boxes are generated again at every layout (design.md §4). */
  bool parented;
  GLAY_Node * restyled;
  size_t restyled_count, restyled_cap;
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
  size_t runin_frame; /* the frame whose children they are */
  GLAY_Node runin_target, runin_emitting;
  GLAY_Pseudo runin_target_pseudo; /* the block box's: its node's own, or a details' ::details-content */

  bool strict_diagnostics; /* GLAY_ContextOptions::strict_diagnostics */
  bool lay_out_skipped;    /* GLAY_ContextOptions::lay_out_skipped_contents */
  /* The default summary's text (GLAY_ContextOptions::details_summary), owned. */
  char * summary_text;
  size_t summary_length;
  GLAY_Box * made_box;  /* the box the last generated_for() made, NULL for none */
  bool group_following; /* generated_for() makes a marker group whose counter properties take effect later */
  /* prescan()'s stack: one entry per box whose children it is in. */
  struct Scan * scan;
  size_t scan_cap;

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
  /* The ::first-letters of blocks inside `fl_node`'s whose first letter is the same (CSS Pseudo 4, 3.2: "nested in the
     same order as their originating elements"), outermost first: each one's element, its style as the element has it
     (a reference) and that style's version. */
  struct FlNest {
    GLAY_Node node;
    GLAY_Pseudo pseudo;
    GMARK_CSS_Computed_Style * style;
    uint64_t version;
  } * fl_nest;
  size_t fl_nest_count, fl_nest_cap;
  /* Punctuation that would begin the first-letter text, a whole text run's after its white space, waiting for the text
     after it in another box (first_letter()): the run (NULL for none), how much white space is before it, and where its
     box is. */
  GLAY_Box * fl_punct;
  size_t fl_punct_skip;
  Place fl_punct_place;
  /* The innermost and outermost boxes of a ::first-letter whose text ran to the end of a text node, and that node's
     style: punctuation at the start of its element's next text is the first-letter text's too (letter_more()). NULL for
     none. */
  GLAY_Box * fl_more, * fl_more_outer;
  const void * fl_more_style;
  /* The text node whose data text_given() is making boxes of, and that data: a box made of a slice of it says where it is
     (glay_box_text_source()). NULL while no text node's is. */
  GLAY_Node text_node;
  const char * text_base;
  size_t text_base_length;
  Seen typo; /* the elements of the current box tree with boxes a restyle of them cannot find from their own: a
                ::first-line or ::first-letter that sets anything, or a ::scroll-marker, ::scroll-marker-group or
                ::scroll-button() */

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

  /* What box generation asked the environment's view source (GLAY_ViewSource; `view`, the one of the layout call), and
     its answers, while `asking` (build()): asked again at each layout, an answer that changed generates the boxes again
     (view_changed()). */
  const GLAY_ViewSource * view;
  ViewAsk * asked;
  size_t asked_n, asked_cap;
  bool asking;
  /* The environment's device pixel ratio (glay__device_pixel_ratio()), which `image-resolution: snap` rounds a replaced
     element's natural size to (GLAY_BoxReplaced): the layout call's, the one the boxes were made with, and whether any
     box read it, so that boxes are made again when it changes. */
  double dpr, dpr_built;
  bool dpr_read;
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

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* The strict form's refusal of `feature` of `node`. */
static GLAY_Result fail_refused(GLAY_Error * error, GLAY_Node node, const char * feature) {
  (void)fail(error, GLAY_ERR_UNSUPPORTED, "The tree uses a feature a later Build Order step builds", feature);
  if (error) {
    error->node = node;
  }
  return GLAY_ERR_UNSUPPORTED;
}

GLAY_ContextOptions glay_context_options_default(void) {
  GLAY_ContextOptions o;
  memset(&o, 0, sizeof o);
  o.size = sizeof o;
  o.strict = true;
  return o;
}

/* Every box's style is a reference box generation took; free them, then the tree. */
/* The source container queries read (styled.h): the answers the current styles are computed with. */
static bool cq_content_box(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Metrics * out) {
  const GLAY_Context * c = (const GLAY_Context *)user;
  const CQEntry * e = cq_find(&c->cq_now, element, pseudo);
  if (!e || !e->has_box || !out) {
    return false;
  }
  out->width = e->width;
  out->height = e->height;
  return true;
}

static bool cq_scroll_state(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Scroll_State * out) {
  const GLAY_Context * c = (const GLAY_Context *)user;
  const CQEntry * e = cq_find(&c->cq_now, element, pseudo);
  if (!e || !e->has_state || !out) {
    return false;
  }
  *out = e->state;
  return true;
}

static bool cq_anchored_fallback(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, const GMARK_CSS_String * value,
    bool * matches) {
  const GLAY_Context * c = (const GLAY_Context *)user;
  const CQEntry * e;
  GLAY_AnchoredOption none;
  if (!value || !matches) {
    return false;
  }
  /* Nothing laid out yet: no option is applied. */
  e = cq_find(&c->cq_now, element, pseudo);
  memset(&none, 0, sizeof none);
  *matches = glay__anchored_matches(e && e->has_anchored ? &e->anchored : &none, value->data, value->length);
  return true;
}

/* The context's one copy of a `@position-try` rule's name, so that answers can be kept and compared by address. */
static const char * cq_intern(GLAY_Context * c, const GMARK_CSS_String * name) {
  char * copy, ** grown;
  for (size_t i = 0; i < c->name_count; i++) {
    if (strlen(c->names[i]) == name->length && !memcmp(c->names[i], name->data, name->length)) {
      return c->names[i];
    }
  }
  copy = (char *)c->a->malloc_fn(c->a->ctx, name->length + 1);
  grown = copy ? (char **)c->a->realloc_fn(c->a->ctx, c->names, (c->name_count + 1) * sizeof *grown) : NULL;
  if (!grown) {
    c->a->free_fn(c->a->ctx, copy);
    return NULL;
  }
  memcpy(copy, name->data, name->length);
  copy[name->length] = 0;
  c->names = grown;
  c->names[c->name_count++] = copy;
  return copy;
}

/* The answer of an anchored container: which position option its box is laid out with. */
static bool cq_anchored_entry(GLAY_Context * c, const GLAY_Fragment * f, const GLAY_Box * b, CQEntry * e) {
  const GLAY_PositionState * st = glay__box_position_state(b);
  GMARK_CSS_String name = {NULL, 0};
  e->has_anchored = true;
  if (!st->has_options || !st->placed || st->option == GLAY_POSITION_OPTION_NONE) {
    return true;
  }
  e->anchored.cb_flow = st->containing_flow;
  e->anchored.own = *glay_fragment_flow(f);
  glay__anchored_entry(gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay__box_base_style(b),
                           c->props.position_try_fallbacks),
      st->option, &e->anchored, &name);
  return !name.length || (e->anchored.name = cq_intern(c, &name)) != NULL;
}

static bool cq_push(const GLAY_Allocator * a, CQSnap * s, const CQEntry * e) {
  if (s->n == s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 16;
    CQEntry * grown = (CQEntry *)a->realloc_fn(a->ctx, s->e, cap * sizeof *grown);
    if (!grown) {
      return false;
    }
    s->e = grown;
    s->cap = cap;
  }
  s->e[s->n++] = *e;
  return true;
}

/* A container's answer from its fragment: the content box of a size container's block container (in its own flow,
   given as width and height), and a scroll-state container's scroll state (CSS Conditional 5, 6.3) at the offsets the
   caller's scroll source gives (GLAY_ViewSource; without one, the initial scroll position). A scroll container is
   scrollable past an edge in an axis the user can scroll (`auto` or `scroll`; not `hidden`, 6.3.4: "does not match for
   a overflow: hidden container") where its scrolling area reaches past its scrollport there at the caller's offset: the
   area is its scrollport grown toward the end sides, and toward the block-start side by the overflow content alignment
   makes reachable (glay_fragment_scrolling_area()). `scrolled` is the
   caller's last relative scroll, and the axes it is snapped in, and so whether it is a snap target, the caller's snap
   choice (CSS Scroll Snap 2: a snap target is one "the user-agent has chosen to snap a given snap container to"). A
   sticky container is stuck to the edges it is shifted to stay inside (6.3.1; `stuck`, a physical GMARK_CSS_EDGE_*
   each), and one that is not sticky to none. The root element is no scroll container: its
   `overflow` goes to the viewport, and "the element from which the value is propagated must have a used value for
   overflow of visible" (CSS Overflow 3, 3.3), so "none of the values match" (CSS Conditional 5, 6.3.4) for it, whatever
   the viewport scrolls. */
static void cq_entry(const GLAY_Fragment * f, const GLAY_Box * b, const GLAY_Environment * env, uint32_t types,
    GMARK_CSS_Container_Pseudo pseudo, CQEntry * out) {
  GLAY_LogicalRect cb;
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const GLAY_ViewSource * src = env ? env->view : NULL;
  bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  memset(out, 0, sizeof *out);
  out->node = glay_box_node(b);
  out->pseudo = pseudo;
  if ((types & (GMARK_CSS_CONTAINER_TYPE_SIZE | GMARK_CSS_CONTAINER_TYPE_INLINE_SIZE)) && glay__fragment_content(f, &cb)) {
    /* An inline-size container answers its inline axis only (CSS Conditional 5, 5.1): markup asks it nothing of its
       block size, which its contents decide, so that size is no answer and is given as 0, and a change of it makes
       nothing stale. */
    GLAY_Unit block = (types & GMARK_CSS_CONTAINER_TYPE_SIZE) ? cb.size.block_size : glay_unit_zero();
    /* Unscaled, as markup takes every length of a query (GMARK_CSS_Environment): the used size divided by the
       container's own effective zoom, its "unscaled value" (CSS Viewport 1), so that `cqw` is unscaled as `vw` is and
       the element using it multiplies it by its own zoom. */
    const double zoom = gmark_css_computed_effective_zoom((const GMARK_CSS_Computed_Style *)glay_box_style(b));
    out->has_box = true;
    out->width = glay_unit_to_px(horizontal ? cb.size.inline_size : block) / zoom;
    out->height = glay_unit_to_px(horizontal ? block : cb.size.inline_size) / zoom;
  }
  if (types & GMARK_CSS_CONTAINER_TYPE_SCROLL_STATE) {
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
    GLAY_LogicalRect area;
    out->has_state = true;
    if (sc && sc->scroll_container) {
      GLAY_ScrollState at;
      memset(&at, 0, sizeof at);
      at.size = sizeof at;
      if (!src || !src->state || src->size < offsetof(GLAY_ViewSource, state) + sizeof src->state ||
          !src->state(src->user, out->node, (int)glay_box_pseudo(b), &at)) {
        memset(&at, 0, sizeof at);
      }
      out->state.scroll_container = true;
      out->state.scrolled = at.scrolled & (GMARK_CSS_EDGE_TOP | GMARK_CSS_EDGE_RIGHT | GMARK_CSS_EDGE_BOTTOM | GMARK_CSS_EDGE_LEFT);
      if (glay_fragment_scrolling_area(f, &area)) {
        const bool user[2] = {sc->inline_axis == GLAY_OVERFLOW_AUTO || sc->inline_axis == GLAY_OVERFLOW_SCROLL,
            sc->block_axis == GLAY_OVERFLOW_AUTO || sc->block_axis == GLAY_OVERFLOW_SCROLL};
        /* The room the area leaves on each side of the scrollport at the initial scroll position: before it, what the
           fragment's reaches say (glay_fragment_scrolling_area()). The caller's offset is from that position, taken within
           the room. */
        bool clamped = false; /* a saturated difference still compares as the room it is */
        const GLAY_Unit before[2] = {glay_unit_sub(sc->scrollport.offset.inline_offset, area.offset.inline_offset, &clamped),
            glay_unit_sub(sc->scrollport.offset.block_offset, area.offset.block_offset, &clamped)};
        const GLAY_Unit after[2] = {
            glay_unit_sub(glay_unit_add(area.offset.inline_offset, area.size.inline_size, &clamped),
                glay_unit_add(sc->scrollport.offset.inline_offset, sc->scrollport.size.inline_size, &clamped), &clamped),
            glay_unit_sub(glay_unit_add(area.offset.block_offset, area.size.block_size, &clamped),
                glay_unit_add(sc->scrollport.offset.block_offset, sc->scrollport.size.block_size, &clamped), &clamped)};
        const GLAY_Unit offset[2] = {at.inline_offset, at.block_offset};
        for (int a = 0; a < 2; a++) {
          if (!user[a]) {
            continue;
          }
          if (glay_unit_cmp(offset[a], after[a]) < 0) {
            out->state.scrollable |= 1u << (unsigned)(a == 0 ? gmark_css_flow_inline_side(flow, true) : gmark_css_flow_block_side(flow, true));
          }
          if (glay_unit_cmp(glay_unit_add(offset[a], before[a], &clamped), glay_unit_zero()) > 0) {
            out->state.scrollable |= 1u << (unsigned)(a == 0 ? gmark_css_flow_inline_side(flow, false) : gmark_css_flow_block_side(flow, false));
          }
        }
      }
    }
    if (src && src->snapped && src->size >= offsetof(GLAY_ViewSource, snapped) + sizeof src->snapped) {
      out->state.snapped = src->snapped(src->user, out->node, (int)glay_box_pseudo(b)) & (GMARK_CSS_SNAP_AXIS_X | GMARK_CSS_SNAP_AXIS_Y);
      out->state.snap_target = out->state.snapped != 0;
    }
  }
}

/* Whether a box may be a query container: an element's own (its principal box), or a details' ::details-content
   (markup's GMARK_CSS_CONTAINER_DETAILS_CONTENT); no other pseudo-element is one. */
static bool cq_box(const GLAY_Box * b) {
  return glay_box_pseudo(b) == GLAY_PSEUDO_NONE || glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT;
}

/* A walk of a fragment tree on a stack of its own, so that a tree of any depth takes no more of the C stack than one
   fragment (design.md §1). In preorder: a fragment, then each child's subtree in order. */
typedef struct FragmentWalk {
  const GLAY_Fragment ** items;
  size_t n, cap;
} FragmentWalk;

static bool walk_children(const GLAY_Allocator * a, FragmentWalk * w, const GLAY_Fragment * f) {
  size_t count = glay_fragment_child_count(f);
  if (count > w->cap - w->n) {
    size_t cap = w->cap ? w->cap : 64;
    while (count > cap - w->n) {
      if (cap > SIZE_MAX / 2 / sizeof *w->items) {
        return false;
      }
      cap *= 2;
    }
    const GLAY_Fragment ** grown = (const GLAY_Fragment **)a->realloc_fn(a->ctx, w->items, cap * sizeof *grown);
    if (!grown) {
      return false;
    }
    w->items = grown;
    w->cap = cap;
  }
  for (size_t i = count; i-- > 0;) {
    w->items[w->n++] = glay_fragment_child(f, i);
  }
  return true;
}

/* How far sticky positioning shifts fragments, at the scroll source's offsets. */
typedef struct CQShifts {
  GLAY_StickyShift * items;
  size_t count, cap;
} CQShifts;

/* Adds what the scroll container `f` shifts below it, where the caller has scrolled `node`'s box. */
static GLAY_Result cq_shifts(GLAY_Context * c, const GLAY_Fragment * f, const void * node, int pseudo,
    const GLAY_Environment * env, CQShifts * out, GLAY_Error * error) {
  const GLAY_ViewSource * src = env ? env->view : NULL;
  GLAY_ScrollState at;
  size_t count = 0;
  GLAY_Result r;
  memset(&at, 0, sizeof at);
  at.size = sizeof at;
  if ((r = glay_fragment_sticky_shifts(f, NULL, NULL, 0, &count, error)) != GLAY_OK || !count) {
    return r;
  }
  if (src && src->size >= offsetof(GLAY_ViewSource, state) + sizeof src->state && src->state && node &&
      !src->state(src->user, node, pseudo, &at)) {
    memset(&at, 0, sizeof at);
    at.size = sizeof at;
  }
  if (out->count + count > out->cap) {
    size_t grown = out->cap ? out->cap * 2 : 16;
    GLAY_StickyShift * bigger;
    grown = grown < out->count + count ? out->count + count : grown;
    bigger = grown > SIZE_MAX / sizeof *bigger ? NULL
        : (GLAY_StickyShift *)c->a->realloc_fn(c->a->ctx, out->items, grown * sizeof *bigger);
    if (!bigger) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping sticky shifts", NULL);
    }
    out->items = bigger;
    out->cap = grown;
  }
  r = glay_fragment_sticky_shifts(f, &at, out->items + out->count, count, &count, error);
  out->count += count;
  return r;
}

/* The edges a fragment is stuck to: those its shift keeps it inside. */
static uint32_t cq_stuck(const CQShifts * shifts, const GLAY_Fragment * f) {
  GLAY_Unit x = glay_unit_zero(), y = glay_unit_zero();
  bool clamped = false;
  uint32_t edges = 0;
  for (size_t i = 0; i < shifts->count; i++) {
    if (shifts->items[i].fragment == f) {
      x = glay_unit_add(x, shifts->items[i].x, &clamped);
      y = glay_unit_add(y, shifts->items[i].y, &clamped);
    }
  }
  if (glay_unit_cmp(x, glay_unit_zero())) {
    edges |= glay_unit_cmp(x, glay_unit_zero()) > 0 ? GMARK_CSS_EDGE_LEFT : GMARK_CSS_EDGE_RIGHT;
  }
  if (glay_unit_cmp(y, glay_unit_zero())) {
    edges |= glay_unit_cmp(y, glay_unit_zero()) > 0 ? GMARK_CSS_EDGE_TOP : GMARK_CSS_EDGE_BOTTOM;
  }
  return edges;
}

/* The answer of one fragment's box, where it is a container. */
static GLAY_Result cq_collect_one(GLAY_Context * c, const GLAY_Fragment * f, const GLAY_Environment * env,
    const CQShifts * shifts, CQSnap * out, GLAY_Error * error) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && !glay_box_anonymous(b) && cq_box(b) && glay_box_node(b) && glay_box_style(b)) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    GMARK_CSS_Container_Info info;
    uint32_t types;
    if (gmark_css_container_info(style, &info) != GMARK_CSS_OK) {
      return fail(error, GLAY_ERR_INTERNAL, "markup could not read a computed container-type", "container-type");
    }
    types = info.types & CQ_TYPES;
    if (types) {
      CQEntry e;
      cq_entry(f, b, env, types,
          glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT ? GMARK_CSS_CONTAINER_DETAILS_CONTENT : GMARK_CSS_CONTAINER_NO_PSEUDO, &e);
      if (types & GMARK_CSS_CONTAINER_TYPE_SCROLL_STATE) {
        e.state.sticky = glay__position(&c->props, style) == GLAY_POSITION_STICKY;
        e.state.stuck = cq_stuck(shifts, f);
      }
      if (((types & GMARK_CSS_CONTAINER_TYPE_ANCHORED) && !cq_anchored_entry(c, f, b, &e)) || !cq_push(c->a, out, &e)) {
        return fail(error, GLAY_ERR_OOM, "Out of memory keeping a query container's answer", NULL);
      }
    }
  }
  return GLAY_OK;
}

/* The answers of the containers in a layout's fragments, unsorted (cq_sort()). */
static GLAY_Result cq_collect(GLAY_Context * c, const GLAY_Fragment * f, const GLAY_Environment * env, CQSnap * out, GLAY_Error * error) {
  FragmentWalk w = {NULL, 0, 0};
  CQShifts shifts = {NULL, 0, 0};
  const GLAY_Fragment * top = f;
  GLAY_Result r = GLAY_OK;
  while (f) {
    /* A scroll container before what is in it: its shifts are known where they are asked for. The top fragment is
       the initial containing block's, scrolled as the root element says. */
    const GLAY_Box * b = glay_fragment_box(f);
    if (glay_fragment_scroll(f)) {
      const void * node = b ? glay_box_node(b) : NULL;
      if (f == top && b && glay_box_first_child(b)) {
        node = glay_box_node(glay_box_first_child(b));
      }
      if ((r = cq_shifts(c, f, node, b && glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT
                   : GLAY_PSEUDO_NONE, env, &shifts, error)) != GLAY_OK) {
        break;
      }
    }
    if ((r = cq_collect_one(c, f, env, &shifts, out, error)) != GLAY_OK) {
      break;
    }
    if (!walk_children(c->a, &w, f)) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory walking the query containers' fragments", NULL);
      break;
    }
    f = w.n ? w.items[--w.n] : NULL;
  }
  c->a->free_fn(c->a->ctx, shifts.items);
  c->a->free_fn(c->a->ctx, w.items);
  return r;
}

/* Sort the answers by node, keeping one for each: an element has more than one fragment only as an inline box split
   across lines, whose answers are all alike (no content box, no scroll container). */
static void cq_sort(CQSnap * s) {
  size_t k = 0;
  if (s->n > 1) {
    qsort(s->e, s->n, sizeof *s->e, cq_order);
  }
  for (size_t i = 0; i < s->n; i++) {
    if (!k || s->e[k - 1].node != s->e[i].node || s->e[k - 1].pseudo != s->e[i].pseudo) {
      s->e[k++] = s->e[i];
    }
  }
  s->n = k;
}

/* Release the styles of box `top`, of the boxes in it, and of their line twins' (glay__box_line_twin()), which the
   context owns. */
static void free_styles(GLAY_Box * top) {
  for (GLAY_Box * b = top; b;) {
    GLAY_Box * next = glay_box_first_child(b);
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay__box_base_style(b)));
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay__box_line_style(b)));
    if (glay__box_replaced(b)) {
      gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay__box_replaced(b)->content_style));
    }
    if (glay__box_line_twin(b)) {
      free_styles(glay__box_line_twin(b));
    }
    while (!next && b && b != top) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
}

static void free_boxes(GLAY_Context * c) {
  GLAY_Box * b;
  if (!c->boxes) {
    return;
  }
  b = glay_box_tree_root(c->boxes);
  if (b) {
    free_styles(b);
  }
  {
    GLAY_BoxCounts * n = glay__box_tree_counts(c->boxes);
    c->retired.layouts += n->layouts;
    c->retired.hits += n->hits;
    c->retired.measures += n->measures;
    c->retired.measure_hits += n->measure_hits;
  }
  glay_box_tree_destroy(c->boxes);
  c->boxes = NULL;
  c->twin_count = 0;
  c->parented = false;
  map_clear(c->a, &c->map);
  glay__inline_parts_clear(&c->inl);
  glay__inline_first_lines_clear(&c->inl);
  c->refusal_count = 0;
  seen_clear(c->a, &c->typo);
  gmark_css_computed_free(c->fl_style);
  c->fl_style = NULL;
  c->fl_punct = NULL;
  c->fl_more = NULL;
  gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(c->viewport_data.style));
  c->viewport_data.style = NULL;
  c->viewport_data.source = NULL;
}

GLAY_Result glay_context_create(const GLAY_ContextOptions * options, GLAY_Context ** out, GLAY_Error * error) {
  GLAY_Context * c;
  const GLAY_Allocator * a;
  GLAY_Result r;
  if (!options || !out) {
    return fail(error, GLAY_ERR_INVALID, "A context needs options and somewhere to go", options ? "out" : "options");
  }
  if (options->size < offsetof(GLAY_ContextOptions, mode) + sizeof(options->mode)) {
    return fail(error, GLAY_ERR_INVALID, "The options' size is smaller than the struct as first published", "size");
  }
  if (!options->tree) {
    return fail(error, GLAY_ERR_INVALID, "A context needs a styled tree", "tree");
  }
  if (!options->registry) {
    return fail(error, GLAY_ERR_INVALID, "A context needs the registry its styles are computed with", "registry");
  }
  if (!options->strict && !options->refused) {
    return fail(error, GLAY_ERR_INVALID, "The reporting form needs a callback for its refusals", "refused");
  }
  if ((int)options->mode < (int)GLAY_DOCUMENT_NO_QUIRKS || (int)options->mode > (int)GLAY_DOCUMENT_QUIRKS) {
    return fail(error, GLAY_ERR_INVALID, "The document mode is outside the enumeration", "mode");
  }
  if ((r = glay_styled_tree_check(options->tree, error)) != GLAY_OK) {
    return r;
  }
  if (options->mode == GLAY_DOCUMENT_QUIRKS && !glay_styled_tree_has(options->tree, GLAY_STYLED_CB_HTML_NAME)) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "Quirks mode's quirks name the html and body elements, and the tree cannot",
        "html_name");
  }
  a = options->allocator ? options->allocator : glay_allocator_default();
  c = (GLAY_Context *)a->calloc_fn(a->ctx, 1, sizeof *c);
  if (!c) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
  }
  c->a = a;
  c->tree = options->tree;
  c->registry = options->registry;
  c->strict = options->strict;
  c->mode = options->mode;
  c->refused = options->refused;
  c->refused_user = options->refused_user;
  c->metrics = options->size >= offsetof(GLAY_ContextOptions, font_metrics) + sizeof(options->font_metrics)
                   ? options->font_metrics
                   : NULL;
  if ((r = glay_limits_resolve(options->limits, &c->limits, error)) != GLAY_OK ||
      (r = glay__flow_props_init(&c->props, c->registry, error)) != GLAY_OK ||
      (r = glay_refusal_check_create(c->registry, a, &c->check, error)) != GLAY_OK) {
    a->free_fn(a->ctx, c);
    return r;
  }
  if ((r = glay__inline_env_init(&c->inl, c->registry, &c->props,
           options->size >= offsetof(GLAY_ContextOptions, fonts) + sizeof(options->fonts) ? options->fonts : NULL, &c->limits, a,
           error)) != GLAY_OK) {
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  /* The Quirks Mode Standard's line height quirks: in quirks and limited-quirks mode alike, as both name them. */
  c->inl.line_quirks = c->mode != GLAY_DOCUMENT_NO_QUIRKS;
  if (options->size >= offsetof(GLAY_ContextOptions, sa_break_user) + sizeof(options->sa_break_user)) {
    c->inl.sa_given = options->sa_break_at;
    c->inl.sa_given_user = options->sa_break_user;
  }
  c->inl.tree = c->tree;
  if (options->size >= offsetof(GLAY_ContextOptions, hyphenation_count) + sizeof(options->hyphenation_count) &&
      (r = glay__hyphenation_init(&c->inl.hyph, options->hyphenation, options->hyphenation_count, a, error)) != GLAY_OK) {
    glay__inline_env_free(&c->inl);
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  if ((r = glay__counters_create(a, &c->counters, error)) != GLAY_OK) {
    glay__inline_env_free(&c->inl);
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  /* The inherited properties of the ledger's layout and inline entries: a restyle that changes one reaches the boxes
     of the element's descendants, which keep their own styles, so it rebuilds. */
  c->inherited = (GMARK_CSS_Property_Id *)a->calloc_fn(a->ctx, glay_property_ledger_count() + 1, sizeof *c->inherited);
  if (!c->inherited) {
    glay__counters_destroy(c->counters);
    glay__inline_env_free(&c->inl);
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
  }
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    GMARK_CSS_Property_Info info;
    GMARK_CSS_Property_Id id;
    if (e->alias_of || (e->role != GLAY_PROPERTY_LAYOUT && e->role != GLAY_PROPERTY_INLINE)) {
      continue;
    }
    id = gmark_css_registry_find_property(c->registry, e->name, strlen(e->name));
    if (id != GMARK_CSS_PROPERTY_NONE && gmark_css_registry_property_info(c->registry, id, &info) &&
        info.inherited == GMARK_CSS_INHERIT_YES) {
      c->inherited[c->inherited_count++] = id;
    }
  }
  for (int f = 0; f < 3; f++) {
    static const char * const names[3][3] = {
        {"block", "flow-root", "root"},
        {"block (the html element fills the viewport)", "flow-root (the html element fills the viewport)",
            "root (the html element fills the viewport)"},
        {"block (the body element fills the html element)", "flow-root (the body element fills the html element)",
            "root (the body element fills the html element)"},
    };
    for (int i = 0; i < 3; i++) {
      c->block_data[f][i].props = &c->props;
      c->block_data[f][i].inl = &c->inl;
      c->block_data[f][i].independent = i >= 1;
      c->block_data[f][i].principal = i == 2;
      c->block_data[f][i].quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
      c->block_data[f][i].fill = (GLAY_FillQuirk)f;
      c->block_data[f][i].viewport = &c->viewport_data;
      c->block_modes[f][i].name = names[f][i];
      c->block_modes[f][i].step = glay__block_step;
      c->block_modes[f][i].release = glay__block_release;
      c->block_modes[f][i].ctx = &c->block_data[f][i];
      c->flex_data[f][i] = c->block_data[f][i];
      c->flex_data[f][i].independent = true;
      c->flex_data[f][i].flex = true;
      c->flex_modes[f][i] = c->block_modes[f][i];
      c->flex_modes[f][i].name = "flex";
      c->flex_modes[f][i].ctx = &c->flex_data[f][i];
      c->grid_data[f][i] = c->flex_data[f][i];
      c->grid_data[f][i].grid = true;
      c->grid_modes[f][i] = c->flex_modes[f][i];
      c->grid_modes[f][i].name = "grid";
      c->grid_modes[f][i].ctx = &c->grid_data[f][i];
    }
  }
  c->embedded_data = c->block_data[0][2];
  c->embedded_data.embedded = true;
  c->embedded_mode = c->block_modes[0][2];
  c->embedded_mode.name = "root in a fixed containing block";
  c->embedded_mode.ctx = &c->embedded_data;
  c->viewport_mode.name = "initial containing block";
  c->viewport_mode.step = glay__viewport_step;
  c->viewport_mode.release = glay__viewport_release;
  c->viewport_data.props = &c->props;
  c->viewport_data.inl = &c->inl;
  c->viewport_mode.ctx = &c->viewport_data;
  c->inl.atomic_data.viewport = &c->viewport_data;
  c->inl.atomic_flex_data.viewport = &c->viewport_data;
  c->inl.atomic_grid_data.viewport = &c->viewport_data;
  c->anon_data.props = &c->props;
  c->anon_data.inl = &c->inl;
  c->anon_data.anonymous = true;
  c->anon_data.quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
  c->anon_mode.name = "anonymous block";
  c->anon_mode.step = glay__block_step;
  c->anon_mode.release = glay__block_release;
  c->anon_mode.ctx = &c->anon_data;
  c->marker_data.props = &c->props;
  c->marker_data.inl = &c->inl;
  c->marker_data.independent = true;
  c->marker_data.quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
  c->marker_mode.name = "list marker (outside)";
  c->marker_mode.step = glay__block_step;
  c->marker_mode.release = glay__block_release;
  c->marker_mode.ctx = &c->marker_data;
  c->cq = glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CONTAINERS) &&
          glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CONTAINER_READS) &&
          glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CONTAINER_STYLE);
  c->cq_source.size = sizeof c->cq_source;
  c->cq_source.user = c;
  c->cq_source.content_box = cq_content_box;
  c->cq_source.scroll_state = cq_scroll_state;
  c->cq_source.anchored_fallback = cq_anchored_fallback;
  c->rebuild = true;
  c->strict_diagnostics = options->size >= offsetof(GLAY_ContextOptions, strict_diagnostics) + sizeof(options->strict_diagnostics) &&
                          options->strict_diagnostics;
  c->lay_out_skipped = options->size >= offsetof(GLAY_ContextOptions, lay_out_skipped_contents) +
                                            sizeof(options->lay_out_skipped_contents) &&
                       options->lay_out_skipped_contents;
  {
    const char * text = options->size >= offsetof(GLAY_ContextOptions, details_summary) + sizeof(options->details_summary) &&
                                options->details_summary
                            ? options->details_summary
                            : "Details";
    c->summary_length = strlen(text);
    c->summary_text = (char *)a->malloc_fn(a->ctx, c->summary_length + 1);
    if (!c->summary_text) {
      glay_context_destroy(c);
      return fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
    }
    memcpy(c->summary_text, text, c->summary_length + 1);
  }
  *out = c;
  return GLAY_OK;
}

void glay_context_destroy(GLAY_Context * c) {
  if (!c) {
    return;
  }
  free_boxes(c);
  seen_clear(c->a, &c->typo);
  glay__inline_env_free(&c->inl);
  glay_refusal_check_destroy(c->check);
  glay__counters_destroy(c->counters);
  c->a->free_fn(c->a->ctx, c->inherited);
  c->a->free_fn(c->a->ctx, c->restyled);
  c->a->free_fn(c->a->ctx, c->top);
  c->a->free_fn(c->a->ctx, c->twin_blocks);
  c->a->free_fn(c->a->ctx, c->runin);
  c->a->free_fn(c->a->ctx, (void *)c->runin_text);
  c->a->free_fn(c->a->ctx, c->runin_before);
  c->a->free_fn(c->a->ctx, c->fl_nest);
  c->a->free_fn(c->a->ctx, c->frames);
  c->a->free_fn(c->a->ctx, c->scan);
  c->a->free_fn(c->a->ctx, c->summary_text);
  c->a->free_fn(c->a->ctx, c->refusals);
  c->a->free_fn(c->a->ctx, c->reported);
  c->a->free_fn(c->a->ctx, c->cq_now.e);
  c->a->free_fn(c->a->ctx, c->cq_prev.e);
  c->a->free_fn(c->a->ctx, c->cq_next.e);
  c->a->free_fn(c->a->ctx, c->asked);
  c->a->free_fn(c->a->ctx, c->remember);
  c->a->free_fn(c->a->ctx, c->scrolls.items);
  c->a->free_fn(c->a->ctx, c->choices);
  for (size_t i = 0; i < c->name_count; i++) {
    c->a->free_fn(c->a->ctx, c->names[i]);
  }
  c->a->free_fn(c->a->ctx, c->names);
  c->a->free_fn(c->a->ctx, c);
}

GLAY_ContextStats glay_context_stats(const GLAY_Context * c) {
  GLAY_ContextStats s;
  memset(&s, 0, sizeof s);
  if (c) {
    s.box_builds = c->box_builds;
    s.layouts = c->retired.layouts;
    s.cache_hits = c->retired.hits;
    s.measures = c->retired.measures;
    s.measure_hits = c->retired.measure_hits;
    s.sa_dictionaries = c->inl.sa_made;
    s.container_passes = c->cq_passes;
    if (c->boxes) {
      const GLAY_BoxCounts * n = glay__box_tree_counts(c->boxes);
      s.layouts += n->layouts;
      s.cache_hits += n->hits;
      s.measures += n->measures;
      s.measure_hits += n->measure_hits;
    }
  }
  return s;
}

/* ---- refusals ---- */

static bool values_equal(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b);

/* The `feature` of a kept entry that is not a refusal but a diagnostic (GLAY_DIAG_MISSING_MEASURE), kept with them so
   that a change of the tree drops and finds it as it does them. Known by its address. */
static const char kMissingMeasure[] = "a replaced element nothing measured";

/* Keep one refusal or diagnostic of the box tree being made. */
static GLAY_Result keep(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  if (c->refusal_count == c->refusal_cap) {
    size_t cap = c->refusal_cap ? c->refusal_cap * 2 : 16;
    GLAY_Refusal * grown = (GLAY_Refusal *)c->a->realloc_fn(c->a->ctx, c->refusals, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a refusal", NULL);
    }
    c->refusals = grown;
    c->refusal_cap = cap;
  }
  c->refusals[c->refusal_count].node = node;
  c->refusals[c->refusal_count].pseudo = pseudo;
  c->refusals[c->refusal_count].feature = feature;
  c->refusals[c->refusal_count].step = step;
  c->refusal_count++;
  return GLAY_OK;
}

/* The first refusal kept, the diagnostics passed over; NULL with none. */
static const GLAY_Refusal * first_refusal(const GLAY_Context * c) {
  for (size_t i = 0; i < c->refusal_count; i++) {
    if (c->refusals[i].feature != kMissingMeasure) {
      return &c->refusals[i];
    }
  }
  return NULL;
}

/* One refusal: the strict form fails with it; the reporting form keeps it (reported at each layout). */
static GLAY_Result refuse(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  if (c->quiet) {
    return GLAY_OK;
  }
  if (c->strict && !c->cq) {
    return fail_refused(error, node, feature);
  }
  /* With container queries the strict form keeps it too: a style read before its containers' boxes were laid out may
     not be the style the layout ends with, so it fails on the first refusal of the box tree it ends with
     (glay_context_layout()). One found at two sites is kept twice, and reported once (report()). */
  return keep(c, node, pseudo, feature, step, error);
}

/* The hash of a refusal: its node and feature (FNV-1a), the feature by content, since two sites may name one feature in
   two copies of its text. Its pseudo-element is compared, not hashed. */
static size_t refusal_hash(const GLAY_Refusal * rf) {
  uint64_t h = 14695981039346656037u;
  uintptr_t node = (uintptr_t)rf->node;
  for (size_t i = 0; i < sizeof node; i++) {
    h = (h ^ (uint8_t)(node >> (8 * i))) * 1099511628211u;
  }
  for (const char * t = rf->feature; *t; t++) {
    h = (h ^ (uint8_t)*t) * 1099511628211u;
  }
  return (size_t)h;
}

/* Report refusal `rf` to the caller unless this layout has reported it already (GLAY_Context::reported): a refusal is
   one of its node, pseudo-element and feature (whose text names one step wherever it is found), which box generation, a
   container query and the layout may each find, and each box of a node (an atomic inline and its line twin, the parts
   of a split inline box) again. */
static GLAY_Result report(GLAY_Context * c, const GLAY_Refusal * rf, GLAY_Error * error) {
  size_t at;
  if ((c->reported_count + 1) * 2 > c->reported_cap) {
    size_t cap = c->reported_cap ? c->reported_cap * 2 : 64;
    GLAY_Refusal * grown;
    if (cap > SIZE_MAX / 2 / sizeof *grown ||
        !(grown = (GLAY_Refusal *)c->a->calloc_fn(c->a->ctx, cap, sizeof *grown))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping the refusals reported", NULL);
    }
    for (size_t i = 0; i < c->reported_cap; i++) {
      if (c->reported[i].feature) {
        for (at = refusal_hash(&c->reported[i]) & (cap - 1); grown[at].feature; at = (at + 1) & (cap - 1)) {
        }
        grown[at] = c->reported[i];
      }
    }
    c->a->free_fn(c->a->ctx, c->reported);
    c->reported = grown;
    c->reported_cap = cap;
  }
  for (at = refusal_hash(rf) & (c->reported_cap - 1); c->reported[at].feature; at = (at + 1) & (c->reported_cap - 1)) {
    const GLAY_Refusal * k = &c->reported[at];
    if (k->node == rf->node && k->pseudo == rf->pseudo && strcmp(k->feature, rf->feature) == 0) {
      return GLAY_OK;
    }
  }
  c->reported[at] = *rf;
  c->reported_count++;
  c->refused(c->refused_user, rf);
  return GLAY_OK;
}

typedef struct LedgerWalk {
  GLAY_Context * c;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  const GMARK_CSS_Computed_Style * style;
  const GMARK_CSS_Computed_Style * base; /* NULL, or a style whose values the refused ones must differ from */
  int roles; /* which roles it refuses: LEDGER_LAYOUT, LEDGER_INLINE */
  GLAY_Result status;
  GLAY_Error * error;
} LedgerWalk;

enum { LEDGER_LAYOUT = 1, LEDGER_INLINE = 2, LEDGER_ITEM = 4 }; /* LEDGER_ITEM: of a flex item */

/* Whether a property places a box in its parent (CSS Positioned Layout 3, CSS 2 §9.5): none of them applies to the
   root of a layout in a fixed containing block, whose rectangle is its placement (SVG 2, 12.2: a `foreignObject`'s
   positioning rectangle). */
static bool places_in_parent(const char * name) {
  static const char * const names[] = {"position", "float", "clear", "top", "right", "bottom", "left",
      "inset-block-start", "inset-block-end", "inset-inline-start", "inset-inline-end"};
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    if (strcmp(name, names[i]) == 0) {
      return true;
    }
  }
  return false;
}

/* ---- the top layer (CSS Positioned Layout 4) ---- */

typedef struct TopElement {
  GLAY_Node node;
  uint32_t index; /* in the tree's order */
} TopElement;

static int by_top_node(const void * a, const void * b) {
  uintptr_t x = (uintptr_t)((const TopElement *)a)->node, y = (uintptr_t)((const TopElement *)b)->node;
  return (x > y) - (x < y);
}

/* The index of `n` in the top layer, from 1; 0 for one that is not in it. */
static uint32_t top_index(const GLAY_Context * c, GLAY_Node n) {
  TopElement key = {n, 0};
  const TopElement * found = c->top_count
      ? (const TopElement *)bsearch(&key, c->top, c->top_count, sizeof *c->top, by_top_node)
      : NULL;
  return found ? found->index + 1 : 0;
}

/* The tree's top layer, read into the context. */
static GLAY_Result top_read(GLAY_Context * c, GLAY_Error * error) {
  c->top_count = 0;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_TOP_LAYER)) {
    return GLAY_OK;
  }
  for (size_t i = 0;; i++) {
    GLAY_Node n = c->tree->top_layer(c->tree->user, i);
    if (!n) {
      break;
    }
    if ((uint64_t)i >= c->limits.max_boxes || i >= UINT32_MAX / 4) {
      return fail(error, GLAY_ERR_LIMIT, "The top layer holds more elements than the box limit allows", "max_boxes");
    }
    if (c->top_count == c->top_cap) {
      size_t cap = c->top_cap ? c->top_cap * 2 : 8;
      TopElement * grown = (TopElement *)c->a->realloc_fn(c->a->ctx, c->top, cap * sizeof *grown);
      if (!grown) {
        return fail(error, GLAY_ERR_OOM, "Out of memory reading the top layer", NULL);
      }
      c->top = grown;
      c->top_cap = cap;
    }
    c->top[c->top_count].node = n;
    c->top[c->top_count].index = (uint32_t)i;
    c->top_count++;
  }
  if (c->top_count > 1) {
    qsort(c->top, c->top_count, sizeof *c->top, by_top_node);
  }
  for (size_t i = 1; i < c->top_count; i++) {
    if (c->top[i].node == c->top[i - 1].node) {
      return fail(error, GLAY_ERR_INVALID, "The top layer holds an element twice", "top_layer");
    }
  }
  return GLAY_OK;
}

/* Whether the top layer differs from what the boxes were made with. */
static bool top_changed(const GLAY_Context * c) {
  size_t i = 0;
  GLAY_Node n;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_TOP_LAYER)) {
    return false;
  }
  for (; (n = c->tree->top_layer(c->tree->user, i)) != NULL; i++) {
    if (i >= c->top_count || top_index(c, n) != i + 1) {
      return true;
    }
  }
  return i != c->top_count;
}

/* Whether element `n` of style `style` is rendered in the top layer: it is in it and its `overlay` is `auto`. Its
   index from 1, else 0. */
static uint32_t top_rendered(const GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style) {
  uint32_t at = top_index(c, n);
  return at && glay__is_keyword(gmark_css_computed_root(style, c->props.overlay), "auto") ? at : 0;
}

/* A ledger refusal of a layout property, or of an inline one: an inline property is read where a style is set in an
   inline formatting context (a block container with inline content, an inline box, text), so a block box with no
   inline content reads none of them. */
static bool ledger_refused(void * user, const GLAY_PropertyEntry * e) {
  LedgerWalk * w = (LedgerWalk *)user;
  if (!((e->role == GLAY_PROPERTY_LAYOUT && (w->roles & LEDGER_LAYOUT)) ||
          (e->role == GLAY_PROPERTY_INLINE && (w->roles & LEDGER_INLINE)))) {
    return true;
  }
  if (w->c->embedded && w->pseudo == GLAY_PSEUDO_NONE && w->node == w->c->tree->root(w->c->tree->user) &&
      places_in_parent(e->name)) {
    return true; /* an embedded root is placed by the rectangle it is given, not by these */
  }
  if ((strcmp(e->name, "float") == 0 || strcmp(e->name, "clear") == 0)) {
    if (w->roles & LEDGER_ITEM) {
      return true; /* neither applies to a flex item (CSS Flexbox 1, 4) */
    }
    GLAY_Position position = glay__position(&w->c->props, w->style);
    if (position == GLAY_POSITION_ABSOLUTE || position == GLAY_POSITION_FIXED) {
      return true; /* `float` computes to none on an out-of-flow box (CSS 2 §9.7), and no float is in its way */
    }
  }
  if (w->base) {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(w->c->registry, e->name, strlen(e->name));
    if (id == GMARK_CSS_PROPERTY_NONE || values_equal(gmark_css_computed_root(w->style, id), gmark_css_computed_root(w->base, id))) {
      return true; /* the originating element's own value, refused (or not) where it is */
    }
  }
  w->status = refuse(w->c, w->node, w->pseudo, e->name, e->steps, w->error);
  return w->status == GLAY_OK;
}

static GLAY_Result ledger_over(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Computed_Style * base, int roles, GLAY_Error * error) {
  LedgerWalk w;
  GLAY_Result r;
  w.c = c;
  w.node = node;
  w.pseudo = pseudo;
  w.style = style;
  w.base = base;
  w.roles = roles;
  w.status = GLAY_OK;
  w.error = error;
  if ((r = glay_refusal_check_style(c->check, style, ledger_refused, &w, NULL, error)) != GLAY_OK) {
    return r;
  }
  return w.status;
}

static GLAY_Result ledger(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, int roles,
    GLAY_Error * error) {
  return ledger_over(c, node, pseudo, style, NULL, roles, error);
}

/* inline layout's checks refuse through here */
typedef struct InlineRefusal {
  GLAY_Context * c;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
} InlineRefusal;

static GLAY_Result inline_refuse(void * user, const char * feature, const char * step, GLAY_Error * error) {
  InlineRefusal * ir = (InlineRefusal *)user;
  return refuse(ir->c, ir->node, ir->pseudo, feature, step, error);
}

/* The same for a box's style on a first formatted line, checked after its own (line_check()): what its own style was
   refused for, which a property the line does not change refuses again, is not kept twice. */
static GLAY_Result line_refuse(void * user, const char * feature, const char * step, GLAY_Error * error) {
  InlineRefusal * ir = (InlineRefusal *)user;
  for (size_t i = 0; i < ir->c->refusal_count; i++) {
    const GLAY_Refusal * k = &ir->c->refusals[i];
    if (k->node == ir->node && k->pseudo == ir->pseudo && strcmp(k->feature, feature) == 0 && strcmp(k->step, step) == 0) {
      return GLAY_OK;
    }
  }
  return refuse(ir->c, ir->node, ir->pseudo, feature, step, error);
}

/* Box `q`'s style on a first formatted line, `line`, checked as inline layout checks a style it sets text in (its font,
   sizes and spacing, its text properties, alternates and emphasis marks: glay__inline_check_style()), where it is not
   the box's own (`node` and `pseudo` name it: the ::first-line's for the root inline box). */
static GLAY_Result line_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GLAY_Box * q,
    const GMARK_CSS_Computed_Style * line, GLAY_Error * error) {
  InlineRefusal ir;
  bool settable = false;
  if (!line || line == (const GMARK_CSS_Computed_Style *)glay_box_style(q)) {
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = node;
  ir.pseudo = pseudo;
  return glay__inline_check_style(&c->inl, line, line_refuse, &ir, &settable, error);
}

/* `hyphens: auto` on the style of element `node` (or a pseudo-element of it), in a language the context has no
   hyphenation patterns for (text.c). An anonymous box's language is its parent element's, which is checked there. */
static GLAY_Lang node_lang(const GLAY_Context * c, GLAY_Node node) {
  GLAY_Lang lang = {NULL, 0};
  if (node && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_LANG)) {
    lang.tag = c->tree->lang(c->tree->user, node, &lang.length);
    if (!lang.tag || !lang.length) {
      lang.tag = NULL;
      lang.length = 0;
    }
  }
  return lang;
}

/* The patterns for the language of the element `node` whose style is `style`, which its text is hyphenated with under
   `hyphens: auto` (each span by its own language's, inline.c, hyphenators_make()): refused, step `-`, where none were
   given for it. */
static GLAY_Result hyphens_check(GLAY_Context * c, GLAY_Node node, const GMARK_CSS_Computed_Style * style, InlineRefusal * ir,
    GLAY_Error * error) {
  if (!node) {
    return GLAY_OK;
  }
  return glay__text_check_hyphens(&c->inl.t, &c->inl.hyph, style, node_lang(c, node), inline_refuse, ir, error);
}

/* A block container's style set as an inline formatting context's root inline box: its inline properties and what
   its paragraph takes. `*settable` false: its inline content cannot be set (refused). */
static GLAY_Result container_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, bool * settable, GLAY_Error * error) {
  InlineRefusal ir;
  GLAY_Result r;
  ir.c = c;
  ir.node = node;
  ir.pseudo = pseudo;
  *settable = false;
  if ((r = glay__inline_check_container(&c->inl, style, flow, inline_refuse, &ir, settable, error)) != GLAY_OK || !*settable) {
    return r;
  }
  if ((r = glay__inline_check_text_box(&c->inl, style, inline_refuse, &ir, error)) != GLAY_OK ||
      (r = hyphens_check(c, node, style, &ir, error)) != GLAY_OK) {
    return r;
  }
  return ledger(c, node, pseudo, style, LEDGER_INLINE, error);
}

/* ---- box generation ---- */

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
  GLAY_OutOfFlowBox oof; /* absolutely or fixed positioned, and what it was in flow */
  uint32_t top;          /* a box of the top layer: its rank in painting it (glay__box_top()); 0 for one that is not */
  bool flex;       /* a flex container: the boxes in it are its items */
  bool fieldset;   /* an HTML fieldset's box, and its rendered legend (box_internal.h) */
  bool legend;
} Made;

static GLAY_Result ensure_ifc(GLAY_Context * c, size_t block, bool * settable, GLAY_Error * error);

/* A box's used flow: the root's is the principal writing mode (CSS Writing Modes 4, 8), every other box's its own. */
static GMARK_CSS_Flow box_flow(const GLAY_Context * c, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box);
  if (parent && glay_box_anonymous(parent) && !glay_box_parent(parent)) {
    return c->icb_flow;
  }
  if (glay_box_anonymous(box) && parent) {
    return box_flow(c, parent); /* an anonymous block box's is its parent's */
  }
  return gmark_css_computed_flow((const GMARK_CSS_Computed_Style *)glay_box_style(box));
}

/* An inline box: its content is set in the inline formatting context of `place`. */
static GLAY_Result inline_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * parent_flow, const Place * place, bool * ok, GLAY_Error * error) {
  InlineRefusal ir;
  bool settable = false;
  GLAY_Result r;
  *ok = false;
  (void)parent_flow; /* one of another writing mode is an inline-block, which markup computes (element()) */
  if (!place || !place->container) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed an inline display on the root, where it is block", "display");
  }
  if (place->block != SIZE_MAX && !c->quiet) {
    if ((r = ensure_ifc(c, place->block, &settable, error)) != GLAY_OK || !settable) {
      return r; /* the block container's inline content is refused, this box with it */
    }
  }
  if (c->quiet) {
    *ok = true;
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = n;
  ir.pseudo = pseudo;
  if ((r = glay__inline_check_style(&c->inl, style, inline_refuse, &ir, &settable, error)) != GLAY_OK || !settable) {
    return r;
  }
  if ((r = hyphens_check(c, n, style, &ir, error)) != GLAY_OK ||
      (r = ledger(c, n, pseudo, style, LEDGER_LAYOUT | LEDGER_INLINE, error)) != GLAY_OK) {
    return r;
  }
  *ok = true;
  return GLAY_OK;
}

/* An atomic inline: it is set as one object in the inline formatting context of `place`, and is a block formatting
   context root for its own content. */
static GLAY_Result atomic_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const Place * place, bool * ok, GLAY_Error * error) {
  InlineRefusal ir;
  bool settable = false;
  GLAY_Result r;
  *ok = false;
  if (!place || !place->container) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed an inline display on the root, where it is block", "display");
  }
  if (place->block != SIZE_MAX && !c->quiet) {
    if ((r = ensure_ifc(c, place->block, &settable, error)) != GLAY_OK || !settable) {
      return r; /* the block container's inline content is refused, this box with it */
    }
  }
  if (c->quiet) {
    *ok = true;
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = n;
  ir.pseudo = pseudo;
  if ((r = glay__inline_check_atomic(&c->inl, place->container, place->parent, place->shifted, style, inline_refuse, &ir,
           error)) != GLAY_OK) {
    return r;
  }
  *ok = true;
  return GLAY_OK;
}

/* Whether a box of `style` (n's) is a scroll container laid out here: one whose overflow did not go to the viewport. */
static bool scrolls_here(const GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style) {
  return style && !(n && n == c->viewport_data.source) && glay__overflow_scrolls(&c->props, style);
}

/* The view source's answers (GLAY_ViewSource): a callback the struct stops before, or NULL, answers as its "NULL:" says. */
static bool view_relevant(const GLAY_ViewSource * v, GLAY_Node n, GLAY_Pseudo pseudo) {
  return v && v->size >= offsetof(GLAY_ViewSource, relevant) + sizeof v->relevant && v->relevant &&
      v->relevant(v->user, n, (int)pseudo);
}

static bool view_remembered(const GLAY_ViewSource * v, GLAY_Node n, GLAY_Unit * width, GLAY_Unit * height) {
  *width = *height = glay_unit_zero();
  if (v && v->size >= offsetof(GLAY_ViewSource, remembered) + sizeof v->remembered && v->remembered &&
      v->remembered(v->user, n, width, height)) {
    *width = glay_unit_max_of(*width, glay_unit_zero());
    *height = glay_unit_max_of(*height, glay_unit_zero());
    return true;
  }
  *width = *height = glay_unit_zero();
  return false;
}

/* Keep a question box generation asked the view source, while it is generating the boxes. */
static GLAY_Result view_note(GLAY_Context * c, const ViewAsk * q, GLAY_Error * error) {
  if (!c->asking) {
    return GLAY_OK;
  }
  if (c->asked_n == c->asked_cap) {
    size_t cap = c->asked_cap ? c->asked_cap * 2 : 16;
    ViewAsk * grown = (ViewAsk *)c->a->realloc_fn(c->a->ctx, c->asked, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping what the view source answered", NULL);
    }
    c->asked = grown;
    c->asked_cap = cap;
  }
  c->asked[c->asked_n++] = *q;
  return GLAY_OK;
}

/* Whether the view source answers a question box generation asked differently now. */
static bool view_changed(const GLAY_Context * c) {
  for (size_t i = 0; i < c->asked_n; i++) {
    const ViewAsk * q = &c->asked[i];
    if (q->remembered) {
      GLAY_Unit w, h;
      bool has = view_remembered(c->view, q->node, &w, &h);
      if (has != q->answer || glay_unit_cmp(w, q->width) != 0 || glay_unit_cmp(h, q->height) != 0) {
        return true;
      }
    }
    else if (view_relevant(c->view, q->node, q->pseudo) != q->answer) {
      return true;
    }
  }
  return false;
}

/* `contain` and `content-visibility` (CSS Containment 2) on a box they apply to: a block container, an atomic inline or a
   replaced element (`replaced`). Layout and paint containment make the box independent (`*independent`, 3.1 and 3.3);
   size containment is the block mode's and the replaced sizing's. The box skips its contents (`*skip`) for
   `content-visibility: hidden`, and for `auto` while the view source says it is not relevant to the user (4.1: its
   "currently relevant to the user" flag is "initially false"), which gives it size containment too; then its
   `contain-intrinsic-*: auto` read the element's last remembered size, which the view source keeps (CSS Sizing 4,
   5.2.2; a pseudo-element, which no ResizeObserver can observe, has none). `*skips`: it has contents to skip, which
   generate no boxes (a ::before's or ::after's are its generated content; a replaced element's is its image, which the
   replaced sizing skips). The containing block that layout and paint containment make for fixed and absolute
   descendants is glay__oof_contains()'s. */
static GLAY_Result containment_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    bool replaced, bool * independent, bool * skips, GLAY_BoxSkip * skip, bool * style_contain, GLAY_Error * error) {
  GLAY_Containment k;
  GLAY_Result r;
  *independent = *skips = *style_contain = false;
  memset(skip, 0, sizeof *skip);
  glay__containment_read(&c->props, style, &k);
  if (!k.any) {
    return GLAY_OK;
  }
  skip->skipping = k.skips;
  if (k.cv_auto) {
    ViewAsk q;
    memset(&q, 0, sizeof q);
    q.node = n;
    q.pseudo = pseudo;
    q.answer = view_relevant(c->view, n, pseudo);
    if ((r = view_note(c, &q, error)) != GLAY_OK) {
      return r;
    }
    skip->skipping = !q.answer;
  }
  if (skip->skipping && pseudo == GLAY_PSEUDO_NONE) {
    bool any = false;
    for (int w = 0; w < 2; w++) {
      GLAY_Unit ignored;
      bool remembered = false, clamped = false;
      if ((r = glay__contain_intrinsic(&c->props, style, w == 0, &ignored, &remembered, &clamped, error)) != GLAY_OK) {
        return r;
      }
      any = any || remembered;
    }
    if (any) {
      ViewAsk q;
      memset(&q, 0, sizeof q);
      q.node = n;
      q.pseudo = pseudo;
      q.remembered = true;
      q.answer = view_remembered(c->view, n, &q.width, &q.height);
      if ((r = view_note(c, &q, error)) != GLAY_OK) {
        return r;
      }
      skip->remembered = q.answer;
      skip->width = q.width;
      skip->height = q.height;
    }
  }
  /* CSS Conditional 5, 5.1: a size query container "establishes an independent formatting context". On a replaced
     element `container-type` gives that and its containment, which replaced sizing applies; its box is no container any
     style layout lays out can query, since a replaced element's children make no boxes (CSS Display 3, 2.2: its content
     is outside CSS's formatting model) and it has no ::before, ::after or ::marker box (glay__replaced_*). */
  *independent = k.layout || k.paint || k.query;
  *skips = skip->skipping && !replaced && !c->lay_out_skipped;
  /* Style containment scopes what is inside the element (CSS Containment 2, 3.4: "the effects of the property on that
     element are unaffected by scoping"). Inside a ::before or ::after is only its generated content, whose counter() and
     quotation marks are the pseudo-element's own `content` and so unaffected, and its ::marker, whose counter
     properties do not apply (CSS Lists 3, 3.1.1): it changes nothing there. */
  *style_contain = k.style && pseudo == GLAY_PSEUDO_NONE;
  return GLAY_OK;
}

/* Transforms on a transformable box (CSS Transforms 1, 3: a block-level or atomic inline-level box; an inline box takes
   none). Its matrix is the block mode's (transform.c), and it extends its parent's scrollable overflow; the containing
   block it makes for fixed and absolute descendants is glay__oof_contains()'s, its stacking context paint.c's, and its
   painting 5b's. An
   `offset-path` (Motion Path 1) is laid out (motion.c), a `url()` with the geometry the styled tree's `url_shape` gives;
   without it, a `url()` is refused and laid out as `none`. A 3D rendering context (`transform-style: preserve-3d`) is the block mode's and
   fragment.c's. */
static GLAY_Result transform_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  GLAY_Result r;
  if (glay__motion_url(&c->props, style) && !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_URL_SHAPE) &&
      (r = refuse(c, n, pseudo, "offset-path: url() in a styled tree without url_shape", "-", error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* `overflow` (CSS Overflow 3, 3): a value other than `visible` or `clip` in either axis makes a block container a scroll
   container (`*scroll`), which establishes an independent formatting context; `clip` clips without one. The element
   whose values went to the viewport (CSS Overflow 3, 3.3) has a used `visible`. An inline box's is not read: `overflow`
   does not apply to it. */
static void overflow_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool * scroll) {
  *scroll = !(pseudo == GLAY_PSEUDO_NONE && n == c->viewport_data.source) && glay__overflow_scrolls(&c->props, style);
}

/* The font-relative units whose metric markup assumed in making a value of `style` (n's, or its pseudo-element's):
   each refused, step `-` (the caller's fonts decide it). markup marks the value, so a style that inherits or reads it
   is refused as well, and a style that stops using it is not. A failure the callbacks kept fails the layout. */
static GLAY_Result metrics_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  uint32_t marks;
  GLAY_Result r;
  if (c->metrics && (r = glay_font_metrics_status(c->metrics, error)) != GLAY_OK) {
    return r;
  }
  marks = gmark_css_computed_assumed_any(style);
  for (uint32_t bit = 1; marks; bit <<= 1) {
    const char * feature;
    if (!(marks & bit)) {
      continue;
    }
    marks &= ~bit;
    if (!(feature = glay_font_metric_feature(bit))) {
      feature = "a font-relative unit without the font's metric"; /* a mark newer than this build */
    }
    if ((r = refuse(c, n, pseudo, feature, "-", error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* What an element, or one of its pseudo-elements, generates, with its refusals: the one predicate both the build and a
   restyle use. `parent_flow` is the used flow of the box its box would go into (NULL for the root); `place` says
   whose inline content an inline box would be. */
/* Whether an element is the HTML element of a local name (the tree's `html_name`; a tree without it has no HTML elements). */
static bool html_named(const GLAY_Context * c, GLAY_Node n, const char * name) {
  const char * got;
  return glay_styled_tree_has(c->tree, GLAY_STYLED_CB_HTML_NAME) && (got = c->tree->html_name(c->tree->user, n)) != NULL &&
         strcmp(got, name) == 0;
}

/* Whether an element is SVG's `svg` (the tree's `element_name`; a tree without it has none). */
static bool svg_root_element(const GLAY_Context * c, GLAY_Node n) {
  const char * ns = NULL, * name;
  return glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ELEMENT_NAME) &&
         (name = c->tree->element_name(c->tree->user, n, &ns)) != NULL && ns && strcmp(ns, GMARK_TREE_NS_SVG) == 0 &&
         strcmp(name, "svg") == 0;
}

static GLAY_Result rendered_legend(GLAY_Context * c, GLAY_Node n, bool * is, GLAY_Error * error);

/* `container-type` and `container-name` (CSS Conditional 5, 5.1 and 5.2) on any element: what makes a query container
   is markup's to read, and its box's containment is the box's (containment_check()). A tree without the container
   callbacks cannot be given the boxes, so a query container in one is refused (step `-`: the caller decides what its
   styles answer). */
static GLAY_Result query_container_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  GMARK_CSS_Container_Info info;
  GLAY_Result r;
  if (gmark_css_container_info(style, &info) != GMARK_CSS_OK) {
    return fail(error, GLAY_ERR_INTERNAL, "markup could not read a computed container-type", "container-type");
  }
  if (!c->cq && (info.types & CQ_TYPES) &&
      (r = refuse(c, n, pseudo, "container-type in a styled tree without the container callbacks", "-", error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* The computed font size of `style`, a length (the em a marker image's default object size is), unscaled: the default
   object size is multiplied by the effective zoom where it is used (replaced.c), as the 300px by 150px one is. */
static GLAY_Unit font_size_of(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, c->props.font_size));
  GLAY_Unit out = glay_unit_zero();
  GLAY_LengthKind kind;
  bool clamped = false;
  if (!v || glay_length_resolve(v, NULL, 1.0, &out, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return glay_unit_zero();
  }
  return out;
}

/* What the caller measured, checked and kept whole, with the default object size of CSS Images 3, 4.3 (300px by 150px, the
   size CSS 2 §10.3.2 and §10.6.2 end on). */
static GLAY_Result take_replaced(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const GLAY_Replaced * given,
    bool anonymous, GLAY_BoxReplaced * out, GLAY_Error * error) {
  GLAY_Result r = glay_replaced_check(given, error);
  if (r != GLAY_OK) {
    return r;
  }
  memset(out, 0, sizeof *out);
  out->device_pixel_ratio = c->dpr;
  if (glay__replaced_snaps(&c->props, style)) {
    c->dpr_read = true;
  }
  glay__replaced_read(given, &out->content);
  out->anonymous = anonymous;
  out->default_width = glay_unit_from_px_int(300, NULL);
  out->default_height = glay_unit_from_px_int(150, NULL);
  return GLAY_OK;
}

/* Whether element `n` (or its pseudo-element) is replaced, and what its content measures (`out->rep`): its `content` one
   image (CSS Generated Content 3, 2, which the styled tree's `image` measures: an invalid image makes a natural size of 0
   by 0, the first of the section's suggestions for what it leaves undefined), or, for an element, the caller's
   `replaced`. A devolvable widget whose `appearance` is `none` is not (CSS UI 4, 7.1), nor an `img` the caller says
   represents text (the HTML Standard's rendering, "Images"). */
static GLAY_Result replaced_of(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GLAY_DisplayRead * display, Made * out, bool * replaced, GLAY_Error * error) {
  const GMARK_CSS_Value * image = glay__pseudo_marker(pseudo) ? NULL : glay__content_replacement(&c->props, style);
  GLAY_Replaced m;
  GLAY_Result r;
  (void)display;
  *replaced = false;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  if (image) {
    bool valid = true;
    if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_IMAGE)) {
      /* Only the caller can say what the image measures. On an element it is refused here, and `content` reads as its
         initial value, which has no effect; a pseudo-element's content is refused as its other images are (counters.c). */
      if (pseudo == GLAY_PSEUDO_NONE &&
          (r = refuse(c, n, pseudo, "content: an image, with no image callback in the styled tree", "-", error)) != GLAY_OK) {
        return r;
      }
    }
    else {
      if ((r = c->tree->image(c->tree->user, n, pseudo, image, &valid, &m, error)) != GLAY_OK) {
        return r;
      }
      if (!valid) {
        memset(&m, 0, sizeof m);
        m.size = sizeof m;
        m.has_natural_width = m.has_natural_height = true;
      }
      *replaced = true;
    }
  }
  else if (pseudo == GLAY_PSEUDO_NONE && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_REPLACED) && !out->html.represents_text) {
    if ((r = c->tree->replaced(c->tree->user, n, replaced, &m, error)) != GLAY_OK) {
      return r;
    }
    if (*replaced) {
      GLAY_Replaced whole;
      glay__replaced_read(&m, &whole);
      if (whole.devolvable && glay__appearance_devolves(&c->props, style)) {
        *replaced = false;
      }
    }
  }
  /* An element that is replaced whatever its content (the HTML Standard's rendering, "Replaced elements", and an SVG
     `svg`), with no
     way given to measure it: laid out as one with no natural size, and said (context.h). A tree with the callback has
     answered for it. */
  if (!*replaced && !image && pseudo == GLAY_PSEUDO_NONE && !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_REPLACED) &&
      !out->html.represents_text &&
      (html_named(c, n, "img") || html_named(c, n, "video") || html_named(c, n, "canvas") || html_named(c, n, "iframe") ||
          html_named(c, n, "embed") || html_named(c, n, "audio") || svg_root_element(c, n))) {
    *replaced = true;
    if (!c->quiet && (r = keep(c, n, pseudo, kMissingMeasure, "-", error)) != GLAY_OK) {
      return r;
    }
  }
  if (*replaced) {
    if ((r = take_replaced(c, style, &m, false, &out->rep, error)) != GLAY_OK) {
      return r;
    }
    out->rep.svg_root = pseudo == GLAY_PSEUDO_NONE && svg_root_element(c, n);
  }
  return GLAY_OK;
}

/* A replaced element's box (design.md §12): an atomic inline when its display is inline-level, else block-level and
   independent (a replaced element establishes no formatting context for content it has none of). Its sizes are read
   here as a block container's are; `overflow` changes only what is painted of it (its content is never laid out), so it
   is not refused. */
static GLAY_Result replaced_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style,
    uint64_t version, const GLAY_DisplayRead * display, const Place * place, Made * out, GLAY_Error * error) {
  bool inline_level = display->kind == GLAY_DISPLAY_INLINE || display->kind == GLAY_DISPLAY_INLINE_BLOCK;
  GLAY_Result r;
  if (inline_level) {
    bool ok = false;
    if ((r = atomic_element(c, n, pseudo, style, place, &ok, error)) != GLAY_OK || !ok) {
      goto done;
    }
  }
  if ((r = ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
    goto done;
  }
  {
    bool independent, skips;
    if ((r = containment_check(c, n, pseudo, style, true, &independent, &skips, &out->skip, &out->style_contain, error)) != GLAY_OK ||
        (r = transform_check(c, n, pseudo, style, error)) != GLAY_OK) {
      goto done;
    }
  }
  out->makes_box = true;
  out->replaced = true;
  out->inline_level = inline_level;
  out->atomic = inline_level;
  /* `run-in` (CSS Display 3, 2.1: "Outer display types do affect replaced elements"): an atomic inline that joins the
     block box after it as any run-in does (runin_defer()). `list-item`: the element increments `list-item` (CSS Lists
     3, 4.5), and its ::marker has no place: `inside` puts it "at the start of the list item's contents" and `outside`
     places it against a block container's first line, and a replaced element has neither (its content is outside
     CSS, CSS Display 3, 2.2), so it generates no box. */
  out->run_in = display->run_in;
  out->list_item = display->list_item;
  out->mode = inline_level ? &c->inl.atomic_mode : &c->block_modes[GLAY_FILL_NONE][1];
  out->style = style;
  out->version = version;
  return GLAY_OK;
done:
  gmark_css_computed_free(style);
  out->makes_box = false;
  out->replaced = false;
  return r;
}

/* Whether a keyword of `v`, a display value, is `word`. */
static bool display_has(const GMARK_CSS_Value * v, const char * word) {
  if (v && v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (glay__is_keyword(&v->children[i], word)) {
        return true;
      }
    }
    return false;
  }
  return glay__is_keyword(v, word);
}

/* Where an absolutely positioned box would be were it in flow, by the `display` it would have there, its computed one
   having been blockified (CSS Positioned Layout 3, the static position: the hypothetical box). */
static GLAY_OutOfFlowBox display_before(const GMARK_CSS_Computed_Style * style) {
  /* A run-in box "behaves exactly as any other inline-level box" (CSS Display 3, 5), and CSS 2 §10.3.7 and §10.6.4 leave
     the place to a guess: where it would run into the block after it, it is taken as on a line of its own before it. */
  static const char * const inlines[] = {"run-in", "inline", "inline-block", "inline-table", "inline-flex", "inline-grid",
      "ruby", "ruby-base", "ruby-text", "ruby-base-container", "ruby-text-container", "math", "-webkit-inline-box",
      "-webkit-inline-flex"};
  const GMARK_CSS_Value * v = gmark_css_computed_static_display(style);
  if (!v || display_has(v, "block")) {
    return GLAY_OOF_WAS_BLOCK; /* `block ruby`, `block flow-root` */
  }
  for (size_t i = 0; i < sizeof inlines / sizeof inlines[0]; i++) {
    if (display_has(v, inlines[i])) {
      return GLAY_OOF_WAS_INLINE;
    }
  }
  /* The rest are block-level, a table part among them: the anonymous table around it would be, in a block (CSS 2
     §17.2.1); in an inline box it would be an inline table, and both pinned browsers guess the block there too. */
  return GLAY_OOF_WAS_BLOCK;
}

/* Whether `property`'s computed value is one of the keywords of `words`, ended by NULL. */
/* What a child of a fieldset's box is to it, from its style: `*contents` when it has no box and its children stand for
   it, `*legend` when it is one that can be the rendered legend (HTML, 15.3.13: a `legend` element whose used `float` is
   `none` and whose used `position` is not `absolute` or `fixed`). */
static GLAY_Result legend_candidate(GLAY_Context * c, GLAY_Node n, bool * contents, bool * legend, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  GLAY_DisplayRead display;
  GLAY_Result r;
  *contents = *legend = false;
  if ((r = c->tree->style(c->tree->user, n, GLAY_PSEUDO_NONE, &style, &version, error)) != GLAY_OK || !style) {
    return r;
  }
  if ((r = glay__read_display(&c->props, style, &display, error)) == GLAY_OK) {
    const GMARK_CSS_Value * pos = gmark_css_computed_root(style, c->inl.p.position);
    *contents = display.kind == GLAY_DISPLAY_CONTENTS;
    *legend = !*contents && display.kind != GLAY_DISPLAY_NONE && html_named(c, n, "legend") &&
              glay__is_keyword(gmark_css_computed_root(style, c->inl.p.float_), "none") && !glay__is_keyword(pos, "absolute") &&
              !glay__is_keyword(pos, "fixed");
  }
  gmark_css_computed_free(style);
  return r;
}

/* Whether `n` is the rendered legend of a fieldset (HTML, 15.3.13): the first child box of the fieldset's box that can be
   one, a `display: contents` element's children standing for it. */
static GLAY_Result rendered_legend(GLAY_Context * c, GLAY_Node n, bool * is, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_Node up, k;
  bool contents = true, legend = false;
  GLAY_Result r;
  *is = false;
  if (!html_named(c, n, "legend")) {
    return GLAY_OK;
  }
  for (up = t->parent(t->user, n); up; up = t->parent(t->user, up)) {
    if ((r = legend_candidate(c, up, &contents, &legend, error)) != GLAY_OK) {
      return r;
    }
    if (!contents) {
      break;
    }
  }
  if (!up || !html_named(c, up, "fieldset")) {
    return GLAY_OK;
  }
  for (k = t->first_child(t->user, up); k;) {
    contents = legend = false;
    if (t->kind(t->user, k) == GLAY_NODE_ELEMENT && (r = legend_candidate(c, k, &contents, &legend, error)) != GLAY_OK) {
      return r;
    }
    if (legend) {
      *is = k == n;
      return GLAY_OK;
    }
    /* In tree order, into a box-less element's children and out again, no further than the fieldset. */
    if (contents && t->first_child(t->user, k)) {
      k = t->first_child(t->user, k);
      continue;
    }
    while (k && k != up && !t->next_sibling(t->user, k)) {
      k = t->parent(t->user, k);
    }
    k = k && k != up ? t->next_sibling(t->user, k) : NULL;
  }
  return GLAY_OK;
}

/* What a flex container asks for that is not built, each refused by name; what is reported reads as the initial value
   (flex.c). */
static GLAY_Result flex_container_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_FillQuirk fill,
    GLAY_Error * error) {
  return fill != GLAY_FILL_NONE && c->mode == GLAY_DOCUMENT_QUIRKS
      ? refuse(c, n, pseudo, "a flex container that fills in quirks mode", "6", error)
      : GLAY_OK;
}

static GLAY_Result element_in(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Flow * parent_flow,
    bool is_root, GLAY_FillQuirk fill, const Place * place, Made * out, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * style = NULL;
  const GMARK_CSS_Value * content = NULL;
  uint64_t version = 0;
  GLAY_DisplayRead display;
  Place out_of_ruby, legend_place_in, legacy_place;
  bool fieldset = false, legend = false;
  bool independent = false, scroll = false, embedded_root = false;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if ((r = c->tree->style(c->tree->user, n, pseudo, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (!style) {
    if (pseudo != GLAY_PSEUDO_NONE) {
      return GLAY_OK; /* the element originates no such pseudo-element */
    }
    return fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if (pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_DETAILS_CONTENT && pseudo != GLAY_PSEUDO_DEFAULT_SUMMARY &&
      !glay__pseudo_scroll_group(pseudo)) { /* a marker group's box is what holds the markers, whatever its `content` */
    /* CSS Generated Content 3: `none`, and `normal`, which computes to `none` on ::before and ::after, generate no box
       whatever the display. A details' slot and default summary are elements of its shadow tree (an element-backed
       pseudo-element, CSS Pseudo 4, 9.4), whose `content` is an element's. */
    content = gmark_css_computed_root(style, c->props.content);
    if (!content) {
      r = fail(error, GLAY_ERR_INTERNAL, "markup has no computed content for a pseudo-element", "content");
      goto done;
    }
    /* CSS Positioned Layout 4, "The ::backdrop Pseudo-Element": it generates a box unless its content is `none`. */
    if (glay__is_keyword(content, "none") || (glay__is_keyword(content, "normal") && pseudo != GLAY_PSEUDO_BACKDROP)) {
      goto done;
    }
  }
  if ((r = glay__read_display(&c->props, style, &display, error)) != GLAY_OK) {
    goto done;
  }
  if (display.kind == GLAY_DISPLAY_NONE) {
    goto done;
  }
  if (glay__pseudo_scroll_group(pseudo)) {
    /* A marker group with no box of its own (`contents`) has none to attach markers to; one of an inline-level display
       is block-level, as the pinned Chromium makes it. */
    if (display.kind == GLAY_DISPLAY_CONTENTS) {
      goto done;
    }
    if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
    display.run_in = false;
  }
  embedded_root = c->embedded && is_root && pseudo == GLAY_PSEUDO_NONE;
  if (embedded_root) {
    /* The root of a layout in a fixed containing block is a block container at its rectangle whatever its computed
       display (SVG 2, 12.2, of a `foreignObject`); `contents` is no box (CSS Display 3, Appendix B). */
    if (display.kind == GLAY_DISPLAY_CONTENTS) {
      goto done;
    }
    display.kind = GLAY_DISPLAY_FLOW_ROOT;
    display.flex = display.grid = false;
    display.list_item = false;
    display.run_in = false;
  }
  /* HTML, 15.3.13: a fieldset's `display` behaves as `inline-block` when its outer display type is inline and as
     `flow-root` otherwise (its anonymous content box is the flex or grid container its own display names), and its
     rendered legend's is blockified, which is no item of a flex fieldset's. */
  fieldset = !embedded_root && pseudo == GLAY_PSEUDO_NONE && display.kind != GLAY_DISPLAY_NONE &&
             display.kind != GLAY_DISPLAY_CONTENTS && html_named(c, n, "fieldset");
  if (fieldset) {
    const GMARK_CSS_Value * d = gmark_css_computed_root(style, c->props.display);
    if (display.kind == GLAY_DISPLAY_REFUSED && !display_has(d, "grid") && !display_has(d, "inline-grid") &&
        !display_has(d, "grid-lanes") &&
        !display_has(d, "inline-grid-lanes")) {
      display.kind = display_has(d, "inline") || display_has(d, "inline-table") ? GLAY_DISPLAY_INLINE_BLOCK : GLAY_DISPLAY_FLOW_ROOT;
    }
    else if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_INLINE_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
    /* The content box is a flex container for `flex` and `inline-flex`, not for the legacy box, whose children it lays
       out as a block container does (HTML 15.3.13, and both pinned browsers). */
    display.flex = display.flex && !glay__legacy_box(&c->props, style);
    display.list_item = false;
    display.run_in = false;
  }
  if (!embedded_root && pseudo == GLAY_PSEUDO_NONE && display.kind != GLAY_DISPLAY_NONE && display.kind != GLAY_DISPLAY_CONTENTS) {
    if ((r = rendered_legend(c, n, &legend, error)) != GLAY_OK) {
      goto done;
    }
    if (legend) {
      if (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK || display.kind == GLAY_DISPLAY_BLOCK) {
        display.kind = GLAY_DISPLAY_FLOW_ROOT;
      }
      display.run_in = false;
      if (place) {
        legend_place_in = *place;
        legend_place_in.item = false;
        place = &legend_place_in;
      }
    }
  }
  out->fieldset = fieldset;
  out->legend = legend;
  if (display.kind == GLAY_DISPLAY_REFUSED) {
    r = refuse(c, n, pseudo, display.feature, display.step, error);
    goto done;
  }
  if (place && place->legacy && display.kind != GLAY_DISPLAY_CONTENTS && !out->oof && !out->top) {
    /* A legacy box does not blockify its children (Compatibility Standard as both pinned browsers have it): a run of
       inline-level ones is one anonymous item, which `item` false puts there. */
    const bool inline_level = display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK;
    if (place->item && inline_level) {
      legacy_place = *place;
      legacy_place.item = false;
      place = &legacy_place;
    }
    else if (!place->item && !inline_level && place->parent) {
      r = refuse(c, n, pseudo, "a block-level box inside an inline box in a -webkit-box", "6", error);
      goto done;
    }
  }
  if (!embedded_root && (pseudo == GLAY_PSEUDO_NONE || pseudo == GLAY_PSEUDO_BACKDROP)) {
    /* CSS Positioned Layout 4, "Top Layer Styling": an element rendered in the top layer, and its ::backdrop, are boxes
       beside the root's. markup computes what the section says of their `position` and `display`. */
    uint32_t at = pseudo == GLAY_PSEUDO_NONE ? top_rendered(c, n, style) : top_index(c, n);
    if (at) {
      out->top = pseudo == GLAY_PSEUDO_NONE ? 2 * at : 2 * at - 1;
      /* It is no child of a ruby box, whatever its element's parent is. */
      if (place && place->ruby) {
        out_of_ruby = *place;
        out_of_ruby.ruby = false;
        out_of_ruby.annotation = false;
        place = &out_of_ruby;
      }
    }
  }
  if (!embedded_root && display.kind != GLAY_DISPLAY_CONTENTS && !glay__pseudo_marker(pseudo)) {
    GLAY_Position at = glay__position(&c->props, style);
    if (at == GLAY_POSITION_ABSOLUTE || at == GLAY_POSITION_FIXED) {
      out->oof = display_before(style);
    }
  }
  if (place && place->item && !out->top && !embedded_root && pseudo != GLAY_PSEUDO_NONE) {
    /* Blockified, as every item is (CSS Flexbox 1, 4). markup knows the parent box of a ::before and an ::after; a scroll
       marker's is its group, and a group's and a button's their scroll container's parent. */
    if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
  }
  if (pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY && display.run_in) {
    /* Only the shadow tree's rules style it (`display: list-item`), and `display` is not inherited. */
    r = fail(error, GLAY_ERR_INTERNAL, "markup gave a details' default summary a run-in display, which no rule of it sets", "display");
    goto done;
  }
  if (place && place->ruby && display.kind != GLAY_DISPLAY_INLINE && display.kind != GLAY_DISPLAY_INLINE_BLOCK &&
      display.kind != GLAY_DISPLAY_CONTENTS) {
    /* CSS Ruby 1, 2.2 step 1 inlinifies every in-flow box a ruby box directly contains, and an inline box inlinified
       inlinifies its own in-flow children in turn (CSS Display 3, 2.7), which markup computes: no in-flow box inside a
       ruby box is block-level. One that is, is out of flow, a float or an absolutely positioned box, which make no box
       here (their steps, 7 and 4, are not built). */
    const GMARK_CSS_Value * pos = gmark_css_computed_root(style, c->inl.p.position);
    if (!glay__is_keyword(gmark_css_computed_root(style, c->inl.p.float_), "none")) {
      r = refuse(c, n, pseudo, "float on a box inside a ruby box", "7", error);
    }
    else if (glay__is_keyword(pos, "absolute") || glay__is_keyword(pos, "fixed")) {
      goto placed; /* out of flow: it takes no part in the ruby (inline.c, ruby_oofs()) */
    }
    else {
      r = fail(error, GLAY_ERR_INTERNAL, "markup computed a block-level display for an in-flow box inside a ruby box, which "
                                          "CSS Ruby 1, 2.2 inlinifies", "display");
    }
    goto done;
  }
placed:
  if ((r = metrics_check(c, n, pseudo, style, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = query_container_check(c, n, pseudo, style, error)) != GLAY_OK) {
    goto done;
  }
  /* CSS Generated Content for Paged Media, running elements: `position: running()` takes the box out of the flow to set
     it in a page margin, which is pagination's (step 7). A refused value is laid out as the initial one. */
  if (display.kind != GLAY_DISPLAY_CONTENTS &&
      glay__is_function(glay__value_single(gmark_css_computed_root(style, c->inl.p.position)), "running") &&
      (r = refuse(c, n, pseudo, "position: running()", "7", error)) != GLAY_OK) {
    goto done;
  }
  if (display.kind == GLAY_DISPLAY_CONTENTS && is_root) {
    /* CSS Display 3, the root element's principal box: `contents` computes to `block` there. */
    r = fail(error, GLAY_ERR_INTERNAL, "markup computed display: contents on the root, where it is block", "display");
    goto done;
  }
  if (pseudo == GLAY_PSEUDO_NONE && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_HTML_RENDERING)) {
    out->html.size = sizeof out->html;
    if ((r = c->tree->html_rendering(c->tree->user, n, &out->html, error)) != GLAY_OK) {
      goto done;
    }
  }
  if (out->oof && (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK) && !place->ruby) {
    r = fail(error, GLAY_ERR_INTERNAL, "markup did not blockify an absolutely positioned box", "display");
    goto done;
  }
  if (!embedded_root && pseudo != GLAY_PSEUDO_BACKDROP && !glay__pseudo_scroll_group(pseudo)) { /* `content` replaces nothing of these */
    bool replaced = false;
    if ((r = replaced_of(c, n, pseudo, style, &display, out, &replaced, error)) != GLAY_OK) {
      goto done;
    }
    if (replaced) {
      if (display.kind == GLAY_DISPLAY_CONTENTS) {
        /* CSS Display 3, Appendix B: `contents` computes to `none` on a replaced element. */
        goto done;
      }
      return replaced_element(c, n, pseudo, style, version, &display, place, out, error);
    }
  }
  /* A ruby container or internal ruby box of another writing mode than its line's is laid out in its line's writing mode.
     CSS Writing Modes 4, 3.2 changes a box of another writing mode than its parent's only where "its 'display' computes
     instead to 'inline-block'" (an in-flow `inline`), "If the box is a block container", or where "its specified inner
     display type is 'flow'": a ruby container's display is `ruby` and its inner display type `ruby`, so it stays "a
     non-atomic inline-level box" (CSS Ruby 1, 2.1.1) whose contents "participate in the same inline formatting context
     that contains the ruby container". That context is laid out in its block container's writing mode, so the ruby's
     bases and annotations are laid out in it, as the rest of the line is; the box's own `writing-mode` (which applies to
     it, and to the bases and annotations) lays nothing out in another mode. The inter-character annotation, which CSS
     Ruby 1 sets in a column across a horizontal line, is laid out by its `ruby-position`, not by its `writing-mode`. A
     ruby whose principal box is a block container (`block ruby`) is that box's own formatting context in its own writing
     mode (3.2), and its ruby container is in that box's line. (A replaced element of a ruby display is none of these:
     "it is handled as having a used value of 'inline'", CSS Display 3, 2.4, and was laid out above.) */
  if (display.kind == GLAY_DISPLAY_CONTENTS) {
    /* CSS Display 3, box generation: no box, replaced by its contents (for an element, its children and its ::before
       and ::after, which the walk generates; for a pseudo-element, its content). Its own box properties apply to no
       box, so neither they nor its flow are read. */
    out->contents = true;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  if (pseudo == GLAY_PSEUDO_NONE && (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK) &&
      html_named(c, n, "br")) {
    /* The HTML Standard's rendering (Rendering, "Phrasing content": `br { display-outside: newline; }`): a forced line
       break, which CSS has no display value for. It is a segment break that ends its line whatever the white space
       (forced_break()), set in the style of the box it is in: both pinned browsers give a br's own font and line height
       no part in its line. The rendering's `display-outside: newline` is no box at all, so another inline-level display
       (`inline-block`, `run-in`, `inline list-item`) is the same break (both pinned browsers break there too), and the
       br's own margins, borders and padding belong to no box and take no room; `block` makes an ordinary empty block
       box, as in both. */
    if ((r = ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
      goto done;
    }
    out->makes_box = true;
    out->inline_level = true;
    out->br = true;
    out->mode = &c->inl.break_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  if (pseudo == GLAY_PSEUDO_NONE && (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK) &&
      html_named(c, n, "wbr")) {
    /* The HTML Standard's rendering (`wbr { display-outside: break-opportunity; }`): a line break opportunity and no
       box, as a `br` is a break (break_opportunity()). */
    if ((r = ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
      goto done;
    }
    out->makes_box = true;
    out->inline_level = true;
    out->wbr = true;
    out->mode = &c->inl.text_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  if (place && place->item && !out->top && !out->oof) {
    if (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
      r = fail(error, GLAY_ERR_INTERNAL, "markup did not blockify a flex item", "display");
      goto done;
    }
  }
  if (display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
    /* CSS 2 §9.2.2: an atomic inline, `inline-block` (or `inline flow-root`). An inline box whose writing mode is not its
       parent box's is one too, an orthogonal flow (CSS Writing Modes 4, 7.3) when its inline axis is not its parent's:
       3.2 makes its computed inner display type flow-root, which markup applies, so its display is `inline-block` here.
       Its sizes apply (§10.3.9, §10.6.6). */
    bool ok = false;
    if ((r = atomic_element(c, n, pseudo, style, place, &ok, error)) != GLAY_OK || !ok) {
      goto done;
    }
    out->atomic = true;
  }
  else if (display.kind == GLAY_DISPLAY_INLINE) {
    /* CSS 2 §9.2.2: an inline box, whose content joins its block container's inline formatting context. Its sizes do
       not apply (§10.3.1, §10.6.1), so they are not read. */
    bool ok = false;
    if ((r = inline_element(c, n, pseudo, style, parent_flow, place, &ok, error)) != GLAY_OK || !ok) {
      goto done;
    }
    {
      /* Of containment only style containment applies to an inline box (CSS Containment 2, 3). */
      GLAY_Containment k;
      glay__containment_read(&c->props, style, &k);
      out->style_contain = k.contain_style && pseudo == GLAY_PSEUDO_NONE;
    }
    out->makes_box = true;
    out->inline_level = true;
    out->list_item = display.list_item;
    out->run_in = display.run_in;
    out->mode = &c->inl.inline_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  /* CSS Writing Modes 4, 3.2: a block container whose writing mode is not its parent box's has a computed inner display
     type of flow-root, so it establishes an independent formatting context; markup applies it (both pinned browsers
     leave the computed value `block` and lay it out so all the same), and the display is `flow-root` here. An orthogonal
     flow (7.3) is sized in its own writing mode against the containing block's block size, an automatic or percentage
     inline size by 7.3.1 and 7.3.2 (the block mode, glay__fit_inline_size()). */
  /* An atomic inline's own inline properties are read where its content is set, its own inline formatting context's
     container check; in its parent's it is an object, whose vertical-align and font glay__inline_check_atomic() read. */
  if ((r = ledger(c, n, pseudo, style, LEDGER_LAYOUT | (place && place->item ? LEDGER_ITEM : 0), error)) != GLAY_OK ||
      (display.flex && (r = flex_container_check(c, n, pseudo, fill, error)) != GLAY_OK)) {
    goto done;
  }
  overflow_check(c, n, pseudo, style, &scroll);
  {
    bool contained;
    if ((r = containment_check(c, n, pseudo, style, false, &contained, &out->skips, &out->skip, &out->style_contain, error)) != GLAY_OK ||
        (!embedded_root && (r = transform_check(c, n, pseudo, style, error)) != GLAY_OK)) {
      goto done;
    }
    independent = independent || scroll || contained;
  }
  /* CSS Overflow 4, `continue` (it applies to block containers, and an inline box or a replaced element has returned
     above): `discard` makes the box a fragmentation container (step 7); `collapse`, and `-webkit-legacy` on a vertical
     legacy box, a line-clamp container, which "must establish an independent formatting context". */
  if (glay__continue_discard(&c->props, style) && (r = refuse(c, n, pseudo, "continue: discard", "7", error)) != GLAY_OK) {
    goto done;
  }
  independent = independent || glay__line_clamp_container(&c->props, style);
  {
    /* CSS Box Alignment 3, 5.1, block containers: "All values other than align-content: normal force the block container
       to establish an independent formatting context." */
    GLAY_AlignPosition position;
    GLAY_AlignSafety safety;
    glay__align_content(&c->props, style, &position, &safety);
    independent = independent || position != GLAY_ALIGN_NORMAL;
  }
  out->makes_box = true;
  out->list_item = display.list_item;
  out->run_in = display.run_in;
  if (out->atomic) {
    out->inline_level = true;
    out->flex = display.flex;
    out->mode = display.grid   ? &c->inl.atomic_grid_mode
                : display.flex ? &c->inl.atomic_flex_mode
                               : &c->inl.atomic_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  /* Quirks Mode Standard §3.7 applies the body's fill to one that is not inline-level, absolutely positioned, floated
     or a column spanner: here an inline-level body is an inline box, which takes no fill mode, and `float` and
     `column-span` are refused by the ledger unless initial (a refused value reads as its initial value), so those
     conditions hold; the step that builds each adds its condition here (design.md §12). The html element's fill has no
     such condition. */
  if (out->oof && fill == GLAY_FILL_BODY) {
    fill = GLAY_FILL_NONE;
  }
  /* An absolutely positioned box establishes an independent formatting context (CSS Display 3, 2.1). */
  out->flex = display.flex;
  out->mode = embedded_root ? &c->embedded_mode
              : display.grid ? &c->grid_modes[fill][is_root ? 2 : 1]
              : display.flex ? &c->flex_modes[fill][is_root ? 2 : 1]
                             : &c->block_modes[fill][is_root ? 2
                                   : (independent || out->oof || display.kind == GLAY_DISPLAY_FLOW_ROOT ||
                                         (place && place->item)) ? 1 : 0];
  out->style = style;
  out->version = version;
  return GLAY_OK;
done:
  gmark_css_computed_free(style);
  return r;
}

/* element_in(), a failure of which is about the element. */
static GLAY_Result element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Flow * parent_flow,
    bool is_root, GLAY_FillQuirk fill, const Place * place, Made * out, GLAY_Error * error) {
  GLAY_Result r = element_in(c, n, pseudo, parent_flow, is_root, fill, place, out, error);
  if (r != GLAY_OK && error && !error->node) {
    error->node = n;
  }
  return r;
}

/* ---- the walk ---- */

/* One element whose children the walk is in. A block container's frame is where its inline content's inline
   formatting context is kept: its own box, or, when it also has block-level children (it is "mixed"), the anonymous
   block box open now (CSS 2 §9.2.1.1). An inline box's frame holds its part in the open one; a `display: contents`
   element's has no box, and its children go where its parent's would. */
typedef enum FrameKind { FRAME_BLOCK = 0, FRAME_INLINE, FRAME_CONTENTS } FrameKind;

typedef struct Frame {
  GLAY_Node node;
  FrameKind kind;
  GLAY_Box * box;                        /* block: its box; inline: its part open now; contents: NULL */
  GMARK_CSS_Computed_Style * contents;   /* contents: its style, a reference */
  const GMARK_CSS_Computed_Style * style; /* the style text directly in it is set in */
  bool list_item;                        /* the element is a list item, so it has a ::marker (CSS Lists 3, 3.1) */
  size_t block;                          /* the index of its block container's frame (a block frame's own) */
  uint32_t gen;                          /* inline: the anonymous block its part is in */
  bool split;                            /* inline: a block-level box has broken it */
  /* a block frame's */
  bool flex;           /* its box is a flex container, whose children are its items */
  bool legacy;         /* ... a legacy `-webkit-box`, whose inline-level content goes into anonymous items */
  bool dropped_space;  /* white space that does not collapse was dropped where an anonymous flex item might begin */
  bool mixed;          /* it has block-level children: its inline content goes into anonymous block boxes */
  GLAY_Box * anon;     /* the anonymous block box open now, or NULL */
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
  /* What being directly in this frame says of a box (place_of()): made from the frame under it as it is pushed, so that
     asking takes no walk down the stack. */
  const GMARK_CSS_Computed_Style * inline_in; /* the nearest inline box's style, or NULL for the root inline box */
  const GMARK_CSS_Computed_Style * shifted;   /* Place::shifted */
  bool ruby, annotation;                      /* Place::ruby, Place::annotation */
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
} Frame;

/* What a box's children are, in the order its boxes are generated (CSS Display 3's box tree, over the flat tree): an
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
} Kids;

static Kids frame_kids(const Frame * f) {
  Kids k;
  k.node = f->node;
  k.pseudo = f->pseudo;
  k.details = f->details;
  k.summary = f->summary;
  return k;
}

/* Whether `n` is an HTML details, and its first summary child. */
static bool details_of(const GLAY_Context * c, GLAY_Node n, GLAY_Node * summary) {
  const GLAY_StyledTree * t = c->tree;
  *summary = NULL;
  if (!html_named(c, n, "details")) {
    return false;
  }
  for (GLAY_Node k = t->first_child(t->user, n); k; k = t->next_sibling(t->user, k)) {
    if (t->kind(t->user, k) == GLAY_NODE_ELEMENT && html_named(c, k, "summary")) {
      *summary = k;
      break;
    }
  }
  return true;
}

/* The ::before, ::after or ::marker (`which`) of the box of pseudo-element `owner` of an element: the element's own
   (::GLAY_PSEUDO_NONE), a details' ::details-content, which takes the pseudo-elements an element does (CSS Pseudo 4,
   9.4: an element-backed pseudo-element), or a details' default summary, a list item with a ::marker; NONE where it
   has none. */
static GLAY_Pseudo pseudo_of(GLAY_Pseudo owner, GLAY_Pseudo which) {
  switch (owner) {
  case GLAY_PSEUDO_NONE: return which;
  case GLAY_PSEUDO_DETAILS_CONTENT:
    switch (which) {
    case GLAY_PSEUDO_BEFORE: return GLAY_PSEUDO_DETAILS_CONTENT_BEFORE;
    case GLAY_PSEUDO_AFTER: return GLAY_PSEUDO_DETAILS_CONTENT_AFTER;
    case GLAY_PSEUDO_SCROLL_MARKER_GROUP: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP;
    case GLAY_PSEUDO_SCROLL_MARKER: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER;
    case GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_START;
    case GLAY_PSEUDO_SCROLL_BUTTON_INLINE_START: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_START;
    case GLAY_PSEUDO_SCROLL_BUTTON_INLINE_END: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_END;
    case GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END;
    default: return GLAY_PSEUDO_DETAILS_CONTENT_MARKER;
    }
  case GLAY_PSEUDO_DEFAULT_SUMMARY: return which == GLAY_PSEUDO_MARKER ? GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER : GLAY_PSEUDO_NONE;
  default: return GLAY_PSEUDO_NONE;
  }
}

/* The ::marker of a ::before or ::after `pseudo` that is a list item (CSS Lists 3, 3.1). */
static GLAY_Pseudo generated_marker(GLAY_Pseudo pseudo) {
  switch (pseudo) {
  case GLAY_PSEUDO_BEFORE: return GLAY_PSEUDO_BEFORE_MARKER;
  case GLAY_PSEUDO_AFTER: return GLAY_PSEUDO_AFTER_MARKER;
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE: return GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER;
  default: return GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER;
  }
}

/* The kids of element `n` (its own box's or its contents'). */
static Kids element_kids(const GLAY_Context * c, GLAY_Node n) {
  Kids k;
  k.node = n;
  k.pseudo = GLAY_PSEUDO_NONE;
  k.details = details_of(c, n, &k.summary);
  return k;
}

/* The kids of a details' ::details-content. */
static Kids slot_kids(const Kids * details) {
  Kids k = *details;
  k.pseudo = GLAY_PSEUDO_DETAILS_CONTENT;
  k.details = false;
  return k;
}

/* The first item of `k`, or NULL. */
static void kids_first(const GLAY_Context * c, const Kids * k, GLAY_Node * n, GLAY_Pseudo * np) {
  const GLAY_StyledTree * t = c->tree;
  *np = GLAY_PSEUDO_NONE;
  if (k->pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY) {
    *n = NULL;
    return;
  }
  if (k->details) {
    *n = k->summary ? k->summary : k->node;
    *np = k->summary ? GLAY_PSEUDO_NONE : GLAY_PSEUDO_DEFAULT_SUMMARY;
    return;
  }
  *n = t->first_child(t->user, k->node);
  if (*n && k->pseudo == GLAY_PSEUDO_DETAILS_CONTENT && *n == k->summary) {
    *n = t->next_sibling(t->user, *n);
  }
}

/* The item of `k` after `prev` (of pseudo-element `pp`), or NULL. */
static void kids_next(const GLAY_Context * c, const Kids * k, GLAY_Node prev, GLAY_Pseudo pp, GLAY_Node * n, GLAY_Pseudo * np) {
  const GLAY_StyledTree * t = c->tree;
  *np = GLAY_PSEUDO_NONE;
  if (k->details) {
    *n = pp == GLAY_PSEUDO_DETAILS_CONTENT ? NULL : k->node;
    *np = pp == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_NONE : GLAY_PSEUDO_DETAILS_CONTENT;
    return;
  }
  *n = t->next_sibling(t->user, prev);
  if (*n && k->pseudo == GLAY_PSEUDO_DETAILS_CONTENT && *n == k->summary) {
    *n = t->next_sibling(t->user, *n);
  }
}

static void frame_place(const GLAY_Context * c, size_t count, Frame * f);

static GLAY_Result push(GLAY_Context * c, size_t count, const Frame * frame, GLAY_Error * error) {
  /* The depth counts the initial containing block and every element walked into, `display: contents` ones too: the
     limit bounds the walk's stack as well as the box tree. */
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (count == c->frame_cap) {
    size_t cap = c->frame_cap ? c->frame_cap * 2 : 64;
    Frame * grown = (Frame *)c->a->realloc_fn(c->a->ctx, c->frames, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory walking the tree", NULL);
    }
    c->frames = grown;
    c->frame_cap = cap;
  }
  c->frames[count] = *frame;
  frame_place(c, count, &c->frames[count]);
  return GLAY_OK;
}

/* Whether `style` reads the size of its own block axis, or its parent's, in a way a definite size changes the answer to
   (glay__box_block_dependent()): a percentage or a calculation of one, or a stretch, in a size, a gap, a flex basis or an inset.
   Anything it cannot read is taken to. */
static bool style_block_dependent(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id ids[] = {c->props.width, c->props.height, c->props.min_width, c->props.min_height, c->props.max_width,
      c->props.max_height, c->props.flex_basis, c->props.row_gap, c->props.column_gap, c->props.inset[0], c->props.inset[1],
      c->props.inset[2], c->props.inset[3]};
  for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
    GLAY_SizeValue sv;
    GLAY_Unit v;
    GLAY_LengthKind kind;
    bool clamped = false;
    const GMARK_CSS_Value * raw = glay__value_single(gmark_css_computed_root(style, ids[i]));
    if (!raw || glay__is_keyword(raw, "auto") || glay__is_keyword(raw, "none") || glay__is_keyword(raw, "content") ||
        glay__is_keyword(raw, "normal")) {
      continue;
    }
    if (glay__read_size(style, ids[i], &sv, NULL) != GLAY_OK) {
      return true;
    }
    if (sv.calc || glay__size_is_stretch(sv.kind)) {
      return true;
    }
    if (sv.kind == GLAY_SV_LENGTH &&
        (glay_length_resolve(sv.value, NULL, sv.zoom, &v, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED)) {
      return true;
    }
  }
  return false;
}

static GLAY_Result append(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const Made * made,
    GLAY_Box ** out, GLAY_Error * error) {
  GLAY_BoxInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.node = n;
  init.pseudo = pseudo;
  init.mode = made->mode;
  init.style = made->style;
  init.style_version = made->version;
  init.content_version = made->content;
  if ((r = glay_box_tree_append(c->boxes, parent, &init, out, error)) != GLAY_OK) {
    gmark_css_computed_free(made->style);
    return r;
  }
  glay__box_set_fieldset(*out, made->fieldset, made->legend);
  if (style_block_dependent(c, made->style)) {
    glay__box_mark_block_dependent(*out);
  }
  glay__box_set_skip(*out, &made->skip);
  glay__box_set_out_of_flow(*out, made->oof);
  glay__box_set_top(*out, made->top);
  if (c->split_host) {
    const GLAY_Box * host = c->split_host;
    glay__box_set_split_in(*out, host);
    c->split_host = NULL;
  }
  /* The map finds an element's own box (a split inline box's first part); a pseudo-element's box is found through it. */
  if (pseudo == GLAY_PSEUDO_NONE && made->mode != &c->inl.text_mode && made->mode != &c->inl.break_mode && !map_get(&c->map, n) &&
      !map_put(c->a, &c->map, n, *out)) {
    return fail(error, GLAY_ERR_OOM, "Out of memory indexing a box by its node", NULL);
  }
  return GLAY_OK;
}

/* A box whose style is another's: an anonymous block box (its parent's), a text run's (its element's), the later part
   of a split inline box (its element's). It takes its own reference. */
static GLAY_Result append_sharing(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const GLAY_Mode * mode,
    const GMARK_CSS_Computed_Style * style, uint64_t version, uint64_t content, GLAY_Box ** out, GLAY_Error * error) {
  Made m;
  memset(&m, 0, sizeof m);
  m.mode = mode;
  m.style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  m.version = version;
  m.content = content;
  if (!n) {
    GLAY_BoxInit init;
    GLAY_Result r;
    memset(&init, 0, sizeof init);
    init.anonymous = true;
    init.mode = mode;
    init.style = m.style;
    init.style_version = version;
    if ((r = glay_box_tree_append(c->boxes, parent, &init, out, error)) != GLAY_OK) {
      gmark_css_computed_free(m.style);
    }
    return r;
  }
  return append(c, parent, n, pseudo, &m, out, error);
}

/* The inline formatting context of block frame `block`, asked about once: its style as the root inline box's. */
static GLAY_Result ensure_ifc(GLAY_Context * c, size_t block, bool * settable, GLAY_Error * error) {
  Frame * bf = &c->frames[block];
  GLAY_Result r;
  if (bf->ifc == 0) {
    GMARK_CSS_Flow flow = box_flow(c, bf->box);
    bool ok = false;
    if ((r = container_check(c, bf->node, glay_box_pseudo(bf->box), bf->style, &flow, &ok, error)) != GLAY_OK) {
      return r;
    }
    bf->ifc = ok ? 1 : 2;
  }
  *settable = bf->ifc == 1;
  return GLAY_OK;
}

/* Where inline-level content of frame `fi` goes: the block container's box, or its anonymous block box (opened when none
   is), and inside it the inline boxes the frames above are, each continued in a new part when a block-level box has
   broken it since (CSS 2 §9.2.1.1). */
static GLAY_Result inline_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error) {
  size_t block = c->frames[fi].block;
  Frame * bf = &c->frames[block];
  GLAY_Box * parent = bf->box;
  GLAY_Result r;
  if (bf->mixed) {
    if (!bf->anon) {
      if (bf->dropped_space) {
        bf->dropped_space = false;
        if ((r = refuse(c, bf->node, GLAY_PSEUDO_NONE, "preserved white space at the start of an anonymous flex item", "6",
                 error)) != GLAY_OK) {
          return r;
        }
      }
      if ((r = append_sharing(c, bf->box, NULL, GLAY_PSEUDO_NONE, &c->anon_mode, bf->style, glay_box_style_version(bf->box), 0,
               &bf->anon, error)) != GLAY_OK) {
        return r;
      }
      bf->anon_gen++;
      bf->any_inline = false;
    }
    parent = bf->anon;
  }
  size_t from = block + 1;
  /* Every inline frame under one whose part is in the anonymous block open now has its part there too. */
  for (size_t j = fi; j > block; j--) {
    if (c->frames[j].kind == FRAME_INLINE && c->frames[j].gen == c->frames[block].anon_gen) {
      from = j + 1;
      parent = c->frames[j].box;
      break;
    }
  }
  for (size_t j = from; j <= fi; j++) {
    Frame * g = &c->frames[j];
    if (g->kind != FRAME_INLINE) {
      continue;
    }
    if (g->gen != c->frames[block].anon_gen) {
      GLAY_Box * part = NULL;
      if ((r = append_sharing(c, parent, g->node, glay_box_pseudo(g->box), &c->inl.inline_mode, g->style,
               glay_box_style_version(g->box), 0, &part, error)) != GLAY_OK ||
          (r = glay__inline_part_mark(&c->inl, g->box, GLAY_PART_NEXT, error)) != GLAY_OK ||
          (r = glay__inline_part_mark(&c->inl, part, GLAY_PART_PREV, error)) != GLAY_OK) {
        return r;
      }
      g->box = part;
      g->gen = c->frames[block].anon_gen;
    }
    parent = g->box;
  }
  c->frames[block].any_inline = true;
  *out = parent;
  return GLAY_OK;
}

static GLAY_Box * block_target(GLAY_Context * c, size_t fi);

/* Where an out-of-flow box of frame `fi` goes: where its static position is found (CSS 2 §10.6.4), in the inline box it
   is in, or in the anonymous block box open now, or in the block container's box. It opens and closes no anonymous block
   box and breaks no inline box. */
static GLAY_Result oof_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error) {
  size_t j = fi;
  while (c->frames[j].kind == FRAME_CONTENTS) {
    j--;
  }
  if (c->frames[j].kind == FRAME_INLINE) {
    return inline_target(c, fi, out, error);
  }
  const Frame * bf = &c->frames[c->frames[fi].block];
  if (bf->flex) {
    /* A child of a flex container ends the child text sequence before it, positioned or not (CSS Flexbox 1, 4). */
    /* In a legacy box it ends none (Chromium): the run goes on round it. */
    *out = bf->legacy ? bf->box : block_target(c, fi);
    return GLAY_OK;
  }
  *out = bf->anon ? bf->anon : bf->box;
  return GLAY_OK;
}

/* Where a block-level box of frame `fi` goes: its block container's box, after the anonymous block box open now, which
   it closes, breaking every inline box it is inside. */
static GLAY_Box * block_target(GLAY_Context * c, size_t fi) {
  size_t block = c->frames[fi].block;
  c->frames[block].anon = NULL;
  c->frames[block].dropped_space = false;
  /* The box appended next is inside the innermost of these inline boxes, though not its child (append()). */
  c->split_host = NULL;
  for (size_t j = fi; j > block; j--) {
    if (c->frames[j].kind == FRAME_INLINE) {
      if (!c->split_host) {
        c->split_host = c->frames[j].box;
      }
    }
  }
  /* Every inline frame under one already broken is broken. */
  for (size_t j = fi; j > block; j--) {
    if (c->frames[j].kind == FRAME_INLINE) {
      if (c->frames[j].split) {
        break;
      }
      c->frames[j].split = true;
    }
  }
  return c->frames[block].box;
}

/* `p` one inline box of style `style` further in: what being in it says, outermost first. */
static void place_enter(const GLAY_Context * c, Place * p, const GMARK_CSS_Computed_Style * style) {
  GLAY_RubyRole role = glay__ruby_role_of(&c->props, style);
  p->ruby = p->ruby || role != GLAY_RUBY_NONE;
  p->annotation = p->annotation || role == GLAY_RUBY_TEXT || role == GLAY_RUBY_TEXT_CONTAINER;
  if (glay__inline_shifted(&c->inl, style)) {
    p->shifted = style;
  }
}

static Place place_of(const GLAY_Context * c, size_t fi) {
  const Frame * f = &c->frames[fi];
  Place p;
  p.container = c->frames[f->block].style;
  p.parent = f->inline_in;
  p.block = f->block;
  p.shifted = f->shifted;
  p.ruby = f->ruby;
  p.annotation = f->annotation;
  p.legacy = c->frames[f->block].legacy;
  /* In a legacy box an inline box's content is in the anonymous item its run makes, and no items. */
  p.item = c->frames[f->block].flex && !(p.legacy && f->inline_in);
  return p;
}

/* What being directly in `f`, the frame about to be pushed on `count` others, says of a box. */
static void frame_place(const GLAY_Context * c, size_t count, Frame * f) {
  if (f->kind == FRAME_BLOCK) {
    f->inline_in = NULL;
    f->shifted = NULL;
    /* A block ruby's children are in its ruby container (CSS Ruby 1, 2.1.2). */
    f->ruby = f->style && glay__ruby_role_of(&c->props, f->style) == GLAY_RUBY_PRINCIPAL;
    f->annotation = false;
    return;
  }
  {
    const Frame * under = &c->frames[count - 1];
    Place p;
    memset(&p, 0, sizeof p);
    p.shifted = under->shifted;
    p.ruby = under->ruby;
    p.annotation = under->annotation;
    f->inline_in = under->inline_in;
    if (f->kind == FRAME_INLINE) {
      place_enter(c, &p, f->style); /* the nearest shifted box: the innermost, each entered after those around it */
      f->inline_in = f->style;
    }
    f->shifted = p.shifted;
    f->ruby = p.ruby;
    f->annotation = p.annotation;
  }
}

/* Text set in a `display: contents` element's (or pseudo-element's) style, which no box of its own has checked: its
   inline properties. */
static GLAY_Result loose_text_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo,
    const GMARK_CSS_Computed_Style * style, bool * ok, GLAY_Error * error) {
  InlineRefusal ir;
  GLAY_Result r;
  ir.c = c;
  ir.node = node;
  ir.pseudo = pseudo;
  if ((r = glay__inline_check_style(&c->inl, style, inline_refuse, &ir, ok, error)) != GLAY_OK || !*ok) {
    return r;
  }
  return ledger(c, node, pseudo, style, LEDGER_INLINE, error);
}

/* ---- ::first-line and ::first-letter ---- */

/* The style of `node` (`pseudo`) made from `parent` and `first_line_parent` (the styled tree's style_with_parents), for a
   box that does not inherit from its parent in the tree. The caller has checked that the tree has the callback. */
static GLAY_Result parented_style(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  uint64_t v = 0;
  GLAY_Result r;
  *out = NULL;
  if ((r = c->tree->style_with_parents(c->tree->user, node, pseudo, parent, first_line_parent, out, &v, error)) != GLAY_OK) {
    return r;
  }
  if (!*out) {
    return fail(error, GLAY_ERR_INTERNAL, "The styled tree gave no style made from parents to a box it styles", "style_with_parents");
  }
  c->parented = true;
  return GLAY_OK;
}

/* Whether a pseudo-element's style sets anything: a declaration won in its cascade. One with no cascade (a style made
   from a block) is taken to. */
static bool sets_anything(const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Cascaded * k;
  if (!s) {
    return false;
  }
  k = gmark_css_computed_cascaded(s);
  return !k || gmark_css_cascaded_count(k) > 0;
}

static void fl_cancel(GLAY_Context * c) {
  gmark_css_computed_free(c->fl_style);
  c->fl_style = NULL;
  c->fl_origin = NULL;
  c->fl_moved = false;
  c->fl_punct = NULL;
  c->fl_more = NULL;
  while (c->fl_nest_count) {
    gmark_css_computed_free(c->fl_nest[--c->fl_nest_count].style);
  }
}

/* A pending ::first-letter set aside while the walk is in an out-of-flow box, whose text is on no line of the box the
   letter waits for (CSS Pseudo 4, 2.3: its first formatted line is of its in-flow content). */
typedef struct FlState {
  GMARK_CSS_Computed_Style * style;
  const GMARK_CSS_Computed_Style * origin;
  uint64_t version;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  size_t frame;
  bool moved;
  struct FlNest * nest;
  size_t nest_count, nest_cap;
  GLAY_Box * punct;
  size_t punct_skip;
  Place punct_place;
  GLAY_Box * more, * more_outer;
  const void * more_style;
} FlState;

/* Set the pending letter aside into `*out` (NULL where there is none). */
static GLAY_Result fl_suspend(GLAY_Context * c, FlState ** out, GLAY_Error * error) {
  FlState * s;
  *out = NULL;
  if (!c->fl_style && !c->fl_punct && !c->fl_more) {
    return GLAY_OK;
  }
  if (!(s = (FlState *)c->a->malloc_fn(c->a->ctx, sizeof *s))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-letter", NULL);
  }
  s->style = c->fl_style;
  s->origin = c->fl_origin;
  s->version = c->fl_version;
  s->node = c->fl_node;
  s->pseudo = c->fl_pseudo;
  s->frame = c->fl_frame;
  s->moved = c->fl_moved;
  s->nest = c->fl_nest;
  s->nest_count = c->fl_nest_count;
  s->nest_cap = c->fl_nest_cap;
  s->punct = c->fl_punct;
  s->punct_skip = c->fl_punct_skip;
  s->punct_place = c->fl_punct_place;
  s->more = c->fl_more;
  s->more_outer = c->fl_more_outer;
  s->more_style = c->fl_more_style;
  c->fl_style = NULL;
  c->fl_origin = NULL;
  c->fl_moved = false;
  c->fl_nest = NULL;
  c->fl_nest_count = c->fl_nest_cap = 0;
  c->fl_punct = NULL;
  c->fl_more = NULL;
  *out = s;
  return GLAY_OK;
}

/* Take up again the letter `s` set aside (NULL: none), what is pending now being the box's own, which ends with it. */
static void fl_resume(GLAY_Context * c, FlState * s) {
  if (!s) {
    return;
  }
  fl_cancel(c);
  c->a->free_fn(c->a->ctx, c->fl_nest);
  c->fl_style = s->style;
  c->fl_origin = s->origin;
  c->fl_version = s->version;
  c->fl_node = s->node;
  c->fl_pseudo = s->pseudo;
  c->fl_frame = s->frame;
  c->fl_moved = s->moved;
  c->fl_nest = s->nest;
  c->fl_nest_count = s->nest_count;
  c->fl_nest_cap = s->nest_cap;
  c->fl_punct = s->punct;
  c->fl_punct_skip = s->punct_skip;
  c->fl_punct_place = s->punct_place;
  c->fl_more = s->more;
  c->fl_more_outer = s->more_outer;
  c->fl_more_style = s->more_style;
  c->a->free_fn(c->a->ctx, s);
}

/* The ::first-line, and the ::first-letter, of a block container whose box is `pseudo`'s: its element's, or for a
   details' slot (::details-content) the slot's own, which CSS Pseudo 4, 9.4 gives an element-backed pseudo-element as
   it does an element. */
static GLAY_Pseudo line_pseudo_of(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE : GLAY_PSEUDO_FIRST_LINE;
}

static GLAY_Pseudo letter_pseudo_of(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER : GLAY_PSEUDO_FIRST_LETTER;
}

/* The ::first-line and ::first-letter of the block container of frame `fi`, just pushed (CSS Pseudo 4, 2 and 3): a
   ::first-line that sets anything is kept for the layout, which styles its block's first formatted line with it
   (inline.c), with what it sets that is not built refused; a ::first-letter that does waits for the first text of
   that line (first_letter()). */
static GLAY_Result block_pseudos(GLAY_Context * c, size_t fi, GLAY_Error * error) {
  const Frame * f = &c->frames[fi];
  const GLAY_Pseudo lp = line_pseudo_of(f->pseudo), tp = letter_pseudo_of(f->pseudo);
  GMARK_CSS_Computed_Style * s = NULL;
  uint64_t v = 0;
  GLAY_Result r;
  if ((r = c->tree->style(c->tree->user, f->node, lp, &s, &v, error)) != GLAY_OK) {
    return r;
  }
  if (sets_anything(s)) {
    if (!seen_add(c->a, &c->typo, f->node, 1)) {
      gmark_css_computed_free(s);
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-line", NULL);
    }
    if ((r = ledger_over(c, f->node, lp, s, f->style, LEDGER_LAYOUT | LEDGER_INLINE, error)) != GLAY_OK ||
        (r = glay__inline_first_line_put(&c->inl, f->box, s, error)) != GLAY_OK) {
      gmark_css_computed_free(s);
      return r;
    }
  }
  gmark_css_computed_free(s);
  s = NULL;
  if ((r = c->tree->style(c->tree->user, f->node, tp, &s, &v, error)) != GLAY_OK) {
    return r;
  }
  if (sets_anything(s)) {
    if (!seen_add(c->a, &c->typo, f->node, 2)) {
      gmark_css_computed_free(s);
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-letter", NULL);
    }
    if (c->fl_style) {
      /* Its first letter is an outer block's ::first-letter's too: the two nest (CSS Pseudo 4, 3.2), the inner made from
         the outer when the letter is found (first_letter()). */
      if (c->fl_nest_count == c->fl_nest_cap) {
        size_t cap = c->fl_nest_cap ? c->fl_nest_cap * 2 : 4;
        struct FlNest * m = cap > SIZE_MAX / sizeof *m ? NULL : (struct FlNest *)c->a->malloc_fn(c->a->ctx, cap * sizeof *m);
        if (!m) {
          gmark_css_computed_free(s);
          return fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-letter", NULL);
        }
        if (c->fl_nest_count) {
          memcpy(m, c->fl_nest, c->fl_nest_count * sizeof *m);
        }
        c->a->free_fn(c->a->ctx, c->fl_nest);
        c->fl_nest = m;
        c->fl_nest_cap = cap;
      }
      c->fl_nest[c->fl_nest_count].node = f->node;
      c->fl_nest[c->fl_nest_count].pseudo = tp;
      c->fl_nest[c->fl_nest_count].style = s;
      c->fl_nest[c->fl_nest_count].version = v;
      c->fl_nest_count++;
      return GLAY_OK;
    }
    c->fl_style = s;
    c->fl_origin = f->style;
    c->fl_version = v;
    c->fl_node = f->node;
    c->fl_pseudo = tp;
    c->fl_frame = fi;
    c->fl_moved = false;
    return GLAY_OK;
  }
  gmark_css_computed_free(s);
  return GLAY_OK;
}

/* Box `box`, whose text is the `len` bytes at `s`, says where in the text node being generated they are, when they are a
   slice of its data; else that they are not. */
static void text_source(GLAY_Context * c, GLAY_Box * box, const char * s, size_t len) {
  /* (Compared as integers: `s` need not point into the same object.) */
  uintptr_t base = (uintptr_t)c->text_base, at = (uintptr_t)s;
  bool in = c->text_base && c->text_node && at >= base && at - base <= c->text_base_length && len <= c->text_base_length - (at - base);
  glay__box_set_text_source(box, in ? c->text_node : NULL, in ? (size_t)(at - base) : 0);
}

/* The text of frame `fi` as a text run, in `style` (`*out`, when given, the run). */
static GLAY_Result text_run(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Box * parent = NULL, * box = NULL;
  GLAY_Result r;
  if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK ||
      (r = append_sharing(c, parent, n, GLAY_PSEUDO_NONE, &c->inl.text_mode, style, glay_box_style_version(parent), version,
           &box, error)) != GLAY_OK) {
    return r;
  }
  if (out) {
    *out = box;
  }
  if ((r = glay__box_set_text(box, s, len, error)) != GLAY_OK) {
    return r;
  }
  text_source(c, box, s, len);
  return GLAY_OK;
}

static GLAY_Result text_append(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  return text_run(c, fi, n, style, s, len, version, NULL, error);
}

/* The typographic character unit (CSS Text 3, 1.4: a grapheme cluster) at byte `at` of `s`: where it ends, with its
   first code point, which classes it, in `*cp`; 0 for ill-formed UTF-8. */
static size_t letter_unit(const char * s, size_t len, size_t at, uint32_t * cp) {
  bool valid = true;
  size_t end = at + guni_utf8_decode(s + at, len - at, cp, &valid);
  while (valid && end < len && !guni_break_at(NULL, s, len, end)) {
    uint32_t more;
    end += guni_utf8_decode(s + end, len - end, &more, &valid);
  }
  return valid ? end : 0;
}

/* A typographic space of the first-letter pattern: Zs, but not U+3000 IDEOGRAPHIC SPACE (CSS Pseudo 4, 3.1). */
static bool typographic_space(uint32_t cp) {
  return cp != 0x3000 && (guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)) != 0;
}

/* The punctuation that goes on after a first letter, from byte `at` of `s`: punctuation other than opening punctuation
   and dashes, with the typographic spaces between, but no word separator (CSS Pseudo 4, 3.1; of CSS Text 3's word
   separators the spaces are U+0020 and U+00A0, the others being punctuation). Where the first-letter text then ends,
   `at` for none. */
static size_t letter_following(const char * s, size_t len, size_t at) {
  size_t end = at;
  while (at < len) {
    uint32_t cp;
    size_t next = letter_unit(s, len, at, &cp);
    uint32_t mask = next ? guni_general_category_mask(cp) : 0;
    if ((mask & GUNI_GC_MASK_P) &&
        !(mask & (GUNI_GC_MASK(GUNI_GC_OPEN_PUNCTUATION) | GUNI_GC_MASK(GUNI_GC_DASH_PUNCTUATION)))) {
      end = next;
    }
    else if (!next || !typographic_space(cp) || cp == 0x20 || cp == 0xA0) {
      break;
    }
    at = next;
  }
  return end;
}

/* What `s` begins with, for a ::first-letter (CSS Pseudo 4, 3.1). */
typedef enum FirstText {
  FIRST_BLANK,  /* white space alone, which the letter may come after */
  FIRST_PUNCT,  /* punctuation to its end, which a letter in the text after may follow */
  FIRST_LETTER, /* the first-letter text, from `*start` to `*end` */
  FIRST_NONE    /* something else: no first-letter text */
} FirstText;

/* The first-letter text of `s` in `style`: (P (Zs|P)*)? (L|N|S) ((Zs|P−(Ps|Pd))* (P−(Ps|Pd)))?, over typographic
   character units, Zs without U+3000 and, after the letter, without the word separators. `punct`: punctuation before
   `s` waits for its letter, so white space at its start is between the two; else it is before the first-letter text,
   which begins at `*start`. White space that collapses is a space there; a preserved segment break or tab is not.
   `dutch`: the content language is Dutch, whose initial "ij" is one letter (CSS Pseudo 4, 3.1). */
static FirstText letter_match(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const char * s, size_t len,
    bool punct, bool dutch, size_t * start, size_t * end) {
  size_t at = 0, next = 0;
  uint32_t cp = 0;
  *start = *end = 0;
  while (!punct && at < len) {
    if (!(next = letter_unit(s, len, at, &cp)) ||
        !((guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)) || cp == '\t' || cp == '\n' ||
            cp == '\r' || cp == '\f')) {
      break;
    }
    at = next;
  }
  *start = at;
  for (;;) {
    uint32_t mask;
    if (at >= len) {
      return punct ? FIRST_PUNCT : FIRST_BLANK;
    }
    if (!(next = letter_unit(s, len, at, &cp))) {
      return FIRST_NONE;
    }
    mask = guni_general_category_mask(cp);
    if (mask & GUNI_GC_MASK_P) {
      punct = true;
    }
    else if (mask & (GUNI_GC_MASK_L | GUNI_GC_MASK_N | GUNI_GC_MASK_S)) {
      break;
    }
    else if (!punct || !(typographic_space(cp) || ((cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f') &&
                                                      glay__inline_collapsible(&c->inl, style, s + at, 1)))) {
      return FIRST_NONE;
    }
    at = next;
  }
  at = next;
  /* "IJ" and "ij", and with the acute accent that stresses it, "Íj́" and "íj́". */
  if (dutch && at < len && (cp == 'i' || cp == 'I' || cp == 0xED || cp == 0xCD)) {
    uint32_t j = 0;
    next = letter_unit(s, len, at, &j);
    if (next && j == (cp == 'i' || cp == 0xED ? (uint32_t)'j' : (uint32_t)'J')) {
      at = next;
    }
  }
  *end = letter_following(s, len, at);
  return FIRST_LETTER;
}

/* Whether the content language of the block container whose ::first-letter waits is Dutch. */
static bool letter_dutch(const GLAY_Context * c) {
  GLAY_Lang l = node_lang(c, c->fl_node);
  return l.tag && l.length >= 2 && (l.tag[0] == 'n' || l.tag[0] == 'N') && (l.tag[1] == 'l' || l.tag[1] == 'L') &&
         (l.length == 2 || l.tag[2] == '-');
}

/* Text node `n`'s `s`, after a first letter whose text ran to the end of the text before it: punctuation at its start
   is the first-letter text's too, where the two are one element's and nothing is between them (CSS Pseudo 4, 3.1: a
   comment, or an element that makes no box, parts no text). What is left is returned in `*taken` bytes on. */
static GLAY_Result letter_more(GLAY_Context * c, size_t fi, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, size_t * taken, GLAY_Error * error) {
  GLAY_Box * box = c->fl_more, * outer = c->fl_more_outer, * target = NULL;
  size_t n0 = 0, end;
  const char * t;
  char * buf;
  GLAY_Result r;
  *taken = 0;
  c->fl_more = NULL;
  if ((r = inline_target(c, fi, &target, error)) != GLAY_OK) {
    return r;
  }
  if (target != glay_box_parent(outer) || glay__inflow_next(outer) || (const void *)style != c->fl_more_style ||
      !(end = letter_following(s, len, 0))) {
    return GLAY_OK;
  }
  t = glay_box_text(box, &n0);
  if (!t || !(buf = (char *)c->a->malloc_fn(c->a->ctx, n0 + end))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making a first letter", NULL);
  }
  memcpy(buf, t, n0);
  memcpy(buf + n0, s, end);
  r = glay__box_set_text(box, buf, n0 + end, error);
  c->a->free_fn(c->a->ctx, buf);
  glay__box_set_text_source(box, NULL, 0); /* its text is now the data of two nodes */
  *taken = end;
  if (end == len) {
    c->fl_more = box;
  }
  return r;
}

/* The pending ::first-letter's box, before it is made around text of `style` in `place`: made from that style when it is
   not its element's (CSS Pseudo 4, 3.1: "even if that text is in a descendant", it inherits from the box it is in), and
   checked as an inline box of its style is. `*ok` false: it is not made (refused), and the pending ::first-letter is
   dropped: its text is then ordinary text. */
static GLAY_Result letter_ready(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const Place * place, bool * ok,
    GLAY_Error * error) {
  GLAY_Node node = c->fl_node;
  InlineRefusal ir;
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS];
  GLAY_Result r;
  *ok = false;
  if (style != c->fl_origin) {
    /* Inside an inline box (or a block box it was looked for in): the letter's box wraps it there and inherits from that
       box, not from its element. */
    if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS)) {
      GMARK_CSS_Computed_Style * in = NULL;
      if ((r = parented_style(c, node, c->fl_pseudo, style, NULL, &in, error)) != GLAY_OK) {
        return r;
      }
      gmark_css_computed_free(c->fl_style);
      c->fl_style = in;
    }
    else if (glay__inline_first_line_props(&c->inl, style, c->fl_origin, ids) > 0 &&
             (r = refuse(c, node, c->fl_pseudo,
                  "::first-letter inside a box whose font or line height is not its element's (the styled tree has no "
                  "style_with_parents to inherit from that box)",
                  "-", error)) != GLAY_OK) {
      return r;
    }
  }
  /* The box, checked as an inline box of its style is. */
  ir.c = c;
  ir.node = node;
  ir.pseudo = c->fl_pseudo;
  if ((r = inline_element(c, node, c->fl_pseudo, c->fl_style, NULL, place, ok, error)) != GLAY_OK) {
    return r;
  }
  if (!*ok) {
    fl_cancel(c);
    return GLAY_OK;
  }
  *ok = false;
  if (!glay__is_keyword(gmark_css_computed_root(c->fl_style, c->inl.p.float_), "none") &&
      (r = refuse(c, node, c->fl_pseudo, "::first-letter: float", "7", error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__inline_check_initial_letter(&c->inl, c->fl_style, inline_refuse, &ir, error)) != GLAY_OK) {
    return r;
  }
  if (c->fl_nest_count && !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS)) {
    fl_cancel(c);
    return refuse(c, node, c->fl_pseudo,
        "::first-letter inside another block's ::first-letter (the styled tree has no style_with_parents to nest them)", "-",
        error);
  }
  *ok = true;
  return GLAY_OK;
}

/* The pending ::first-letter's box, ready (letter_ready()), holding the `k` bytes of `text`, as the last child of `parent`
   (`*out`), with the ::first-letters of the blocks inside its element nested in it, each made from the one around it
   (CSS Pseudo 4, 3.2; markup's recipe: `parent` the one around it and no first-line parent) and checked as the outermost
   is. Only the innermost can be the initial letter, the others having `initial-letter: normal`. The pending
   ::first-letter is then done. */
static GLAY_Result letter_build(GLAY_Context * c, GLAY_Box * parent, const Place * place, const char * text, size_t k,
    const void * more, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Box * box = NULL;
  InlineRefusal ir;
  Made made;
  bool ok = false;
  GLAY_Result r;
  memset(&made, 0, sizeof made);
  made.makes_box = true;
  made.mode = &c->inl.inline_mode;
  made.style = c->fl_style;
  made.version = c->fl_version;
  c->fl_style = NULL;
  if ((r = append(c, parent, c->fl_node, c->fl_pseudo, &made, &box, error)) != GLAY_OK) {
    fl_cancel(c);
    return r;
  }
  *out = box;
  ir.c = c;
  for (size_t j = 0; j < c->fl_nest_count; j++) {
    GMARK_CSS_Computed_Style * in = NULL;
    GLAY_Node nn = c->fl_nest[j].node;
    GLAY_Pseudo np = c->fl_nest[j].pseudo;
    GLAY_Box * inner = NULL;
    if ((r = parented_style(c, nn, np, (const GMARK_CSS_Computed_Style *)glay_box_style(box), NULL, &in, error)) !=
        GLAY_OK) {
      fl_cancel(c);
      return r;
    }
    ir.node = nn;
    ir.pseudo = np;
    if ((r = inline_element(c, nn, np, in, NULL, place, &ok, error)) != GLAY_OK ||
        (ok && !glay__is_keyword(gmark_css_computed_root(in, c->inl.p.float_), "none") &&
            (r = refuse(c, nn, np, "::first-letter: float", "7", error)) != GLAY_OK) ||
        (ok && (r = glay__inline_check_initial_letter(&c->inl, in, inline_refuse, &ir, error)) != GLAY_OK)) {
      gmark_css_computed_free(in);
      fl_cancel(c);
      return r;
    }
    if (!ok) {
      gmark_css_computed_free(in);
      break; /* refused: the letter goes in the boxes made so far */
    }
    memset(&made, 0, sizeof made);
    made.makes_box = true;
    made.mode = &c->inl.inline_mode;
    made.style = in;
    made.version = c->fl_nest[j].version;
    if ((r = append(c, box, nn, np, &made, &inner, error)) != GLAY_OK) {
      fl_cancel(c);
      return r;
    }
    box = inner;
  }
  fl_cancel(c);
  if (more) {
    c->fl_more = box;
    c->fl_more_outer = *out;
    c->fl_more_style = more;
  }
  if ((r = glay__box_set_text(box, text, k, error)) != GLAY_OK) {
    return r;
  }
  text_source(c, box, text, k);
  return GLAY_OK;
}

/* The punctuation waiting in text run `c->fl_punct` has a letter after it, in text `s` of `len` bytes (in `style`) of
   frame `fi`. In the same element, the run's last box, the first-letter text is the punctuation and this text's letter
   (and what follows it), as it would be in one text node. In another box the first-letter text runs across boxes, and
   "the user agent may create the ::first-letter pseudo-element ... from one of the elements, or all elements, or simply
   not create the pseudo-element(s)" (CSS Pseudo 4, 3.3): it is made from the first, the punctuation's, as both pinned
   browsers make it, and the letter stays outside it. Either way the box goes after the white space before the
   punctuation, which stays in the run, and this text, or what the box does not take of it, is a text run after it:
   `at`, when the text is already one (generated content's, first_letter_run()), keeps it. */
static GLAY_Result letter_from_punctuation(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    const char * s, size_t len, uint64_t version, GLAY_Box * at, GLAY_Error * error) {
  GLAY_Box * run = c->fl_punct, * box = NULL, * target = NULL;
  Place place = c->fl_punct_place;
  size_t skip = c->fl_punct_skip, n0 = 0, k, taken = 0;
  const char * t = glay_box_text(run, &n0);
  char * buf;
  bool ok = false, same;
  GLAY_Result r;
  c->fl_punct = NULL;
  if (!t || skip >= n0) {
    fl_cancel(c);
    return fail(error, GLAY_ERR_INTERNAL, "A text run waiting to begin a first letter lost its text", NULL);
  }
  if (!at && (r = inline_target(c, fi, &target, error)) != GLAY_OK) {
    fl_cancel(c);
    return r;
  }
  /* Generated content's run is never the next of the same style: one pseudo-element's text is one run, but where an
     image parts it. */
  same = !at && target == glay_box_parent(run) && !glay__inflow_next(run) && (const void *)style == glay_box_style(run);
  if (!(buf = (char *)c->a->malloc_fn(c->a->ctx, n0 - skip + len))) {
    fl_cancel(c);
    return fail(error, GLAY_ERR_OOM, "Out of memory making a first letter", NULL);
  }
  memcpy(buf, t + skip, n0 - skip);
  k = n0 - skip;
  if (same) {
    size_t from = 0;
    memcpy(buf + k, s, len);
    if (letter_match(c, style, buf, n0 - skip + len, false, letter_dutch(c), &from, &k) != FIRST_LETTER ||
        from || k <= n0 - skip) {
      c->a->free_fn(c->a->ctx, buf);
      fl_cancel(c);
      return fail(error, GLAY_ERR_INTERNAL, "Punctuation and a letter made no first letter", NULL);
    }
    taken = k - (n0 - skip);
  }
  r = letter_ready(c, (const GMARK_CSS_Computed_Style *)glay_box_style(run), &place, &ok, error);
  if (r == GLAY_OK && ok && (r = glay__box_set_text(run, t, skip, error)) == GLAY_OK &&
      (r = letter_build(c, glay_box_parent(run), &place, buf, k, taken == len ? (const void *)style : NULL, &box,
           error)) == GLAY_OK) {
    glay__box_move_after(box, run);
  }
  c->a->free_fn(c->a->ctx, buf);
  if (r != GLAY_OK) {
    return r;
  }
  if (!ok) {
    taken = 0;
  }
  if (at) {
    return GLAY_OK; /* its text stays in its run */
  }
  return taken < len ? text_append(c, fi, n, style, s + taken, len - taken, version, error) : GLAY_OK;
}

/* Text node `n` of frame `fi` holds the first letter its block's pending ::first-letter takes (CSS Pseudo 4, 3.1): an
   inline box of the ::first-letter's style holding the letter, with the punctuation before and after it, as the first
   child of the box the text goes into, and the rest of the text after it; white space before it is text before it.
   Punctuation after it in another element stays out of it, and punctuation before it in another element takes it (the
   first-letter text is in more than one element, and 3.3 lets it be made "from one of the elements": made from the first,
   letter_from_punctuation()). With no letter after, that punctuation is no first-letter text: "If no qualifying text
   exists, then there is no first-letter text" (3.2).
   `run`, when given, is the text run that already holds the text (generated content's, first_letter_run()), in `*at`:
   it keeps the text before the letter, and the rest goes to a run after the letter's box. */
static GLAY_Result first_letter_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box * run, const Place * at, GLAY_Error * error);

static GLAY_Result first_letter(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  return first_letter_in(c, fi, n, style, s, len, version, NULL, NULL, error);
}

/* All of the text as it is: a text run of frame `fi`, or the run that already holds it. */
static GLAY_Result letter_none(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box * run, GLAY_Error * error) {
  return run ? GLAY_OK : text_append(c, fi, n, style, s, len, version, error);
}

static GLAY_Result first_letter_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box * run, const Place * at, GLAY_Error * error) {
  GLAY_Box * parent = NULL, * box = NULL, * rest = NULL;
  Place place;
  size_t skip = 0, k = 0, from = 0, end = 0;
  bool ok = false;
  FirstText kind;
  GLAY_Result r;
  while (skip < len && (s[skip] == ' ' || s[skip] == '\t' || s[skip] == '\n' || s[skip] == '\r' || s[skip] == '\f')) {
    skip++;
  }
  /* White space before the letter stays text before it, on its line (where white space that collapses is collapsed
     away at the line's start): the first-letter text is the first text of the pattern "if it is not preceded by any
     other in-flow content (such as images or inline tables)" (CSS Pseudo 4, 3.2), and white space is not other content
     but the start of the same text, as both pinned browsers have it. A preserved segment break in it ends the first
     formatted line before the letter, and a first line with no letter has no first-letter text (3.2's note on an
     empty first line). */
  for (size_t i = 0; i < skip; i++) {
    if ((s[i] == '\n' || s[i] == '\r') && !glay__inline_collapsible(&c->inl, style, "\n", 1)) {
      fl_cancel(c);
      return letter_none(c, fi, n, style, s, len, version, run, error);
    }
  }
  if (skip == len) {
    /* White space alone (some of it preserved, or the caller would not have asked): the letter may be in the text
       after it, which is still looked in. */
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  kind = letter_match(c, style, s, len, c->fl_punct != NULL, letter_dutch(c), &from, &end);
  if (c->fl_punct) {
    /* Punctuation waits in another text run before this text: a letter here (after more punctuation or none) makes the
       ::first-letter around that punctuation, and this text stays out of it; more punctuation keeps it waiting; anything
       else means there is no first letter. */
    if (kind == FIRST_LETTER) {
      return letter_from_punctuation(c, fi, n, style, s, len, version, run, error);
    }
    if (kind == FIRST_NONE) {
      fl_cancel(c);
    }
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (kind == FIRST_BLANK) {
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (kind == FIRST_NONE) {
    fl_cancel(c);
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  skip = from;
  k = end - from;
  if (kind == FIRST_PUNCT) {
    /* Punctuation alone may begin a first letter whose letter is in another box: it waits for the text after it. */
    if (run) {
      box = run;
    }
    else if ((r = text_run(c, fi, n, style, s, len, version, &box, error)) != GLAY_OK) {
      return r;
    }
    c->fl_punct = box;
    c->fl_punct_skip = skip;
    c->fl_punct_place = run ? *at : place_of(c, fi);
    return GLAY_OK;
  }
  place = run ? *at : place_of(c, fi);
  if ((r = letter_ready(c, style, &place, &ok, error)) != GLAY_OK) {
    return r;
  }
  if (!ok) {
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (run) {
    /* The box, then the rest, after the run, which keeps the white space before the letter (its own text, `s`, read
       to the end before it is cut). */
    parent = glay_box_parent(run);
    if ((r = letter_build(c, parent, &place, s + skip, k, NULL, &box, error)) != GLAY_OK) {
      return r;
    }
    glay__box_move_after(box, run);
    if (skip + k < len) {
      if ((r = append_sharing(c, parent, glay_box_node(run), glay_box_pseudo(run), &c->inl.text_mode, style,
               glay_box_style_version(run), 0, &rest, error)) != GLAY_OK ||
          (r = glay__box_set_text(rest, s + skip + k, len - skip - k, error)) != GLAY_OK) {
        return r;
      }
      glay__box_move_after(rest, box);
    }
    return glay__box_set_text(run, s, skip, error);
  }
  if (skip && (r = text_append(c, fi, n, style, s, skip, version, error)) != GLAY_OK) {
    fl_cancel(c);
    return r;
  }
  if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK) {
    fl_cancel(c);
    return r;
  }
  if ((r = letter_build(c, parent, &place, s + skip, k, skip + k == len ? (const void *)style : NULL, &box,
           error)) != GLAY_OK) {
    return r;
  }
  return skip + k < len ? text_append(c, fi, n, style, s + skip + k, len - skip - k, version, error) : GLAY_OK;
}

/* Text run `run` of generated content, in `*at`, while a ::first-letter waits: its text looked in as a text node's is
   (first_letter_in()). White space that collapses is passed over, as text_given() passes it. */
static GLAY_Result first_letter_run(GLAY_Context * c, GLAY_Box * run, const Place * at, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(run);
  size_t len = 0;
  const char * s = glay_box_text(run, &len);
  if (!s || !len || glay__inline_collapsible(&c->inl, style, s, len)) {
    return GLAY_OK;
  }
  return first_letter_in(c, 0, glay_box_node(run), style, s, len, 0, run, at, error);
}

/* A text node in frame `fi` (CSS 2 §9.2.2.1: an anonymous inline box of its parent's style). All white space that
   collapses generates nothing where nothing inline has gone into its block container yet, or between block-level boxes
   (CSS Text 3, 4.1.1 removes it at a line's start; §9.2.1.1 lets white space between blocks make no anonymous block). */
static GLAY_Result text_styled(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error);

static GLAY_Result text(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Error * error) {
  return text_styled(c, fi, n, c->frames[fi].style, error);
}

static GLAY_Result loose_text_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo,
    const GMARK_CSS_Computed_Style * style, bool * ok, GLAY_Error * error);

/* The same, in `style`: the frame's, or the parent's of white space moved with a run-in sequence. */
static GLAY_Result text_given(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

static GLAY_Result text_styled(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  const char * s = NULL;
  size_t len = 0;
  uint64_t version = 0;
  GLAY_Result r = c->tree->text(c->tree->user, n, &s, &len, &version, error);
  Frame * bf = &c->frames[c->frames[fi].block];
  if (r != GLAY_OK) {
    return r;
  }
  if (bf->flex && !bf->anon) {
    /* CSS Flexbox 1, 4: a child text sequence of document white space alone is not rendered, whatever its
       white-space. */
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || s[i] == '\f')) {
      i++;
    }
    if (i == len) {
      bf->dropped_space = bf->dropped_space || !glay__inline_collapsible(&c->inl, style, s, len);
      return GLAY_OK;
    }
  }
  return text_given(c, fi, n, style, s, len, version, error);
}

/* Text of `len` bytes in frame `fi`, as a text node of node `n` would be (an `img` that represents text gives its own). */
static GLAY_Result text_given_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

static GLAY_Result text_given(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  GLAY_Result r;
  /* The boxes it makes of the data of a text node say where in it their text is (glay_box_text_source()); the text of an
     element's own (an `img`'s alternative text, a default summary's) is no node's data. */
  if (c->tree->kind(c->tree->user, n) == GLAY_NODE_TEXT) {
    c->text_node = n;
    c->text_base = s;
    c->text_base_length = len;
  }
  r = text_given_in(c, fi, n, style, s, len, version, error);
  c->text_node = NULL;
  c->text_base = NULL;
  c->text_base_length = 0;
  return r;
}

static GLAY_Result text_given_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  const Frame * bf = &c->frames[f->block];
  bool ok = false;
  GLAY_Result r;
  if (!len || (glay__inline_collapsible(&c->inl, style, s, len) && ((bf->mixed && !bf->anon) || !bf->any_inline))) {
    return GLAY_OK;
  }
  if ((uint64_t)len > c->limits.max_text_bytes) {
    return fail(error, GLAY_ERR_LIMIT, "A text node has more text than the limit allows", "max_text_bytes");
  }
  if ((r = ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if (f->kind == FRAME_CONTENTS) {
    if (!f->text_ok) {
      if ((r = loose_text_check(c, f->node, GLAY_PSEUDO_NONE, f->style, &ok, error)) != GLAY_OK) {
        return r;
      }
      f->text_ok = ok ? 1 : 2;
    }
    if (f->text_ok != 1) {
      return GLAY_OK;
    }
  }
  if (style != f->style) {
    /* Moved here from another element: beside this box, as text of a style no box here has checked. */
    if ((r = loose_text_check(c, n, GLAY_PSEUDO_NONE, style, &ok, error)) != GLAY_OK || !ok) {
      return r;
    }
  }
  if (c->fl_style && !glay__inline_collapsible(&c->inl, style, s, len)) {
    return first_letter(c, fi, n, style, s, len, version, error);
  }
  if (c->fl_more) {
    size_t taken = 0;
    if ((r = letter_more(c, fi, style, s, len, &taken, error)) != GLAY_OK || taken == len) {
      return r;
    }
    s += taken;
    len -= taken;
  }
  return text_append(c, fi, n, style, s, len, version, error);
}

/* An HTML `br` element of frame `fi`'s content whose style is `style` (element()): a forced line break, a box of the forced
   break mode whose text is one segment break in the style text directly in the frame is set in, which ends its line
   whatever the white space (inline.c). Its counter properties apply, as an element's that generates a box; it has no
   ::before or ::after, as in both pinned browsers. Before any letter it ends a first line that has none, so a pending
   ::first-letter has none (CSS Pseudo 4, 2.4). */
static GLAY_Result forced_break(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  GLAY_Box * parent = NULL, * box = NULL;
  bool ok = false;
  GLAY_Containment k;
  GLAY_Result r;
  glay__containment_read(&c->props, style, &k);
  if (k.contain_style && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_element(c->counters, &c->props, style, false, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_close(c->counters);
  if ((r = ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if (f->kind == FRAME_CONTENTS) {
    if (!f->text_ok) {
      if ((r = loose_text_check(c, f->node, GLAY_PSEUDO_NONE, f->style, &ok, error)) != GLAY_OK) {
        return r;
      }
      f->text_ok = ok ? 1 : 2;
    }
    if (f->text_ok != 1) {
      return GLAY_OK;
    }
  }
  if (c->fl_style) {
    fl_cancel(c);
  }
  if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK ||
      (r = append_sharing(c, parent, n, GLAY_PSEUDO_NONE, &c->inl.break_mode, c->frames[fi].style, glay_box_style_version(parent),
           0, &box, error)) != GLAY_OK) {
    return r;
  }
  return glay__box_set_text(box, "\n", 1, error);
}

/* An HTML `wbr` element of frame `fi`'s content whose style is `style` (element()): a line break opportunity, set as the
   U+200B ZERO WIDTH SPACE that CSS Text 4 makes one (and that `word-space-transform` expands), in a text run in the
   element's own style, which inline layout sets as a `display: contents` element's text: in the box it is in, with that
   box's layout bounds, its own white space honored (the rendering's `nobr wbr { white-space: normal }`). */
static GLAY_Result break_opportunity(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    uint64_t version, GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  GLAY_Box * parent = NULL, * box = NULL;
  bool ok = false;
  GLAY_Containment k;
  GLAY_Result r;
  glay__containment_read(&c->props, style, &k);
  if (k.contain_style && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_element(c->counters, &c->props, style, false, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_close(c->counters);
  if ((r = ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if ((r = loose_text_check(c, n, GLAY_PSEUDO_NONE, style, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK ||
      (r = append_sharing(c, parent, n, GLAY_PSEUDO_NONE, &c->inl.text_mode, style, version, 0, &box, error)) != GLAY_OK) {
    return r;
  }
  return glay__box_set_text(box, "\xE2\x80\x8B", 3, error);
}

static GLAY_Result gen_refuse(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  return refuse((GLAY_Context *)user, node, pseudo, feature, step, error);
}

/* The ::marker of a list item (CSS Lists 3, 3): the element of frame `fi` (`item` NULL), or that element's ::before or
   ::after box `item` (`pseudo` ::GLAY_PSEUDO_BEFORE_MARKER or ::GLAY_PSEUDO_AFTER_MARKER), whose style is `originating`.
   It is the list item's first child, before its ::before. Only text-combine-upright, unicode-bidi, direction, content
   and the animation and transition properties apply to a marker box (3.1.1), so neither its display nor its counter
   properties are read.
   - `list-style-position: inside` (and `outside` on an inline list item, which is the same, 3.5): an inline box at
     the start of the list item's inline content, checked as one is.
   - `outside`: a block container whose inline formatting context is its text, laid out and placed by its list item
     (block.c). It joins the list item's first line box when that is the list item's own (inline.c's hosted_marker()),
     making it when the list item has no other content, so the list item's inline formatting context is asked for. */
/* The box the text of the pseudo-element being generated goes in: its own; in a flex or grid container the anonymous item
   open now, opened when none is ("each child text sequence is wrapped in an anonymous block container flex item", CSS
   Flexbox 1, 4; CSS Grid 2, 6). Text that is white space alone makes one too, as in both pinned browsers: the
   text sequences that are "not rendered" are those of text nodes. */
static GLAY_Result gen_target(GLAY_Context * c, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (c->gen_frame != SIZE_MAX) {
    return inline_target(c, c->gen_frame, out, error);
  }
  if (c->gen_flex && !c->gen_anon) {
    r = append_sharing(c, c->gen_box, NULL, GLAY_PSEUDO_NONE, &c->anon_mode, c->gen_style, c->gen_version, 0, &c->gen_anon, error);
  }
  *out = c->gen_flex ? c->gen_anon : c->gen_box;
  return r;
}

/* An image among the content of a flex or grid container's pseudo-element: "an inline anonymous replaced element" (CSS
   Generated Content 3, 2), an in-flow child of the container, so an item of its own, which ends the text sequence before
   it. It is anonymous, so its box has a style of its own, which holds none of the pseudo-element's box properties. */
static GLAY_Result gen_image_item(GLAY_Context * c, GLAY_BoxReplaced * rep, bool * made, GLAY_Error * error) {
  Made m;
  GLAY_Box * b = NULL, * parent = c->gen_box;
  GLAY_Result r;
  memset(&m, 0, sizeof m);
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ANONYMOUS_STYLE)) {
    return refuse(c, c->gen_node, c->gen_pseudo,
        "generated content: an image in a flex or grid container, with no anonymous_style callback in the styled tree", "-", error);
  }
  if ((r = c->tree->anonymous_style(c->tree->user, c->gen_style, &m.style, error)) != GLAY_OK) {
    return r;
  }
  if (!m.style) {
    return fail(error, GLAY_ERR_INTERNAL, "The styled tree gave an anonymous box no style", "anonymous_style");
  }
  m.mode = &c->block_modes[GLAY_FILL_NONE][1];
  m.version = c->gen_version;
  c->gen_anon = NULL;
  if (c->gen_frame != SIZE_MAX) {
    parent = block_target(c, c->gen_frame);
  }
  if ((r = append(c, parent, c->gen_node, c->gen_pseudo, &m, &b, error)) != GLAY_OK) {
    return r;
  }
  rep->content_style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(c->gen_style));
  if ((r = glay__box_set_replaced(b, rep, error)) != GLAY_OK) {
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(rep->content_style));
    return r;
  }
  *made = true;
  return GLAY_OK;
}

/* An image of the content of the pseudo-element being generated (`c->gen_*`), or its marker image: an anonymous inline
   replaced element in its box (CSS Generated Content 3, 2; CSS Lists 3, 3.2), sized by its natural size, else the default
   object size, 300px by 150px, or 1em square for a marker image (CSS Lists 3, 3.3). An invalid image makes none. */
static GLAY_Result gen_image(void * user, const GMARK_CSS_Value * image, bool marker, bool * made, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Replaced m;
  GLAY_BoxReplaced rep;
  GLAY_Box * b = NULL, * parent = NULL;
  bool valid = true;
  GLAY_Result r;
  *made = false;
  c->gen_images++; /* an invalid image is counted: the ordinal is its place among the content's images */
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  if ((r = c->tree->image(c->tree->user, c->gen_node, c->gen_pseudo, image, &valid, &m, error)) != GLAY_OK) {
    return r;
  }
  if (!valid) {
    return GLAY_OK;
  }
  if ((r = take_replaced(c, c->gen_style, &m, true, &rep, error)) != GLAY_OK) {
    return r;
  }
  rep.content_image = c->gen_images;
  if (marker) {
    rep.default_width = rep.default_height = font_size_of(c, c->gen_style);
    rep.object_sized = true;
  }
  if (c->gen_split) {
    return gen_image_item(c, &rep, made, error);
  }
  if ((r = gen_target(c, &parent, error)) != GLAY_OK ||
      (r = append_sharing(c, parent, c->gen_node, c->gen_pseudo, &c->inl.atomic_mode, c->gen_style, c->gen_version, 0, &b,
           error)) != GLAY_OK ||
      (r = glay__box_set_replaced(b, &rep, error)) != GLAY_OK) {
    return r;
  }
  *made = true;
  return GLAY_OK;
}

/* The image symbols of a counter representation (glay__counters_finish()): "Images are rendered as inline replaced
   elements. The default object size of an image counter symbol is a 1em by 1em square" (CSS Counter Styles 3, symbols).
   Text run `run` keeps the text before the first image; after it come each image, an anonymous inline replaced element
   of the run's pseudo-element, and the text up to the next, a text run of its own. An image symbol's text is its
   `<image>` serialized, which is read back as the value of `list-style-image`, whose grammar is `<image>` or `none`; an
   invalid image makes none (CSS Images 3, 2.2). */
static GLAY_Result counter_images(void * user, GLAY_Box * run, const GMARK_CSS_Counter_Text * text, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Box * parent = glay_box_parent(run), * after = run;
  GLAY_Node node = glay_box_node(run);
  GLAY_Pseudo pseudo = glay_box_pseudo(run);
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(run);
  uint64_t version = glay_box_style_version(run);
  GLAY_Result r = glay__box_set_text(run, text->data ? text->data : "", text->images[0].offset, error);
  for (size_t i = 0; i < text->image_count && r == GLAY_OK; i++) {
    const GMARK_CSS_String * symbol = &text->images[i].symbol->text;
    size_t at = text->images[i].offset, end = i + 1 < text->image_count ? text->images[i + 1].offset : text->length;
    GMARK_CSS_Property_Value parsed;
    GMARK_CSS_Status st;
    GLAY_Replaced m;
    GLAY_BoxReplaced rep;
    GLAY_Box * b = NULL;
    bool valid = true;
    memset(&parsed, 0, sizeof parsed);
    st = gmark_css_parse_property_text(c->registry, "list-style-image", strlen("list-style-image"), symbol->data,
        symbol->length, NULL, &parsed);
    if (st == GMARK_CSS_E_OOM) {
      gmark_css_property_value_free(&parsed);
      return fail(error, GLAY_ERR_OOM, "Out of memory reading an image symbol", NULL);
    }
    if (st != GMARK_CSS_OK || parsed.outcome != GMARK_CSS_PROP_RESULT_VALID || !parsed.set) {
      gmark_css_property_value_free(&parsed);
      return fail(error, GLAY_ERR_INTERNAL, "markup serialized an image symbol it does not read back as an image", "content");
    }
    memset(&m, 0, sizeof m);
    m.size = sizeof m;
    r = c->tree->image(c->tree->user, node, pseudo, glay__value_single(gmark_css_value_set_root(parsed.set)), &valid, &m,
        error);
    gmark_css_property_value_free(&parsed);
    if (r == GLAY_OK && valid && (r = take_replaced(c, style, &m, true, &rep, error)) == GLAY_OK) {
      rep.default_width = rep.default_height = font_size_of(c, style);
      rep.object_sized = true;
      if ((r = append_sharing(c, parent, node, pseudo, &c->inl.atomic_mode, style, version, 0, &b, error)) == GLAY_OK &&
          (r = glay__box_set_replaced(b, &rep, error)) == GLAY_OK) {
        glay__box_move_after(b, after);
        after = b;
      }
    }
    if (r == GLAY_OK && end > at) {
      if ((r = append_sharing(c, parent, node, pseudo, &c->inl.text_mode, style, version, 0, &b, error)) == GLAY_OK &&
          (r = glay__box_set_text(b, text->data + at, end - at, error)) == GLAY_OK) {
        glay__box_move_after(b, after);
        after = b;
      }
    }
  }
  return r;
}

/* A text run of the pseudo-element being generated: its content's text between images. */
static GLAY_Result gen_segment(void * user, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Box * parent = NULL;
  GLAY_Result r = gen_target(c, &parent, error);
  return r != GLAY_OK ? r
                      : append_sharing(c, parent, c->gen_node, c->gen_pseudo, &c->inl.text_mode, c->gen_style, c->gen_version, 0, out,
                            error);
}

/* A leader() of the content of the pseudo-element being generated: a text run of its string, marked as a leader, with
   its line breaks left out ("Line break characters in the leader string must be ignored", CSS Generated Content 3). */
static GLAY_Result gen_leader(void * user, const char * text, size_t length, bool * made, GLAY_Error * error) {
  GLAY_Context * c = (GLAY_Context *)user;
  GLAY_Box * b = NULL, * parent = NULL;
  char * kept = (char *)c->a->malloc_fn(c->a->ctx, length ? length : 1);
  size_t n = 0;
  GLAY_Result r = GLAY_OK;
  *made = false;
  if (!kept) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping a leader's string", NULL);
  }
  for (size_t i = 0; i < length; i++) {
    if (text[i] != '\n' && text[i] != '\r' && text[i] != '\f') {
      kept[n++] = text[i];
    }
  }
  if (n && (r = gen_target(c, &parent, error)) == GLAY_OK &&
      (r = append_sharing(c, parent, c->gen_node, c->gen_pseudo, &c->inl.text_mode, c->gen_style, c->gen_version, 0, &b,
                error)) == GLAY_OK &&
      (r = glay__box_set_text(b, kept, n, error)) == GLAY_OK) {
    glay__box_set_leader(b);
    *made = true;
  }
  c->a->free_fn(c->a->ctx, kept);
  return r;
}

/* Make `g` the content of pseudo-element box `box`: where its images and text runs go. */
static void gen_begin(GLAY_Context * c, GLAY_GenContent * g, GLAY_Box * box, uint64_t version) {
  c->gen_box = box;
  c->gen_images = 0;
  c->gen_flex = c->gen_split = false;
  c->gen_anon = NULL;
  c->gen_frame = SIZE_MAX;
  c->gen_node = g->node;
  c->gen_pseudo = g->pseudo;
  c->gen_style = g->style;
  c->gen_version = version;
  g->image = glay_styled_tree_has(c->tree, GLAY_STYLED_CB_IMAGE) ? gen_image : NULL;
  g->segment = gen_segment;
  g->leader = gen_leader;
}

/* A ::before's or ::after's content while a ::first-letter waits: "if an element has in-flow ::before or ::after
   content, the first-letter text is selected from the content of the element including that generated content" (CSS
   Pseudo 4, 3.2). Its text went to text runs in `parent` after `prev` (glay__counters_pseudo() with `runs`, from target
   `from`), with its images between them; the text is set now (glay__counters_settle()), quotes and counters as they
   would be at the end of the walk, and each run is looked in as a text node is, in `*at`. An image before any letter is
   in-flow content before it: there is none (3.2). A text that reads a reversed counter whose starting value is not
   known yet is set at the end of the walk, and the box generation is done again with those values
   (glay__counters_again()), when it is set now. */
static GLAY_Result first_letter_generated(GLAY_Context * c, GLAY_Box * parent, GLAY_Box * prev, size_t from, const Place * at,
    GLAY_Error * error) {
  bool known = false;
  GLAY_Result r;
  if (!c->fl_style) {
    return GLAY_OK;
  }
  if ((r = glay__counters_settle(c->counters, from, counter_images, c, &known, error)) != GLAY_OK) {
    return r;
  }
  if (!known) {
    return GLAY_OK; /* this generation is not the one laid out */
  }
  for (GLAY_Box * k = prev ? glay_box_next_sibling(prev) : glay_box_first_child(parent); k && c->fl_style;) {
    GLAY_Box * next = glay_box_next_sibling(k);
    if (glay_box_mode(k) != &c->inl.text_mode || glay__box_leader(k)) {
      fl_cancel(c); /* an image or a leader before any letter is in-flow content before it */
    }
    else if ((r = first_letter_run(c, k, at, error)) != GLAY_OK) {
      return r;
    }
    k = next;
  }
  return GLAY_OK;
}

static GLAY_Result marker(GLAY_Context * c, size_t fi, GLAY_Box * item, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * originating,
    GLAY_Error * error) {
  const Frame * f = &c->frames[fi];
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  const GMARK_CSS_Value * position;
  GLAY_Box * b = NULL, * parent = NULL;
  GLAY_GenContent g;
  bool nonempty = false, item_inline, ok = false;
  Made made;
  GLAY_Result r = c->tree->style(c->tree->user, f->node, pseudo, &style, &version, error);
  if (r == GLAY_OK && !style && pseudo != GLAY_PSEUDO_MARKER) {
    /* A list item ::before, ::after or ::details-content always originates a marker (CSS Lists 3, 3.1): a tree that
       says it has none is wrong about its own pseudo-elements, as one that gives an element no style is. */
    return fail(error, GLAY_ERR_INVALID, "The tree gave a list item ::before, ::after or ::details-content no ::marker style",
        "style");
  }
  if (r != GLAY_OK || !style) {
    return r;
  }
  if (!glay__marker_generates(&c->props, style, originating)) {
    gmark_css_computed_free(style);
    return GLAY_OK;
  }
  position = gmark_css_computed_root(originating, c->props.list_style_position);
  if (!position) {
    gmark_css_computed_free(style);
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed list-style-position", "list-style-position");
  }
  if ((uint64_t)fi + 3 > c->limits.max_depth) {
    gmark_css_computed_free(style);
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  item_inline = item ? glay__inline_level(&c->inl, item) && !glay__inline_atomic(&c->inl, item) : f->kind == FRAME_INLINE;
  memset(&made, 0, sizeof made);
  made.makes_box = true;
  made.style = style;
  made.version = version;
  if (!item_inline && !glay__is_keyword(position, "inside")) {
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    if (!item && !f->mixed) {
      /* The list item's own inline formatting context holds the marker's line box contribution. */
      if ((r = ensure_ifc(c, fi, &ok, error)) != GLAY_OK || !ok) {
        gmark_css_computed_free(style);
        return r;
      }
    }
    /* Its own inline formatting context: its text. */
    if ((r = container_check(c, f->node, pseudo, style, &own, &ok, error)) != GLAY_OK || !ok) {
      gmark_css_computed_free(style);
      return r;
    }
    made.mode = &c->marker_mode;
    parent = item ? item : f->box;
  }
  else {
    InlineRefusal ir;
    ir.c = c;
    ir.node = f->node;
    ir.pseudo = pseudo;
    /* An inline ::before or ::after is in its element's block container's inline formatting context, already asked for;
       a block-level or atomic one's is its own. */
    if (!item && ((r = ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok)) {
      gmark_css_computed_free(style);
      return r;
    }
    if ((r = glay__inline_check_style(&c->inl, style, inline_refuse, &ir, &ok, error)) != GLAY_OK || !ok ||
        (r = ledger(c, f->node, pseudo, style, LEDGER_INLINE, error)) != GLAY_OK) {
      gmark_css_computed_free(style);
      return r;
    }
    if (item) {
      parent = item;
    }
    else if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK) {
      gmark_css_computed_free(style);
      return r;
    }
    made.mode = &c->inl.inline_mode;
  }
  if ((r = append(c, parent, f->node, pseudo, &made, &b, error)) != GLAY_OK) {
    return r;
  }
  memset(&g, 0, sizeof g);
  g.node = f->node;
  g.pseudo = pseudo;
  g.originating = originating;
  g.refuse = gen_refuse;
  g.user = c;
  g.style = style;
  g.box = b;
  g.applies = false;
  gen_begin(c, &g, b, version);
  return glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
}

/* Whether a pseudo-element's style can set its text, asked before its content is known (refusals not kept). */
static GLAY_Result quietly_settable(GLAY_Context * c, size_t fi, const GMARK_CSS_Computed_Style * style, bool container, bool * ok,
    GLAY_Error * error) {
  bool was = c->quiet;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  InlineRefusal ir;
  GLAY_Result r;
  ir.c = c;
  ir.node = c->frames[fi].node;
  ir.pseudo = GLAY_PSEUDO_NONE;
  c->quiet = true;
  r = container ? glay__inline_check_container(&c->inl, style, &flow, inline_refuse, &ir, ok, error)
                : glay__inline_check_style(&c->inl, style, inline_refuse, &ir, ok, error);
  c->quiet = was;
  return r;
}

/* The ::marker, ::before or ::after of the element of frame `count - 1`: a box at the start or end of the box that frame's
   children go into (CSS Display 3, box generation). A pseudo-element's content is inline, so nothing is walked inside its
   box; its text is resolved here, with its counters (counters.c), and set when the walk ends. A block-level one with
   text is a block container whose inline formatting context is that text; an inline one is an inline box holding it;
   a `display: contents` one's text is a text run of its style where its box would be. */
static GLAY_Result runin_keep(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * text_style, GLAY_Pseudo before,
    GLAY_Error * error);
static GLAY_Result following_block(GLAY_Context * c, size_t fi, GLAY_Node s, GLAY_Pseudo sp, GLAY_Node * out, GLAY_Pseudo * outp,
    GLAY_Error * error);
static GLAY_Result runin_into_generated(GLAY_Context * c, size_t count, GLAY_Box * b, GLAY_Error * error);

/* The same for the element `origin` of style `origin_style`, whose pseudo-element goes where frame `count - 1`'s children
   go: its own frame, or (`moved`) the block box its run-in ::before has moved into. */
static GLAY_Result generated_for(GLAY_Context * c, size_t count, GLAY_Node origin, const GMARK_CSS_Computed_Style * origin_style,
    GLAY_Pseudo pseudo, bool moved, GLAY_Error * error);

static GLAY_Result generated(GLAY_Context * c, size_t count, GLAY_Pseudo pseudo, GLAY_Error * error) {
  return generated_for(c, count, c->frames[count - 1].node, c->frames[count - 1].style, pseudo, false, error);
}

static GLAY_Result generated_for(GLAY_Context * c, size_t count, GLAY_Node origin, const GMARK_CSS_Computed_Style * origin_style,
    GLAY_Pseudo pseudo, bool moved, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  if (f->skips && pseudo != GLAY_PSEUDO_BACKDROP) {
    return GLAY_OK; /* skipped contents (enter()) */
  }
  size_t fi = count - 1;
  GLAY_GenContent g;
  GLAY_Box * b = NULL, * ran_in = NULL; /* the last box of the run-in sequence generated in `b` */
  GMARK_CSS_Flow pf;
  bool nonempty = false, ok = false, letter = false;
  size_t from = 0;
  Made made;
  Place place = place_of(c, fi);
  Place in = place;
  GLAY_Result r;
  c->made_box = NULL;
  memset(&g, 0, sizeof g);
  g.node = origin;
  g.pseudo = pseudo;
  g.originating = origin_style;
  g.refuse = gen_refuse;
  g.user = c;
  pf = box_flow(c, c->frames[f->block].box);
  if ((r = element(c, origin, pseudo, &pf, false, GLAY_FILL_NONE, &place, &made, error)) != GLAY_OK) {
    return r;
  }
  if (made.contents) {
    /* `display: contents` on the pseudo-element: no box, so its counter properties take no effect (CSS Lists 3, 4.4.3),
       and its content stands in its place: a text run of its style. */
    GLAY_Box * parent = NULL;
    /* Among the children of a flex or grid container its text and images make items as it is found (gen_target()). */
    const bool items = c->frames[f->block].flex && !f->inline_in;
    g.style = made.style;
    if ((r = quietly_settable(c, fi, made.style, false, &ok, error)) == GLAY_OK && ok &&
        (r = ensure_ifc(c, f->block, &ok, error)) == GLAY_OK && ok && items) {
      g.box = c->frames[f->block].box;
    }
    else if (r == GLAY_OK && ok && (r = inline_target(c, fi, &parent, error)) == GLAY_OK) {
      r = append_sharing(c, parent, origin, pseudo, &c->inl.text_mode, made.style, made.version, 0, &g.box, error);
    }
    if (r == GLAY_OK) {
      /* Its images, and its text between them, go where its text does: beside that text run, in its place. */
      from = glay__counters_target_count(c->counters);
      gen_begin(c, &g, parent, made.version);
      g.runs = items || c->fl_style != NULL;
      g.items = items;
      c->gen_frame = items ? fi : SIZE_MAX;
      c->gen_split = items && !place.legacy;
      r = glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
    }
    if (r == GLAY_OK && nonempty) {
      /* Its refusals, now that it is known to have text. */
      r = loose_text_check(c, origin, pseudo, made.style, &ok, error);
    }
    if (r == GLAY_OK && nonempty && g.box && !items) {
      r = first_letter_generated(c, parent, g.box, from, &place, error);
    }
    gmark_css_computed_free(made.style);
    return r;
  }
  if (!made.makes_box) {
    return GLAY_OK;
  }
  if (made.run_in && (pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_BEFORE) && !moved &&
      f->kind == FRAME_BLOCK) {
    /* A run-in goes into the block box after it when there is one (CSS Display 3, 5): for a ::before, the element's
       first box-generating child, past white space that collapses, elements that make no box and run-ins. It waits
       with the run-in sequence for that box, where runin_emit() generates it; with none it is an inline box here. Its
       counters are then those it reads there, as a run-in element's are. */
    GLAY_Node target = NULL, first = NULL;
    GLAY_Pseudo tp = GLAY_PSEUDO_NONE, fp = GLAY_PSEUDO_NONE;
    Kids k = frame_kids(f);
    gmark_css_computed_free(made.style);
    kids_first(c, &k, &first, &fp);
    if ((r = following_block(c, fi, first, fp, &target, &tp, error)) != GLAY_OK) {
      return r;
    }
    if (target) {
      if (c->runin_count && (c->runin_target != target || c->runin_target_pseudo != tp)) {
        return fail(error, GLAY_ERR_INTERNAL, "A run-in sequence waits for a block box another one does not", "run-in");
      }
      if (!c->runin_count) {
        c->runin_frame = fi;
      }
      c->runin_target = target;
      c->runin_target_pseudo = tp;
      return runin_keep(c, origin, NULL, pseudo, error);
    }
    if ((r = element(c, origin, pseudo, &pf, false, GLAY_FILL_NONE, &place, &made, error)) != GLAY_OK) {
      return r;
    }
  }
  if (made.replaced) {
    /* Replaced by its one image (CSS Generated Content 3, 2, `<content-replacement>`): a replaced element of its own
       style, whose counter properties apply and whose content makes no text. */
    GLAY_Box * parent = NULL;
    if ((uint64_t)count + 2 > c->limits.max_depth) {
      gmark_css_computed_free(made.style);
      return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
    }
    if (made.inline_level) {
      if (c->fl_style) {
        fl_cancel(c);
      }
      if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    else if (made.oof) {
      if (made.top) {
        parent = glay_box_tree_root(c->boxes);
      }
      else if ((r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    else {
      parent = block_target(c, fi);
    }
    if ((r = append(c, parent, origin, pseudo, &made, &b, error)) != GLAY_OK ||
        (r = glay__box_set_replaced(b, &made.rep, error)) != GLAY_OK) {
      return r;
    }
    c->made_box = b;
    g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    g.applies = true;
    g.replaced = true;
    return glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
  }
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    gmark_css_computed_free(made.style);
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (made.inline_level) {
    GLAY_Box * parent = NULL;
    if (made.atomic && c->fl_style) {
      fl_cancel(c); /* content before any letter, which its own content's first letter is not (enter()) */
    }
    if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
    r = append(c, parent, origin, pseudo, &made, &b, error);
    ok = true;
    if (r == GLAY_OK && made.atomic) {
      /* An atomic inline whose inline content is its text, as a block-level one's is. */
      r = quietly_settable(c, fi, made.style, true, &ok, error);
    }
  }
  else {
    GLAY_Box * parent = NULL;
    if (made.top) {
      parent = glay_box_tree_root(c->boxes);
    }
    else if (made.oof) {
      if ((r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    else {
      if (made.flex && c->fl_style && c->fl_frame == f->block) {
        fl_cancel(c); /* a flex container has no first formatted line, and its ancestor's is not after it (walk_loop()) */
      }
      parent = block_target(c, fi);
    }
    r = append(c, parent, origin, pseudo, &made, &b, error);
    /* A block container whose inline content is its text: asked quietly now, and aloud once it is known to be text. */
    if (r == GLAY_OK) {
      r = quietly_settable(c, fi, made.style, true, &ok, error);
    }
    if (r == GLAY_OK && c->runin_count && c->runin_target == origin && c->runin_target_pseudo == pseudo) {
      /* The run-in sequence before it (following_block(), runin_emit()) goes in first, "preceding any other boxes
         generated by the contents of the block" (CSS Display 3, 5). */
      r = runin_into_generated(c, count, b, error);
      f = &c->frames[fi]; /* the walk's frames may have moved */
      for (GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
        ran_in = k; /* the content's first letter, if the run-ins hold none, is after them */
      }
    }
  }
  if (r != GLAY_OK) {
    return r;
  }
  c->made_box = b;
  if (scroll_pseudo(pseudo) && !seen_add(c->a, &c->typo, origin, 4)) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping a scroll marker's element", NULL);
  }
  if (glay__pseudo_scroll_group(pseudo) && c->group_following) {
    return GLAY_OK; /* its counter properties take effect where it is, after its originating element (scroll_group_left()) */
  }
  g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  g.applies = true;
  g.list_item = made.list_item;
  /* A box that skips its contents (CSS Containment 2, 4) has its counter properties, which are its own, and no text or
     ::marker: its contents are its generated content and its marker. */
  g.box = ok && !made.skips && !glay__pseudo_scroll_group(pseudo) ? b : NULL; /* a marker group holds its markers */
  gen_begin(c, &g, b, made.version);
  if (made.flex) {
    c->gen_flex = g.runs = g.items = true;
    c->gen_split = !glay__legacy_box(&c->props, g.style);
  }
  /* A pending ::first-letter looks in its text: an inline box's, in the box (CSS Pseudo 4, 3.2), or a block box's that
     begins the first formatted line, as a block child's does (element()), its text then being the block's first line. */
  letter = c->fl_style && !made.atomic && !made.oof && (made.inline_level || c->fl_frame == f->block);
  if (letter) {
    if (made.inline_level) {
      /* In the box: it is the inline box the letter's would be in. */
      place_enter(c, &in, g.style);
      in.parent = g.style;
    }
    else {
      /* The block container its text is the inline content of, checked by the caller (container_check()). */
      memset(&in, 0, sizeof in);
      in.container = g.style;
      in.block = SIZE_MAX;
      in.ruby = glay__ruby_role_of(&c->props, g.style) == GLAY_RUBY_PRINCIPAL;
    }
    from = glay__counters_target_count(c->counters);
    g.runs = true;
  }
  if ((r = glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error)) != GLAY_OK) {
    return r;
  }
  if (letter) {
    if (g.box && (r = first_letter_generated(c, b, ran_in, from, &in, error)) != GLAY_OK) {
      return r;
    }
    if (!made.inline_level && c->fl_style) {
      /* Its first formatted line had no letter, or it has none: then neither has the block it is in (enter()). */
      fl_cancel(c);
    }
  }
  if (made.list_item && ok && !made.skips &&
      (pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_BEFORE ||
          pseudo == GLAY_PSEUDO_DETAILS_CONTENT_AFTER)) {
    /* A list item ::before or ::after has a ::before::marker or ::after::marker (CSS Lists 3, 3.1), after its own
       counters, which increment list-item. An outside one makes the line box of a list item with no text. */
    if ((r = marker(c, fi, b, generated_marker(pseudo), g.style, error)) != GLAY_OK) {
      return r;
    }
    nonempty = nonempty || glay_box_first_child(b) != NULL;
  }
  if ((!made.inline_level || made.atomic) && nonempty) {
    GMARK_CSS_Flow own = gmark_css_computed_flow(g.style);
    if (!ok) {
      /* Its text cannot be set: say why, aloud. */
      return container_check(c, origin, pseudo, g.style, &own, &ok, error);
    }
    return container_check(c, origin, pseudo, g.style, &own, &ok, error);
  }
  return GLAY_OK;
}

static GLAY_Result runin_emit(GLAY_Context * c, size_t count, GLAY_Error * error);

/* ---- scroll markers and scroll buttons (CSS Overflow 5) ---- */

static const GLAY_Pseudo SCROLL_BOXES[5] = {GLAY_PSEUDO_SCROLL_MARKER_GROUP, GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START,
    GLAY_PSEUDO_SCROLL_BUTTON_INLINE_START, GLAY_PSEUDO_SCROLL_BUTTON_INLINE_END, GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END};

/* `scroll-marker-group` of a scroll container's style: 0 none, 1 before, 2 after. */
static int group_wanted(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.scroll_marker_group);
  if (!v || glay__is_keyword(v, "none")) {
    return 0;
  }
  return display_has(v, "before") ? 1 : 2;
}

/* Whether the box an element (`owner`: itself, or its ::details-content) makes is a scroll container, which has a
   ::scroll-marker-group and ::scroll-button()s. An inline box and a replaced element are none. */
static bool scroll_container_made(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo owner, const Made * made) {
  return (owner == GLAY_PSEUDO_NONE || owner == GLAY_PSEUDO_DETAILS_CONTENT) && made->makes_box && !made->replaced &&
      !(made->inline_level && !made->atomic) && scrolls_here(c, n, made->style);
}

/* Whether a box the scroll container `at` (of style `style`) puts beside its own, or inside it for the root, is a block
   box, which the box they go into then holds among its inline content. Asked quietly, of the predicate the walk uses. */
static GLAY_Result scroll_boxes_block(GLAY_Context * c, GLAY_Node at, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, const Place * place, bool * mixed,
    GLAY_Error * error) {
  for (int i = group_wanted(c, style) ? 0 : 1; i < 5 && !*mixed; i++) {
    Made m;
    GLAY_Result r = element(c, at, pseudo_of(owner, SCROLL_BOXES[i]), flow, false, GLAY_FILL_NONE, place, &m, error);
    if (r != GLAY_OK) {
      return r;
    }
    *mixed = m.makes_box && !m.inline_level && !m.oof;
    gmark_css_computed_free(m.style);
  }
  return GLAY_OK;
}

/* The boxes of the scroll container `origin` that precede its content: its ::scroll-marker-group, made now so that the
   markers of what it scrolls have somewhere to go whichever side of it the group is on, and its four
   ::scroll-button()s. They go where the children of frame `count - 1` go: the container's parent, or the container
   itself for the root. A group that precedes is first, as CSS Overflow 5 orders them; one that follows is `*group` for
   the caller to make after the container (group_following set). */
static GLAY_Result scroll_group(GLAY_Context * c, size_t count, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, bool following, Frame * into, GLAY_Error * error) {
  GLAY_Result r;
  c->group_following = following;
  r = generated_for(c, count, origin, style, pseudo_of(owner, GLAY_PSEUDO_SCROLL_MARKER_GROUP), false, error);
  c->group_following = false;
  if (r == GLAY_OK) {
    into->group = c->made_box;
    into->group_pseudo = pseudo_of(owner, GLAY_PSEUDO_SCROLL_MARKER_GROUP);
    into->group_after = following && c->made_box != NULL;
  }
  return r;
}

static GLAY_Result scroll_buttons(GLAY_Context * c, size_t count, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (int i = 1; i < 5 && r == GLAY_OK; i++) {
    r = generated_for(c, count, origin, style, pseudo_of(owner, SCROLL_BOXES[i]), false, error);
  }
  return r;
}

/* The counter properties of a marker group that follows its originating element, which take effect after it. */
static GLAY_Result scroll_group_left(GLAY_Context * c, const Frame * f, GLAY_Error * error) {
  GLAY_GenContent g;
  bool nonempty = false;
  memset(&g, 0, sizeof g);
  g.node = f->node;
  g.pseudo = f->group_pseudo;
  g.originating = f->style;
  g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(f->group);
  g.applies = true;
  g.refuse = gen_refuse;
  g.user = c;
  return glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
}

/* How a position chooses the containing blocks it is scrolled with: 0 in flow, 1 absolute, 2 fixed. */
static int marker_class(GLAY_Position at) {
  return at == GLAY_POSITION_ABSOLUTE ? 1 : at == GLAY_POSITION_FIXED ? 2 : 0;
}

/* One step of marker_scroller(), at frame `i` for a box of class `*cls`: true with the answer in `*found` (SIZE_MAX for
   none), or false with the class to go on with. */
static bool marker_step(const GLAY_Context * c, size_t i, int * cls, size_t * found) {
  const Frame * f = &c->frames[i];
  bool absolute = false, fixed = false;
  if (!f->box) {
    return false; /* `display: contents` */
  }
  if (*cls) {
    if (i) {
      glay__oof_contains(&c->props, f->box, f->kind == FRAME_INLINE, &absolute, &fixed);
      if (!(*cls == 1 ? absolute : fixed)) {
        return false;
      }
    }
    else if (*cls == 2) {
      *found = SIZE_MAX; /* fixed to the viewport, which does not scroll it */
      return true;
    }
  }
  if (f->scroller) {
    *found = i;
    return true;
  }
  *cls = marker_class(glay__position(&c->props, f->style));
  return false;
}

/* The frame, below `below`, of the nearest ancestor scroll container of an element positioned `at` (in the top layer:
   `top`), along its chain of containing blocks, which is what scrolls it; SIZE_MAX for none. Each frame the walk passes
   keeps the answer, so that the walks of a deep tree's elements end at their parents. */
static size_t marker_scroller(GLAY_Context * c, size_t below, GLAY_Position at, bool top) {
  int cls = marker_class(at);
  size_t found = SIZE_MAX, i = below, end;
  if (top && cls) {
    /* Its containing block is the initial one or the viewport. */
    return cls == 1 && c->frames[0].box && c->frames[0].scroller ? 0 : SIZE_MAX;
  }
  while (i) {
    const Frame * f = &c->frames[i - 1];
    if (f->marker[cls]) {
      found = f->marker[cls] == 1 ? SIZE_MAX : f->marker[cls] - 2;
      break;
    }
    if (marker_step(c, --i, &cls, &found)) {
      break;
    }
  }
  end = i;
  cls = marker_class(at);
  for (i = below; i > end; i--) {
    size_t ignored;
    c->frames[i - 1].marker[cls] = found == SIZE_MAX ? 1 : found + 2;
    if (marker_step(c, i - 1, &cls, &ignored)) {
      break;
    }
  }
  return found;
}

/* The ::scroll-marker of the element `origin` (of pseudo-element `owner`, style `style`, and position `position`, in
   the top layer with `top`), whose ancestors are the frames below `below`: a box of the marker group of its nearest
   scroll container, if that has one. The groups' boxes are filled in tree order, which is the walk's. `count` is the
   frames in use. */
static GLAY_Result scroll_marker(GLAY_Context * c, size_t count, size_t below, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, GLAY_Position position, bool top, GLAY_Error * error) {
  GLAY_Pseudo pseudo = pseudo_of(owner, GLAY_PSEUDO_SCROLL_MARKER);
  struct FlState * saved = NULL;
  Frame fr;
  size_t at;
  GLAY_Result r;
  if (!below || (owner != GLAY_PSEUDO_NONE && owner != GLAY_PSEUDO_DETAILS_CONTENT)) {
    return GLAY_OK; /* the root has no ancestor, and a default summary no selector */
  }
  at = marker_scroller(c, below, position, top);
  if (at == SIZE_MAX || !c->frames[at].group) {
    return GLAY_OK;
  }
  memset(&fr, 0, sizeof fr);
  fr.node = c->frames[at].node;
  fr.pseudo = c->frames[at].group_pseudo;
  fr.kind = FRAME_BLOCK;
  fr.box = c->frames[at].group;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(fr.box);
  fr.block = count;
  fr.mixed = true; /* a marker may be of any display, known only as it comes */
  fr.flex = glay__box_flex_container(fr.box);
  fr.legacy = fr.flex && glay__legacy_box(&c->props, fr.style);
  fr.anon = c->frames[at].group_anon;
  fr.anon_gen = c->frames[at].group_anon_gen;
  fr.ifc = c->frames[at].group_ifc;
  fr.any_inline = c->frames[at].group_any_inline;
  if ((r = fl_suspend(c, &saved, error)) != GLAY_OK) {
    return r;
  }
  if ((r = push(c, count, &fr, error)) == GLAY_OK) {
    r = generated_for(c, count + 1, origin, style, pseudo, false, error);
    c->frames[at].group_anon = c->frames[count].anon;
    c->frames[at].group_anon_gen = c->frames[count].anon_gen;
    c->frames[at].group_ifc = c->frames[count].ifc;
    c->frames[at].group_any_inline = c->frames[count].any_inline;
  }
  fl_resume(c, saved);
  return r;
}

/* The walk has just pushed frame `count - 1`: its element's counters (when it generates a box), then its ::marker, the
   run-in sequence that goes into it, and its ::before. */
static GLAY_Result enter(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  GLAY_Result r = GLAY_OK;
  if (f->style_contain && f->kind != FRAME_CONTENTS && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_element(c->counters, &c->props, f->kind == FRAME_CONTENTS ? NULL : f->style, f->list_item,
           error)) != GLAY_OK) {
    return r;
  }
  if ((r = scroll_marker(c, count, count - 1, f->node, f->pseudo, f->style,
           f->kind == FRAME_CONTENTS ? GLAY_POSITION_STATIC : glay__position(&c->props, f->style),
           f->pseudo == GLAY_PSEUDO_NONE && top_rendered(c, f->node, f->style), error)) != GLAY_OK) {
    return r;
  }
  f = &c->frames[count - 1];
  if (f->skips) {
    /* `content-visibility: hidden` (CSS Containment 2, 4): no ::marker, ::before, ::after or children. No run-in sequence
       waits for this block: its layout containment makes it establish an independent formatting context, which a
       run-in does not join (following_block()). */
    return GLAY_OK;
  }
  /* The default summary's and the ::details-content's ::marker are pseudo-elements of their own (pseudo_of()). */
  if (f->list_item && pseudo_of(f->pseudo, GLAY_PSEUDO_MARKER) != GLAY_PSEUDO_NONE &&
      (r = marker(c, count - 1, NULL, pseudo_of(f->pseudo, GLAY_PSEUDO_MARKER), f->style, error)) != GLAY_OK) {
    return r;
  }
  f = &c->frames[count - 1];
  if (c->runin_count && f->node == c->runin_target && f->pseudo == c->runin_target_pseudo && f->kind == FRAME_BLOCK &&
      (r = runin_emit(c, count, error)) != GLAY_OK) {
    return r;
  }
  f = &c->frames[count - 1]; /* the run-ins' walk may have moved the frames */
  /* A details' slot has its own ::before and ::after; its default summary has none (no selector reaches it). */
  return pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE) != GLAY_PSEUDO_NONE
             ? generated(c, count, pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE), error)
             : GLAY_OK;
}

/* Whether the ::before or ::after of element `at`'s box of pseudo-element `owner` (its own, or its slot) is a
   block-level box. Asked quietly, of the predicate the walk uses. */
static GLAY_Result pseudos_block(GLAY_Context * c, GLAY_Node at, GLAY_Pseudo owner, const GMARK_CSS_Flow * flow, const Place * place,
    bool * mixed, GLAY_Error * error) {
  for (int i = 0; i < 2 && !*mixed && pseudo_of(owner, GLAY_PSEUDO_BEFORE) != GLAY_PSEUDO_NONE; i++) {
    Made m;
    GLAY_Result r = element(c, at, pseudo_of(owner, i ? GLAY_PSEUDO_AFTER : GLAY_PSEUDO_BEFORE), flow, false, GLAY_FILL_NONE, place,
        &m, error);
    if (r != GLAY_OK) {
      return r;
    }
    *mixed = m.makes_box && !m.inline_level && !m.oof;
    gmark_css_computed_free(m.style);
  }
  return GLAY_OK;
}

/* One box prescan() is in: its kids and the item it is at. */
typedef struct Scan {
  Kids kids;
  GLAY_Node at;
  GLAY_Pseudo at_pseudo;
} Scan;

static GLAY_Result scan_push(GLAY_Context * c, size_t depth, const Kids * k, GLAY_Error * error) {
  if ((uint64_t)depth + 2 > c->limits.max_depth) {
    return fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (depth == c->scan_cap) {
    size_t cap = c->scan_cap ? c->scan_cap * 2 : 32;
    Scan * grown = (Scan *)c->a->realloc_fn(c->a->ctx, c->scan, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory walking the tree", NULL);
    }
    c->scan = grown;
    c->scan_cap = cap;
  }
  c->scan[depth].kids = *k;
  kids_first(c, k, &c->scan[depth].at, &c->scan[depth].at_pseudo);
  return GLAY_OK;
}

/* Whether the box of `kids` (a block container of flow `flow` and style `style`) has a block-level box among its
   inline-level content: an item, an element's ::before or ::after, or one of theirs inside `display: contents` or
   inside an inline box, in the order kids_first() and kids_next() give. Asked quietly, of the predicate the walk uses. */
static GLAY_Result prescan(GLAY_Context * c, const Kids * kids, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool * mixed, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  Place place;
  size_t depth = 0;
  bool was = c->quiet;
  GLAY_Result r = GLAY_OK;
  place.container = style;
  place.parent = NULL;
  place.block = SIZE_MAX;
  place.shifted = NULL;
  place.ruby = false;
  place.annotation = false;
  place.item = false;
  *mixed = false;
  c->quiet = true;
  r = pseudos_block(c, kids->node, kids->pseudo, flow, &place, mixed, error);
  if (r == GLAY_OK && !*mixed && (r = scan_push(c, depth, kids, error)) == GLAY_OK) {
    depth = 1;
  }
  while (r == GLAY_OK && depth && !*mixed) {
    Scan * sc = &c->scan[depth - 1];
    GLAY_Node n = sc->at;
    GLAY_Pseudo np = sc->at_pseudo;
    Made m;
    if (!n) {
      depth--;
      continue;
    }
    kids_next(c, &sc->kids, n, np, &sc->at, &sc->at_pseudo);
    if (t->kind(t->user, n) != GLAY_NODE_ELEMENT) {
      continue;
    }
    if ((r = element(c, n, np, flow, false, GLAY_FILL_NONE, &place, &m, error)) != GLAY_OK) {
      break;
    }
    *mixed = m.makes_box && !m.inline_level && !m.oof;
    if (!*mixed && scroll_container_made(c, n, np, &m)) {
      r = scroll_boxes_block(c, n, np, m.style, flow, &place, mixed, error);
    }
    gmark_css_computed_free(m.style);
    if (r == GLAY_OK && !*mixed && !m.replaced && (m.contents || (m.inline_level && !m.atomic))) {
      /* Into it: an element's pseudo-elements, then its kids. */
      Kids in;
      if ((r = pseudos_block(c, n, np, flow, &place, mixed, error)) != GLAY_OK) {
        break;
      }
      if (np == GLAY_PSEUDO_NONE) {
        in = element_kids(c, n);
      }
      else {
        Kids up = element_kids(c, n);
        in = np == GLAY_PSEUDO_DETAILS_CONTENT ? slot_kids(&up) : up;
        in.pseudo = np;
        in.details = false;
      }
      if (!*mixed && (r = scan_push(c, depth, &in, error)) == GLAY_OK) {
        depth++;
      }
    }
  }
  c->quiet = was;
  return r;
}

/* Whether pseudo-element `pseudo` (a ::before or ::after, or a slot's) of frame `fi`'s element is a block box that
   establishes no independent formatting context, one a run-in sequence before it goes into (CSS Display 3, 5): `*out`
   the element if so, else NULL. A run-in one is inline-level, part of the sequence; a frame whose contents are skipped
   is never one a sequence waits for (enter()). `fi` is an element's frame or a slot's, the frames a run-in sequence is
   among the children of, so `pseudo` is one (pseudo_of() gives none for a pseudo-element's own frame). Asked quietly. */
static GLAY_Result pseudo_block(GLAY_Context * c, size_t fi, GLAY_Pseudo pseudo, GLAY_Node * out, GLAY_Error * error) {
  const Frame * f = &c->frames[fi];
  GMARK_CSS_Flow pf = box_flow(c, c->frames[f->block].box);
  Place place = place_of(c, fi);
  bool was = c->quiet;
  Made m;
  GLAY_Result r;
  *out = NULL;
  place.block = SIZE_MAX;
  c->quiet = true;
  r = element(c, f->node, pseudo, &pf, false, GLAY_FILL_NONE, &place, &m, error);
  c->quiet = was;
  if (r != GLAY_OK) {
    return r;
  }
  gmark_css_computed_free(m.style);
  /* Only a block-level block container takes a block mode (one that makes no box has none), and the first of each
     fill's establishes no independent formatting context (element()). */
  if (m.mode == &c->block_modes[0][0] || m.mode == &c->block_modes[1][0] || m.mode == &c->block_modes[2][0]) {
    *out = f->node;
  }
  return GLAY_OK;
}

/* A block box after a run-in sequence, from `s` on among the children of frame `fi`'s element: the first that
   generates a box, past white space that collapses, elements that generate none and other run-ins, when that is a block
   box that establishes no independent formatting context (CSS Display 3, 5: "immediately followed by a block box that
   does not establish a new block formatting context"). Past the last child the box after them is the element's
   ::after, a sibling of its children's boxes: `*out` is then the element and `*outp` its ::after (or its slot's).
   `*out` NULL: there is none. Asked quietly, of the predicate the walk uses. */
static GLAY_Result following_block(GLAY_Context * c, size_t fi, GLAY_Node s, GLAY_Pseudo sp, GLAY_Node * out, GLAY_Pseudo * outp,
    GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const Frame * f = &c->frames[fi];
  Kids kids = frame_kids(f);
  GMARK_CSS_Flow pf = box_flow(c, c->frames[f->block].box);
  Place place = place_of(c, fi);
  bool was = c->quiet;
  GLAY_Result r = GLAY_OK;
  place.block = SIZE_MAX;
  *out = NULL;
  *outp = GLAY_PSEUDO_NONE;
  c->quiet = true;
  for (; s; kids_next(c, &kids, s, sp, &s, &sp)) {
    GLAY_NodeKind kind = t->kind(t->user, s);
    if (kind == GLAY_NODE_TEXT) {
      const char * text = NULL;
      size_t len = 0;
      uint64_t version = 0;
      if ((r = t->text(t->user, s, &text, &len, &version, error)) != GLAY_OK) {
        break;
      }
      if (!len || glay__inline_collapsible(&c->inl, f->style, text, len)) {
        continue;
      }
      break;
    }
    if (kind == GLAY_NODE_ELEMENT) {
      Made m;
      bool block;
      if ((r = element(c, s, sp, &pf, false, s == c->body && sp == GLAY_PSEUDO_NONE ? GLAY_FILL_BODY : GLAY_FILL_NONE, &place, &m,
               error)) != GLAY_OK) {
        break;
      }
      gmark_css_computed_free(m.style);
      if (!m.makes_box && !m.contents) {
        continue;
      }
      if (m.makes_box && (m.run_in || m.oof)) {
        continue; /* an out-of-flow box is not in flow, and one between run-ins is in their sequence (CSS Display 3, 5) */
      }
      block = m.makes_box && !m.inline_level &&
          (m.mode == &c->block_modes[0][0] || m.mode == &c->block_modes[1][0] || m.mode == &c->block_modes[2][0]);
      *out = block ? s : NULL;
      *outp = block ? sp : GLAY_PSEUDO_NONE;
      break;
    }
    break;
  }
  c->quiet = was;
  /* The loop breaks on the item that ends the search; it ends with `s` NULL when the children ran out first. */
  if (r == GLAY_OK && !s && (r = pseudo_block(c, fi, pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER), out, error)) == GLAY_OK && *out) {
    *outp = pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER);
  }
  return r;
}

static GLAY_Result walk_loop(GLAY_Context * c, size_t * countp, size_t floor, GLAY_Node n, GLAY_Pseudo np, GLAY_Error * error);

/* Whether another run-in follows `n` among the children of frame `fi`'s element, past what a run-in sequence holds:
   white space that collapses, elements that make no box and out-of-flow boxes. Asked quietly. */
static GLAY_Result runin_follows(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo np, bool * follows, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const Frame * f = &c->frames[fi];
  Kids kids = frame_kids(f);
  GMARK_CSS_Flow pf = box_flow(c, c->frames[f->block].box);
  Place place = place_of(c, fi);
  bool was = c->quiet;
  GLAY_Node s = NULL;
  GLAY_Pseudo sp = GLAY_PSEUDO_NONE;
  GLAY_Result r = GLAY_OK;
  place.block = SIZE_MAX;
  *follows = false;
  c->quiet = true;
  for (kids_next(c, &kids, n, np, &s, &sp); s; kids_next(c, &kids, s, sp, &s, &sp)) {
    GLAY_NodeKind kind = t->kind(t->user, s);
    if (kind == GLAY_NODE_TEXT) {
      const char * text = NULL;
      size_t len = 0;
      uint64_t version = 0;
      if ((r = t->text(t->user, s, &text, &len, &version, error)) != GLAY_OK ||
          (len && !glay__inline_collapsible(&c->inl, f->style, text, len))) {
        break;
      }
      continue;
    }
    if (kind == GLAY_NODE_ELEMENT) {
      Made m;
      if ((r = element(c, s, sp, &pf, false, GLAY_FILL_NONE, &place, &m, error)) != GLAY_OK) {
        break;
      }
      gmark_css_computed_free(m.style);
      if ((!m.makes_box && !m.contents) || (m.makes_box && m.oof)) {
        continue;
      }
      *follows = m.makes_box && m.run_in;
    }
    break;
  }
  c->quiet = was;
  return r;
}

/* Generate the run-in sequence waiting for the block box of frame `count - 1` (CSS Display 3, 5): "inserted as direct
   children of the block box's first inline formatting context ... before that box's contents". When the box's content
   starts with another such block box, that one's first inline formatting context is the first, and the sequence waits
   for it. Each run-in is walked where it now is, as an inline-level box of this box's inline formatting context. */
static GLAY_Result runin_emit(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const GMARK_CSS_Computed_Style ** styles;
  GLAY_Pseudo * before;
  GLAY_Node * list;
  size_t k;
  GLAY_Result r;
  if (c->frames[count - 1].mixed) {
    /* The sequence goes "preceding any other boxes generated by the contents of the block (including the box generated
       by the ::before pseudo-element, if any)", so the box after it is the ::before when that is a block box, else the
       first of the children (or, past them, the ::after: following_block()). */
    const Frame * f = &c->frames[count - 1];
    GLAY_Node next = NULL, first = NULL;
    GLAY_Pseudo np = GLAY_PSEUDO_NONE, fp = GLAY_PSEUDO_NONE;
    Kids k = frame_kids(f);
    if ((r = pseudo_block(c, count - 1, pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE), &next, error)) != GLAY_OK) {
      return r;
    }
    if (next) {
      np = pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE);
    }
    else {
      kids_first(c, &k, &first, &fp);
      if ((r = following_block(c, count - 1, first, fp, &next, &np, error)) != GLAY_OK) {
        return r;
      }
    }
    if (next) {
      c->runin_target = next;
      c->runin_target_pseudo = np;
      return GLAY_OK;
    }
  }
  list = c->runin;
  styles = c->runin_text;
  before = c->runin_before;
  k = c->runin_count;
  c->runin = NULL;
  c->runin_text = NULL;
  c->runin_before = NULL;
  c->runin_count = c->runin_cap = 0;
  c->runin_target = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  /* White space after the last run-in is not between two: it stays where it was, where it collapses (at the end of a
     line, or between block-level boxes, where it makes no box). */
  while (k && styles[k - 1]) {
    k--;
  }
  r = GLAY_OK;
  for (size_t i = 0; i < k && r == GLAY_OK; i++) {
    size_t at = count;
    if (styles[i]) {
      r = text_styled(c, count - 1, list[i], styles[i], error);
      continue;
    }
    if (before[i] != GLAY_PSEUDO_NONE) {
      /* An element's run-in ::before, or its slot's, generated here from the element's style (the originating style,
         which only a marker reads: GLAY_GenContent). */
      GMARK_CSS_Computed_Style * os = NULL;
      uint64_t ov = 0;
      if ((r = t->style(t->user, list[i], GLAY_PSEUDO_NONE, &os, &ov, error)) == GLAY_OK) {
        r = os ? generated_for(c, count, list[i], os, before[i], true, error)
               : fail(error, GLAY_ERR_INVALID, "The styled tree gave no style for an element it gave one before", "style");
      }
      gmark_css_computed_free(os);
      continue;
    }
    c->runin_emitting = list[i];
    r = walk_loop(c, &at, count, list[i], GLAY_PSEUDO_NONE, error);
    c->runin_emitting = NULL;
  }
  c->a->free_fn(c->a->ctx, list);
  c->a->free_fn(c->a->ctx, (void *)styles);
  c->a->free_fn(c->a->ctx, before);
  return r;
}

/* Generate the run-in sequence waiting for block pseudo-element box `b` of frame `count - 1`'s element (its ::before or
   ::after, which no frame of the walk is for): in a frame of its own above that one, as runin_emit() generates it into an
   element's box, before the pseudo-element's own content. A pending ::first-letter looks in the run-ins' text as the
   walk sets it, and then (if they hold none) in the content after them (generated_for()). */
static GLAY_Result runin_into_generated(GLAY_Context * c, size_t count, GLAY_Box * b, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  Frame fr;
  GLAY_Result r;
  memset(&fr, 0, sizeof fr);
  fr.node = c->runin_target;
  fr.pseudo = c->runin_target_pseudo;
  fr.kind = FRAME_BLOCK;
  fr.box = b;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  fr.block = count;
  fr.align = f->align;
  fr.summary = f->summary;
  if ((r = push(c, count, &fr, error)) != GLAY_OK) {
    return r;
  }
  return runin_emit(c, count + 1, error);
}

/* Keep `n` in the waiting run-in sequence: a run-in (`text_style` NULL), or white space after one in that style;
   `before` the run-in's ::before (::GLAY_PSEUDO_BEFORE, or a details' slot's), or ::GLAY_PSEUDO_NONE for `n` itself. */
static GLAY_Result runin_keep(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * text_style, GLAY_Pseudo before,
    GLAY_Error * error) {
  if (c->runin_count == c->runin_cap) {
    size_t cap = c->runin_cap ? c->runin_cap * 2 : 8;
    GLAY_Node * grown = (GLAY_Node *)c->a->realloc_fn(c->a->ctx, c->runin, cap * sizeof *grown);
    const GMARK_CSS_Computed_Style ** styles;
    GLAY_Pseudo * flags;
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
    }
    c->runin = grown;
    styles = (const GMARK_CSS_Computed_Style **)c->a->realloc_fn(c->a->ctx, (void *)c->runin_text, cap * sizeof *styles);
    if (!styles) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
    }
    c->runin_text = styles;
    flags = (GLAY_Pseudo *)c->a->realloc_fn(c->a->ctx, c->runin_before, cap * sizeof *flags);
    if (!flags) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
    }
    c->runin_before = flags;
    c->runin_cap = cap;
  }
  c->runin[c->runin_count] = n;
  c->runin_text[c->runin_count] = text_style;
  c->runin_before[c->runin_count] = before;
  c->runin_count++;
  return GLAY_OK;
}

/* Whether element `n`'s content holds an in-flow block-level box in its own flow: a child whose display is block-level
   and that is neither floated nor absolutely positioned, or one inside a child that is an inline box or has `display:
   contents`. */
static GLAY_Result holds_block(GLAY_Context * c, GLAY_Node n, bool * out, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_Result r = GLAY_OK;
  *out = false;
  /* The subtree in order, walked by the tree's own links and not by a call, so that any depth of inline boxes takes no
     more of the C stack (design.md §1). */
  GLAY_Node k = t->first_child(t->user, n);
  while (k && !*out && r == GLAY_OK) {
    bool into = false;
    GMARK_CSS_Computed_Style * s = NULL;
    uint64_t v = 0;
    GLAY_DisplayRead d;
    if (t->kind(t->user, k) == GLAY_NODE_ELEMENT && (r = t->style(t->user, k, GLAY_PSEUDO_NONE, &s, &v, error)) != GLAY_OK) {
      return r;
    }
    if (s) {
      r = glay__read_display(&c->props, s, &d, error);
      if (r == GLAY_OK && (d.kind == GLAY_DISPLAY_BLOCK || d.kind == GLAY_DISPLAY_FLOW_ROOT)) {
        const GMARK_CSS_Value * pos = gmark_css_computed_root(s, c->inl.p.position);
        *out = glay__is_keyword(gmark_css_computed_root(s, c->inl.p.float_), "none") &&
               !glay__is_keyword(pos, "absolute") && !glay__is_keyword(pos, "fixed");
      }
      gmark_css_computed_free(s);
      into = r == GLAY_OK && !*out && (d.kind == GLAY_DISPLAY_INLINE || d.kind == GLAY_DISPLAY_CONTENTS) &&
             t->first_child(t->user, k);
    }
    if (into) {
      k = t->first_child(t->user, k);
      continue;
    }
    while (k && !t->next_sibling(t->user, k)) {
      k = t->parent(t->user, k);
      if (k == n) {
        k = NULL;
      }
    }
    k = k ? t->next_sibling(t->user, k) : NULL;
  }
  return r;
}

/* A run-in element `n` of block frame `fi`: whether it waits for the block box after it, and if so it is kept. */
static GLAY_Result runin_defer(GLAY_Context * c, size_t fi, GLAY_Node n, bool * deferred, GLAY_Error * error) {
  GLAY_Node target = NULL, next = NULL;
  GLAY_Pseudo tp = GLAY_PSEUDO_NONE, np = GLAY_PSEUDO_NONE;
  Kids k = frame_kids(&c->frames[fi]);
  bool block = false;
  GLAY_Result r;
  *deferred = false;
  if (n == c->runin_emitting || c->frames[fi].kind != FRAME_BLOCK) {
    return GLAY_OK; /* being generated where it goes; or not a block container's child, where it is inline-level */
  }
  kids_next(c, &k, n, GLAY_PSEUDO_NONE, &next, &np);
  if ((r = following_block(c, fi, next, np, &target, &tp, error)) != GLAY_OK || !target) {
    return r;
  }
  /* A run-in box with a flow inner display inlinifies its contents (CSS Display 3, 5), and an inline box inlinified
     inlinifies its own in-flow children in turn (2.7), which markup computes: it holds no in-flow block-level box, which
     would break it around that block (CSS 2 §9.2.1.1) and which the block after it, moved into, could not hold. */
  if ((r = holds_block(c, n, &block, error)) != GLAY_OK) {
    return r;
  }
  if (block) {
    return fail(error, GLAY_ERR_INTERNAL,
        "markup computed a block-level display for an in-flow box inside a run-in, which CSS Display 3, 5 inlinifies", "display");
  }
  if (c->runin_count && (c->runin_target != target || c->runin_target_pseudo != tp || c->runin_frame != fi)) {
    return fail(error, GLAY_ERR_INTERNAL, "A run-in sequence waits for a block box another one does not", "run-in");
  }
  if ((r = runin_keep(c, n, NULL, GLAY_PSEUDO_NONE, error)) != GLAY_OK) {
    return r;
  }
  c->runin_target = target;
  c->runin_target_pseudo = tp;
  c->runin_frame = fi;
  *deferred = true;
  return GLAY_OK;
}

/* The first item of frame `count - 1`, just entered. The default summary's kid is its text, the layout context's
   (GLAY_ContextOptions::details_summary), given here as an `img` gives the text it represents: a text run of the
   details in the default summary's style. */
static GLAY_Result kids_enter(GLAY_Context * c, size_t count, GLAY_Node * n, GLAY_Pseudo * np, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  Kids kids = frame_kids(f);
  GLAY_Result r;
  if (f->pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY &&
      (r = text_given(c, count - 1, f->node, f->style, c->summary_text, c->summary_length, 0, error)) != GLAY_OK) {
    return r;
  }
  kids_first(c, &kids, n, np);
  return GLAY_OK;
}

/* A pre-order walk of the styled tree from `n`, on an explicit stack of `*countp` frames. With `floor` 0 it is the
   whole walk, which ends when the last frame is left. Otherwise it walks the one node `n` in frame `floor - 1` (a
   run-in generated where it goes) and returns once that node is done, leaving the frames below `floor` as they were. */
static GLAY_Result walk_loop(GLAY_Context * c, size_t * countp, size_t floor, GLAY_Node n, GLAY_Pseudo np, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  size_t count = *countp;
  Made made;
  Frame fr;
  GLAY_Result r = GLAY_OK;
  /* The item after `node` (of pseudo-element `pseudo`) among the kids of the frame it is in. */
#define WALK_NEXT(node, pseudo)                                                                                              \
  do {                                                                                                                     \
    if (count == floor) {                                                                                                  \
      goto done;                                                                                                           \
    }                                                                                                                      \
    {                                                                                                                      \
      Kids kids_ = frame_kids(&c->frames[count - 1]);                                                                      \
      kids_next(c, &kids_, (node), (pseudo), &n, &np);                                                                     \
    }                                                                                                                      \
  } while (0)
  while (count > 0 && count >= floor) {
    size_t fi = count - 1;
    Frame * f = &c->frames[fi];
    if (!n) {
      GLAY_Pseudo left;
      if (pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER) != GLAY_PSEUDO_NONE &&
          (r = generated(c, count, pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER), error)) != GLAY_OK) {
        goto fail;
      }
      f = &c->frames[fi];
      if (f->kind == FRAME_INLINE && f->split &&
          (f->gen != c->frames[f->block].anon_gen || !c->frames[f->block].anon)) {
        /* A broken inline box ends in a part after the last block-level box inside it (CSS 2 §9.2.1.1: "even if either
           side is empty"), which holds its end edge. No anonymous block box is open when nothing has followed that
           block-level box yet. */
        GLAY_Box * ignored = NULL;
        if ((r = inline_target(c, fi, &ignored, error)) != GLAY_OK) {
          goto fail;
        }
      }
      glay__counters_close(c->counters);
      if (f->group_after && fi && (r = scroll_group_left(c, f, error)) != GLAY_OK) {
        goto fail;
      }
      if (c->fl_style && c->fl_frame == fi) {
        /* Its first formatted line had no letter, or it has none: then neither has the block it is the first in-flow
           child of ("If no such line exists, it has no first formatted line", CSS Pseudo 4, 2.3), and a block after it
           is not on that block's first formatted line. */
        fl_cancel(c);
      }
      fl_resume(c, f->fl_saved);
      f->fl_saved = NULL;
      n = f->node;
      left = f->pseudo;
      gmark_css_computed_free(f->contents);
      count--;
      if (count == 0) {
        break;
      }
      WALK_NEXT(n, left);
      continue;
    }
    switch (t->kind(t->user, n)) {
    case GLAY_NODE_TEXT: {
      /* A text node's style is its parent element's, which is the frame's element. White space after a run-in that
         waits for a block box waits with it: the white space between two run-ins is part of their sequence (CSS
         Display 3, 5); after the last it collapses where it is. */
      const char * ts = NULL;
      size_t tl = 0;
      uint64_t tv = 0;
      if (c->runin_count && c->runin_frame == fi) {
        if ((r = t->text(t->user, n, &ts, &tl, &tv, error)) != GLAY_OK) {
          goto fail;
        }
        if (glay__inline_collapsible(&c->inl, f->style, ts, tl)) {
          if ((r = runin_keep(c, n, f->style, GLAY_PSEUDO_NONE, error)) != GLAY_OK) {
            goto fail;
          }
          WALK_NEXT(n, GLAY_PSEUDO_NONE);
          break;
        }
      }
      if ((r = text(c, fi, n, error)) != GLAY_OK) {
        goto fail;
      }
      WALK_NEXT(n, GLAY_PSEUDO_NONE);
      break;
    }
    case GLAY_NODE_ELEMENT: {
      GLAY_Box * b = NULL;
      /* The containing block, against whose flow the element's is checked, is its block container. */
      GMARK_CSS_Flow pf = box_flow(c, c->frames[f->block].box);
      Place place = place_of(c, fi);
      bool deferred = false;
      if ((r = element(c, n, np, &pf, false, n == c->body && np == GLAY_PSEUDO_NONE ? GLAY_FILL_BODY : GLAY_FILL_NONE, &place,
               &made, error)) != GLAY_OK) {
        goto fail;
      }
      if (made.br) {
        r = forced_break(c, fi, n, made.style, error);
        gmark_css_computed_free(made.style);
        if (r != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (made.wbr) {
        r = break_opportunity(c, fi, n, made.style, made.version, error);
        gmark_css_computed_free(made.style);
        if (r != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (made.top && made.makes_box && (r = generated_for(c, count, n, made.style, GLAY_PSEUDO_BACKDROP, false, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      f = &c->frames[fi]; /* the walk's frames may have moved */
      if (made.oof && !made.top && c->runin_count && c->runin_frame == fi && n != c->runin_emitting) {
        /* CSS Display 3, 5: a run-in sequence holds the out-of-flow boxes between its run-ins, which go where they do. */
        bool between = false;
        if ((r = runin_follows(c, fi, n, np, &between, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if (between) {
          gmark_css_computed_free(made.style);
          if ((r = runin_keep(c, n, NULL, GLAY_PSEUDO_NONE, error)) != GLAY_OK) {
            goto fail;
          }
          WALK_NEXT(n, np);
          break;
        }
      }
      /* A details' ::details-content is the last of its kids, so no block box follows a run-in one; its default summary
         is never a run-in (element()). */
      if (made.makes_box && made.run_in && np == GLAY_PSEUDO_NONE && (r = runin_defer(c, fi, n, &deferred, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      if (deferred) {
        /* It goes into the block box after it, where that box's frame generates it. */
        gmark_css_computed_free(made.style);
        WALK_NEXT(n, np);
        break;
      }
      memset(&fr, 0, sizeof fr);
      fr.node = n;
      fr.pseudo = np;
      if (np == GLAY_PSEUDO_NONE) {
        fr.details = details_of(c, n, &fr.summary);
      }
      else {
        fr.summary = f->summary; /* the details' (this is its frame) */
      }
      fr.block = f->block;
      fr.align = made.html.align_descendants != GLAY_HTML_ALIGN_NONE ? made.html.align_descendants : f->align;
      if (made.replaced) {
        /* A replaced element: its box, its counters, and nothing of what is inside it (CSS Generated Content 3, 2: its
           contents generate no boxes; it has no ::before or ::after). */
        GLAY_BoxHtml bh;
        memset(&bh, 0, sizeof bh);
        bh.aligned = made.html.applicable_align ? GLAY_HTML_ALIGN_NONE : f->align;
        bh.middle_on_baseline = made.html.middle_on_baseline;
        if (made.inline_level) {
          GLAY_Box * parent = NULL;
          /* An atomic inline before any letter: a pending ::first-letter has none (CSS Pseudo 4, 3.1). */
          if (c->fl_style) {
            fl_cancel(c);
          }
          if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK) {
            gmark_css_computed_free(made.style);
            goto fail;
          }
          if ((r = append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
            goto fail;
          }
        }
        else {
          GLAY_Box * parent = NULL;
          if (made.top) {
            parent = glay_box_tree_root(c->boxes);
          }
          else if (made.oof) {
            if ((r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
              gmark_css_computed_free(made.style);
              goto fail;
            }
          }
          else {
            if (c->fl_style && c->fl_frame == f->block) {
              fl_cancel(c); /* content the first formatted line does not enter: it establishes no line of its own */
            }
            parent = block_target(c, fi);
          }
          if ((r = append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
            goto fail;
          }
        }
        glay__box_set_html(b, &bh);
        if ((r = glay__box_set_replaced(b, &made.rep, error)) != GLAY_OK ||
            (made.style_contain && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) ||
            (r = glay__counters_element(c->counters, &c->props, made.style, made.list_item, error)) != GLAY_OK ||
            (r = scroll_marker(c, count, count, n, np, (const GMARK_CSS_Computed_Style *)glay_box_style(b),
                 glay__position(&c->props, (const GMARK_CSS_Computed_Style *)glay_box_style(b)), made.top != 0, error)) !=
                GLAY_OK) {
          goto fail;
        }
        glay__counters_close(c->counters);
        WALK_NEXT(n, np);
        break;
      }
      if (made.contents) {
        /* Its text-decoration-line decorates nothing: "Line decorations are propagated through the box tree, not
           through inheritance, and thus have no effect on descendants when specified on an element with display:
           contents" (CSS Text Decoration 4, 2.1); decorations_make() walks boxes, and it has none. */
        fr.kind = FRAME_CONTENTS;
        fr.contents = made.style;
        fr.style = made.style;
        if ((r = push(c, count, &fr, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        count++;
        if ((r = enter(c, count, error)) != GLAY_OK) {
          goto fail;
        }
        if ((r = kids_enter(c, count, &n, &np, error)) != GLAY_OK) {
          goto fail;
        }
        break;
      }
      if (!made.makes_box) {
        WALK_NEXT(n, np);
        break;
      }
      if ((uint64_t)count + 2 > c->limits.max_depth) {
        gmark_css_computed_free(made.style);
        r = fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
        goto fail;
      }
      fr.scroller = scroll_container_made(c, n, np, &made);
      if (fr.scroller) {
        /* The boxes before it: a group that precedes it, then its buttons (CSS Overflow 5). */
        if ((group_wanted(c, made.style) == 1 &&
                (r = scroll_group(c, count, n, np, made.style, false, &fr, error)) != GLAY_OK) ||
            (r = scroll_buttons(c, count, n, np, made.style, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        f = &c->frames[fi]; /* the walk's frames may have moved */
      }
      if (made.inline_level) {
        GLAY_Box * parent = NULL;
        if ((r = inline_target(c, fi, &parent, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if ((r = append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
          goto fail;
        }
        if (made.atomic) {
          /* An atomic inline: the block container of what is inside it. Content before any letter: a pending
             ::first-letter has none (CSS Pseudo 4, 3.1), and its own content's first letter is not it. */
          if (c->fl_style) {
            fl_cancel(c);
          }
          Kids kids = frame_kids(&fr);
          fr.kind = FRAME_BLOCK;
          fr.block = count;
          pf = box_flow(c, b);
          fr.flex = fr.mixed = made.flex; /* an inline-flex container's text is in anonymous items */
          if (!made.skips && !fr.flex && (r = prescan(c, &kids, made.style, &pf, &fr.mixed, error)) != GLAY_OK) {
            goto fail;
          }
        }
        else {
          fr.kind = FRAME_INLINE;
          fr.gen = c->frames[f->block].anon_gen;
        }
      }
      else if (made.oof) {
        GLAY_Box * parent = made.top ? glay_box_tree_root(c->boxes) : NULL;
        Kids kids;
        if (!made.top && (r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if ((r = append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
          goto fail;
        }
        if ((r = fl_suspend(c, &fr.fl_saved, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        fr.kind = FRAME_BLOCK;
        fr.block = count;
        pf = box_flow(c, b);
        kids = frame_kids(&fr);
        fr.flex = fr.mixed = made.flex; /* a flex container's text is in anonymous items */
        if (!made.skips && !fr.flex && (r = prescan(c, &kids, made.style, &pf, &fr.mixed, error)) != GLAY_OK) {
          fl_resume(c, fr.fl_saved);
          goto fail;
        }
      }
      else {
        if (made.flex && c->fl_style && c->fl_frame == f->block) {
          /* A flex container takes no part in the block formatting context its ancestor's first line is in. */
          fl_cancel(c);
        }
        if (!made.legend && c->fl_style && c->fl_frame == f->block) {
          /* A block box before any letter: the first formatted line is its own (CSS Pseudo 4, 2.3), where the first
             letter is looked for now; one that establishes an independent formatting context for its contents too,
             which takes part in this block formatting context all the same (3.2's note: what "does not participate in a
             block formatting context" cannot hold an ancestor's first-letter text). */
          c->fl_frame = count;
          c->fl_moved = true;
        }
        /* A rendered legend is the fieldset's box's child and breaks no anonymous box of its content, whose first formatted
           line and first letter are none of its. */
        if (made.legend && (r = fl_suspend(c, &fr.fl_saved, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if ((r = append(c, made.legend ? c->frames[f->block].box : block_target(c, fi), n, np, &made, &b, error)) != GLAY_OK) {
          fl_resume(c, fr.fl_saved);
          goto fail;
        }
        fr.kind = FRAME_BLOCK;
        fr.block = count;
        pf = box_flow(c, b);
        {
          Kids kids = frame_kids(&fr);
          fr.flex = fr.mixed = made.flex; /* a flex container's text is in anonymous items */
          if (!made.skips && !fr.flex && (r = prescan(c, &kids, made.style, &pf, &fr.mixed, error)) != GLAY_OK) {
            goto fail;
          }
        }
      }
      if (fr.scroller && group_wanted(c, made.style) == 2) {
        /* A group that follows it, made now, before its content, so that the markers have somewhere to go. */
        if ((r = scroll_group(c, count, n, np, made.style, true, &fr, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          fl_resume(c, fr.fl_saved);
          goto fail;
        }
        f = &c->frames[fi];
      }
      fr.box = b;
      fr.style = made.style;
      fr.legacy = fr.flex && glay__legacy_box(&c->props, made.style);
      fr.list_item = made.list_item;
      fr.skips = made.skips;
      fr.style_contain = made.style_contain;
      {
        GLAY_BoxHtml bh;
        memset(&bh, 0, sizeof bh);
        bh.aligned = made.html.applicable_align ? GLAY_HTML_ALIGN_NONE : f->align;
        bh.vertical_marquee = made.html.vertical_marquee;
        glay__box_set_html(b, &bh);
      }
      if ((r = push(c, count, &fr, error)) != GLAY_OK) {
        fl_resume(c, fr.fl_saved);
        goto fail;
      }
      count++;
      /* A details' default summary has no ::first-line or ::first-letter of its own: no selector reaches it. Its slot
         has the slot's. */
      if ((fr.kind == FRAME_BLOCK && !fr.skips && !fr.flex && (fr.pseudo == GLAY_PSEUDO_NONE || fr.pseudo == GLAY_PSEUDO_DETAILS_CONTENT) &&
              (r = block_pseudos(c, count - 1, error)) != GLAY_OK) ||
          (r = enter(c, count, error)) != GLAY_OK) {
        goto fail;
      }
      if (fr.skips) {
        n = NULL; /* its children are skipped (enter()) */
        break;
      }
      if (made.html.represents_text && made.html.text_length &&
          (r = text_given(c, count - 1, n, c->frames[count - 1].style, made.html.text, made.html.text_length, 0, error)) != GLAY_OK) {
        /* An `img` that represents text: a non-replaced phrasing element whose content is that text (the HTML Standard's
           rendering, "Images"), before its children, which an `img` has none of. */
        goto fail;
      }
      if ((r = kids_enter(c, count, &n, &np, error)) != GLAY_OK) {
        goto fail;
      }
      break;
    }
    default:
      r = fail(error, GLAY_ERR_INVALID, "The tree gave a node of a kind that is not one", "kind");
      goto fail;
    }
  }
done:
#undef WALK_NEXT
  *countp = count;
  return GLAY_OK;
fail:
  /* The node the walk was at names the failure, where nothing nearer has: the item being taken, or the element whose
     end was being walked. */
  if (error && !error->node) {
    error->node = n ? n : count ? c->frames[count - 1].node : NULL;
  }
  fl_cancel(c);
  while (count > floor) {
    gmark_css_computed_free(c->frames[--count].contents);
    fl_resume(c, c->frames[count].fl_saved);
    c->frames[count].fl_saved = NULL;
    fl_cancel(c);
  }
  *countp = count;
  return r;
}

/* prescan() of the root, for the boxes that are its own children. */
static GLAY_Result root_scroll_mixed(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * style,
    bool * mixed, GLAY_Error * error) {
  Place place = {style, NULL, SIZE_MAX, NULL, false, false, false, false};
  bool was = c->quiet;
  GLAY_Result r;
  c->quiet = true;
  r = scroll_boxes_block(c, root, GLAY_PSEUDO_NONE, style, &c->icb_flow, &place, mixed, error);
  c->quiet = was;
  return r;
}

/* The walk of the styled tree below the root. */
static GLAY_Result walk(GLAY_Context * c, GLAY_Node root, GLAY_Box * root_box, const Made * root_made, GLAY_Error * error) {
  size_t count = 0;
  Frame fr;
  GLAY_Result r;
  c->runin_count = 0;
  c->runin_target = c->runin_emitting = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  memset(&fr, 0, sizeof fr);
  fr.node = root;
  fr.kind = FRAME_BLOCK;
  fr.box = root_box;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(root_box);
  fr.list_item = root_made->list_item;
  fr.skips = root_made->skips;
  fr.style_contain = root_made->style_contain;
  fr.block = 0;
  fr.details = details_of(c, root, &fr.summary);
  {
    Kids kids = frame_kids(&fr);
    fr.flex = fr.mixed = root_made->flex;
    fr.legacy = fr.flex && glay__legacy_box(&c->props, fr.style);
    if ((!fr.skips && !fr.flex && (r = prescan(c, &kids, fr.style, &c->icb_flow, &fr.mixed, error)) != GLAY_OK) ||
        (!fr.skips && !fr.mixed && (!c->embedded || scrolls_here(c, root, fr.style)) &&
            (r = root_scroll_mixed(c, root, fr.style, &fr.mixed, error)) != GLAY_OK) ||
        (r = push(c, count, &fr, error)) != GLAY_OK) {
      return r;
    }
  }
  count = 1;
  c->frames[0].scroller = !c->embedded || scrolls_here(c, root, fr.style);
  if (c->frames[0].scroller) {
    /* The root's group and buttons are its own children: a group before its content, the buttons after that, and a
       group after it moved there once the walk is done. */
    Frame mine = c->frames[0];
    int wanted = group_wanted(c, fr.style);
    if (wanted && (r = scroll_group(c, count, root, GLAY_PSEUDO_NONE, fr.style, wanted == 2, &mine, error)) != GLAY_OK) {
      return r;
    }
    c->frames[0].group = mine.group;
    c->frames[0].group_pseudo = mine.group_pseudo;
    c->frames[0].group_after = mine.group_after;
    if ((r = scroll_buttons(c, count, root, GLAY_PSEUDO_NONE, fr.style, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((root_made->top &&
          (r = generated_for(c, count, root, fr.style, GLAY_PSEUDO_BACKDROP, false, error)) != GLAY_OK) ||
      (!fr.skips && !fr.flex && (r = block_pseudos(c, 0, error)) != GLAY_OK) || (r = enter(c, count, error)) != GLAY_OK) {
    fl_cancel(c);
    gmark_css_computed_free(c->frames[0].contents);
    return r;
  }
  {
    GLAY_Node first = NULL;
    GLAY_Pseudo fp = GLAY_PSEUDO_NONE;
    if (!fr.skips && (r = kids_enter(c, count, &first, &fp, error)) != GLAY_OK) {
      return r;
    }
    if ((r = walk_loop(c, &count, 0, first, fp, error)) != GLAY_OK) {
      return r;
    }
  }
  if (c->runin_count) {
    return fail(error, GLAY_ERR_INTERNAL, "A run-in sequence's block box was not generated", "run-in");
  }
  if (c->frames[0].group_after) {
    glay__box_move_to_end(c->frames[0].group);
    return scroll_group_left(c, &c->frames[0], error);
  }
  return GLAY_OK;
}

/* The principal writing mode (CSS Writing Modes 4, 8): the root's flow, except that when the root has an HTML body child
   whose display is not none, the root's used writing-mode and direction are the first such child's computed ones. The
   text lets text-orientation propagate too, and does not require it; it is left the root's. A tree without
   `html_name` has no HTML elements. Containment on the html element or on the body turns the propagation off (CSS
   Containment 2, 3: "propagation ... from the body to the root or viewport" does not happen), here and for `overflow`
   (viewport_source()). */
static bool contained(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  GLAY_Containment k;
  glay__containment_read(&c->props, style, &k);
  return k.size || k.inline_size || k.layout || k.style || k.paint;
}

static GLAY_Result principal_body(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style,
    GMARK_CSS_Flow * out, GLAY_Node * body, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const char * name;
  GLAY_Result r;
  *out = gmark_css_computed_flow(root_style);
  *body = NULL;
  if (c->embedded || !glay_styled_tree_has(t, GLAY_STYLED_CB_HTML_NAME) || !(name = t->html_name(t->user, root)) || strcmp(name, "html") != 0 ||
      contained(c, root_style)) {
    return GLAY_OK;
  }
  for (GLAY_Node k = t->first_child(t->user, root); k; k = t->next_sibling(t->user, k)) {
    const char * kn;
    GMARK_CSS_Computed_Style * ks = NULL;
    uint64_t kv = 0;
    GLAY_DisplayRead d;
    if (t->kind(t->user, k) != GLAY_NODE_ELEMENT || !(kn = t->html_name(t->user, k)) || strcmp(kn, "body") != 0) {
      continue;
    }
    if ((r = t->style(t->user, k, GLAY_PSEUDO_NONE, &ks, &kv, error)) != GLAY_OK) {
      return r;
    }
    if (!ks) {
      return fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
    }
    if ((r = glay__read_display(&c->props, ks, &d, error)) != GLAY_OK) {
      gmark_css_computed_free(ks);
      return r;
    }
    if (d.kind != GLAY_DISPLAY_NONE && contained(c, ks)) {
      gmark_css_computed_free(ks);
      return GLAY_OK; /* the body: it has containment, so nothing of it propagates */
    }
    if (d.kind != GLAY_DISPLAY_NONE) {
      GMARK_CSS_Flow bf = gmark_css_computed_flow(ks);
      out->writing_mode = bf.writing_mode;
      out->direction = bf.direction;
      *body = k;
      gmark_css_computed_free(ks);
      return GLAY_OK;
    }
    gmark_css_computed_free(ks);
  }
  return GLAY_OK;
}

static GLAY_Result principal(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style, GMARK_CSS_Flow * out,
    GLAY_Error * error) {
  GLAY_Node body;
  return principal_body(c, root, root_style, out, &body, error);
}

/* Whether a style's `overflow` is `visible` in both axes. */
static bool overflow_visible(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, c->props.overflow_x), "visible") &&
         glay__is_keyword(gmark_css_computed_root(style, c->props.overflow_y), "visible");
}

/* The element whose `overflow` the viewport takes (CSS Overflow 3, 3.3): the root, or, when the root is an HTML html
   element whose overflow is `visible` in both axes, its first body child whose display is not none (the body
   principal_body() finds, whatever the document mode). `*source` and `*style` (a reference the caller releases). */
static GLAY_Result viewport_source(GLAY_Context * c, GLAY_Node root, GLAY_Node * source, GMARK_CSS_Computed_Style ** style,
    GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GMARK_CSS_Computed_Style * rs = NULL;
  GMARK_CSS_Flow f;
  GLAY_Node body = NULL;
  uint64_t v = 0;
  GLAY_Result r;
  *source = NULL;
  *style = NULL;
  if ((r = t->style(t->user, root, GLAY_PSEUDO_NONE, &rs, &v, error)) != GLAY_OK) {
    return r;
  }
  if (!rs) {
    return fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if ((r = principal_body(c, root, rs, &f, &body, error)) != GLAY_OK) {
    gmark_css_computed_free(rs);
    return r;
  }
  if (body && overflow_visible(c, rs)) {
    GMARK_CSS_Computed_Style * bs = NULL;
    gmark_css_computed_free(rs);
    if ((r = t->style(t->user, body, GLAY_PSEUDO_NONE, &bs, &v, error)) != GLAY_OK) {
      return r;
    }
    if (!bs) {
      return fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
    }
    *source = body;
    *style = bs;
    return GLAY_OK;
  }
  *source = root;
  *style = rs;
  return GLAY_OK;
}

/* The next box after `b` in a pre-order walk of the subtree of `top`, or NULL. */
static const GLAY_Box * next_in(const GLAY_Box * b, const GLAY_Box * top) {
  if (glay_box_first_child(b)) {
    return glay_box_first_child(b);
  }
  while (b != top && !glay_box_next_sibling(b)) {
    b = glay_box_parent(b);
  }
  return b == top ? NULL : glay_box_next_sibling(b);
}

/* The next box after `b`'s subtree in a pre-order walk of the subtree of `top`, or NULL. */
static const GLAY_Box * next_over(const GLAY_Box * b, const GLAY_Box * top) {
  while (b != top && !glay_box_next_sibling(b)) {
    b = glay_box_parent(b);
  }
  return b == top ? NULL : glay_box_next_sibling(b);
}

/* The nearest element a box stands for: its own, or its parent's (a text run's, an anonymous box's). */
static const GLAY_Box * element_box(const GLAY_Box * b) {
  while (b && !glay_box_node(b)) {
    b = glay_box_parent(b);
  }
  return b;
}

/* A ruby (CSS Ruby 1), once its content is known: a ruby container box, or the first box of a run of misparented internal
   ruby boxes that an anonymous one wraps. What its plan (ruby.c) or its properties hold that layout does not lay out
   as ruby is refused by name, at the box it is found at, or at the ruby; the inline layout asks the same question and
   lays a refused ruby out as the inline boxes it is made of. */
static GLAY_Result ruby_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error) {
  GLAY_RubyPlan plan;
  InlineRefusal ir;
  const GLAY_Box * at;
  bool ok = false;
  GLAY_Result r;
  GLAY_RubyRole role;
  const GLAY_Box * first = b;
  if (glay__ruby_principal(&c->inl, b)) {
    /* A block or run-in ruby's principal box: the anonymous ruby container of its children (CSS Ruby 1, 2.1.2). */
    if (!(first = glay_box_first_child(b))) {
      return GLAY_OK;
    }
    role = GLAY_RUBY_PRINCIPAL;
  }
  else if (glay_box_mode(b) != &c->inl.inline_mode) {
    return GLAY_OK;
  }
  else if ((role = glay__ruby_role(&c->inl, b)) != GLAY_RUBY_CONTAINER && !glay__ruby_run_start(&c->inl, b)) {
    return GLAY_OK;
  }
  else if (glay__ruby_in_annotation(&c->inl, b)) {
    return GLAY_OK; /* a nested ruby: its outer ruby's check is its own */
  }
  if ((r = glay__ruby_plan(&c->inl, role == GLAY_RUBY_CONTAINER ? b : NULL, first, &plan, error)) != GLAY_OK) {
    glay__ruby_plan_free(&c->inl, &plan);
    return r;
  }
  at = element_box(b);
  ir.c = c;
  ir.node = at ? glay_box_node(at) : NULL;
  ir.pseudo = at ? glay_box_pseudo(at) : GLAY_PSEUDO_NONE;
  r = glay__inline_ruby_check(&c->inl, &plan, inline_refuse, &ir, &ok, error);
  glay__ruby_plan_free(&c->inl, &plan);
  return r;
}

/* Keep `style` (a new reference) as the style `box` is set in on the first line. */
static void line_style_keep(const GLAY_Box * box, const GMARK_CSS_Computed_Style * style) {
  glay__box_set_line_style((GLAY_Box *)glay__mutable(box), gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style)));
}

/* The element a box's style is inherited from in the tree: its own, or for a box with none (anonymous, a text run's)
   the nearest box above it with one. */
static GLAY_Node style_node(const GLAY_Box * box) {
  while (box && !glay_box_node(box)) {
    box = glay_box_parent(box);
  }
  return box ? glay_box_node(box) : NULL;
}

/* The parent of element `n`, or of `n`'s pseudo-element `*pseudo`, in the flat tree, as a node and pseudo-element
   (`*pseudo` updated): a child of an HTML details but its first summary is in the details' ::details-content slot (the
   HTML Standard's rendering, "The details and summary elements"), and inherits from it; the slot's parent is the
   details. NULL at the root. */
static GLAY_Node flat_parent(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo * pseudo) {
  GLAY_Node up, summary = NULL;
  if (*pseudo == GLAY_PSEUDO_DETAILS_CONTENT) {
    *pseudo = GLAY_PSEUDO_NONE;
    return n;
  }
  up = c->tree->parent(c->tree->user, n);
  *pseudo = up && details_of(c, up, &summary) && summary != n ? GLAY_PSEUDO_DETAILS_CONTENT : GLAY_PSEUDO_NONE;
  return up;
}

/* The style of element `node`, or of its pseudo-element `pseudo`, whose box is in the box standing for element `top` (or
   its pseudo-element `tp`), whose style is `up`: made with each element between them in the flat tree that generates
   no box (`display: contents`, a details' ::details-content among them), from the top down, `up` and each one made
   being the next's first-line parent (`first_line`: on a first line a ::first-line styles) or its parent (inside an
   atomic inline restyled for that line, line_twin()). */
static GLAY_Result style_through(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, GLAY_Node top, GLAY_Pseudo tp,
    const GMARK_CSS_Computed_Style * up, bool first_line, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * held = NULL;
  GLAY_Node done = top;
  GLAY_Pseudo donep = tp;
  GLAY_Result r;
  *out = NULL;
  while (pseudo == GLAY_PSEUDO_NONE) {
    GLAY_Node e = node, above = node;
    GLAY_Pseudo ep = GLAY_PSEUDO_NONE, ap = GLAY_PSEUDO_NONE;
    while ((above = flat_parent(c, above, &ap)) != NULL && !(above == done && ap == donep)) {
      e = above;
      ep = ap;
    }
    if ((e == node && ep == GLAY_PSEUDO_NONE) || !above) {
      break; /* none left between (or `top` is not above it, which only an element of the box itself is) */
    }
    {
      GMARK_CSS_Computed_Style * made = NULL;
      const GMARK_CSS_Computed_Style * from = held ? held : up;
      if ((r = parented_style(c, e, ep, first_line ? NULL : from, first_line ? from : NULL, &made, error)) != GLAY_OK) {
        gmark_css_computed_free(held);
        return r;
      }
      gmark_css_computed_free(held);
      held = made;
      done = e;
      donep = ep;
    }
  }
  {
    const GMARK_CSS_Computed_Style * from = held ? held : up;
    r = parented_style(c, node, pseudo, first_line ? NULL : from, first_line ? from : NULL, out, error);
  }
  gmark_css_computed_free(held);
  return r;
}

/* The styles of what is on the first formatted line of block container `b`, whose ::first-line is `fls`, that line being
   in block container `a` (`b` or a block it reaches it through), as box generation keeps them for the first line's
   paragraph (inline.c): CSS Pseudo 4, 2.4, every inherited property but `writing-mode`, `direction` and
   `text-orientation` inherited from the ::first-line, each box's own declarations winning over it. From the top down:
   `a`'s style there (its root inline box's, which the line's content inherits from) is the ::first-line, made with
   `a` as its parent. CSS Pseudo 4, 2.3: the line's inline-level contents, "including its root inline box fragment",
   are nested within the innermost ::first-line, and the ::first-lines are nested inside `a` (the fictional tag
   sequence there: `<P><DIV::first-line><P::first-line>`), so what the ::first-line does not set is inherited from `a`
   and what it sets wins over what `a` and the blocks between set (where several blocks' ::first-lines are on the line,
   they nest outermost first, first_line_nested()). Then each inline-level box in `a`'s inline content is made with its parent's. An
   anonymous box and a text run share their parent's; a `display: contents` element between a box and the box it is in
   has its own made on the way (it generates no box, but what is in it inherits from it, style_through()); a ::first-letter is made from
   the box it is in, both ways; a marker and an atomic inline keep their own (an atomic inline's content inherits from its
   style on the line through a twin of its subtree, line_twin()). The paragraph of the first line is
   made in these styles for the whole of `a`'s content, of which it keeps the first line. Without the styled tree's
   style_with_parents (`parents` false) `a`'s is `fls` itself, which first_line_check() has found to be that style, and
   only a text run and an anonymous box take it from there: an element's box on the line is refused. Where more than one
   block's ::first-line is on the line, `nested` is the innermost's as first_line_nested() made it, which `a` takes (a new
   reference, given up here). */
static GLAY_Result first_line_styles(GLAY_Context * c, const GLAY_Box * b, const GLAY_Box * a, const GMARK_CSS_Computed_Style * fls,
    bool parents, GMARK_CSS_Computed_Style * nested, GLAY_Error * error) {
  GLAY_Result r;
  if (nested) {
    glay__box_set_line_style((GLAY_Box *)glay__mutable(a), nested);
  }
  else if (a == b || !parents) {
    line_style_keep(a, fls);
  }
  else {
    /* An anonymous block inherits all it has that the ::first-line could take from the element it is in. */
    const GLAY_Box * in = a;
    GMARK_CSS_Computed_Style * made = NULL;
    while (glay_box_anonymous(in)) {
      in = glay_box_parent(in);
    }
    if ((r = parented_style(c, glay_box_node(b), line_pseudo_of(glay_box_pseudo(b)), (const GMARK_CSS_Computed_Style *)glay_box_style(in),
             NULL, &made, error)) != GLAY_OK) {
      return r;
    }
    glay__box_set_line_style((GLAY_Box *)glay__mutable(a), made);
  }
  /* The text on the line is set in these styles: each is checked as the text of its box is, where the line changes it
     (the root inline box's for the ::first-line). */
  if ((r = line_check(c, glay_box_node(b), line_pseudo_of(glay_box_pseudo(b)), a, (const GMARK_CSS_Computed_Style *)glay__box_line_style(a),
           error)) != GLAY_OK) {
    return r;
  }
  for (const GLAY_Box * q = glay_box_first_child(a); q;) {
    const GLAY_Box * parent = glay_box_parent(q);
    const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay__box_line_style(parent);
    GMARK_CSS_Computed_Style * made = NULL;
    if (glay__inline_outside_marker(&c->inl, q) || glay__pseudo_marker(glay_box_pseudo(q)) || glay__inline_atomic(&c->inl, q) ||
        !glay__inline_level(&c->inl, q) || !up) {
      q = next_over(q, a);
      continue;
    }
    if (!glay_box_node(q) || glay__inline_text(&c->inl, q) || glay__inline_break(&c->inl, q)) {
      line_style_keep(q, up);
      q = next_in(q, a);
      continue;
    }
    if (!parents) {
      q = next_over(q, a); /* refused (first_line_check()) */
      continue;
    }
    if (glay__pseudo_first_letter(glay_box_pseudo(q))) {
      /* Made from the box it is in, on the line from that box's line style. For a ::first-letter nested in another
         block's, markup's recipe has the outer one's line style as its parent and no first-line parent: the same style,
         as a first-line parent gives all it inherits but `writing-mode`, `direction`, `text-orientation` and the
         custom properties, which the line does not change. */
      r = parented_style(c, glay_box_node(q), glay_box_pseudo(q), (const GMARK_CSS_Computed_Style *)glay_box_style(parent), up,
          &made, error);
    }
    else {
      const GLAY_Box * sb = parent;
      while (sb && !glay_box_node(sb)) {
        sb = glay_box_parent(sb);
      }
      r = style_through(c, glay_box_node(q), glay_box_pseudo(q), style_node(parent), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE, up,
          true, &made, error);
    }
    if (r != GLAY_OK) {
      gmark_css_computed_free(made);
      return r;
    }
    glay__box_set_line_style((GLAY_Box *)glay__mutable(q), made);
    if ((r = line_check(c, glay_box_node(q), glay_box_pseudo(q), q, made, error)) != GLAY_OK) {
      return r;
    }
    q = next_in(q, a);
  }
  return GLAY_OK;
}

/* The style of the root inline box on a first formatted line that the ::first-lines of more than one block are on, `b`
   the outermost of them and `a` the block container the line is in (CSS Pseudo 4, 2.3: "When a first formatted line is
   represented by multiple ::first-line pseudo-elements, they are nested in the same order as their originating
   elements. The inline-level contents of this line-- including its root inline box fragment-- are nested within the
   innermost ::first-line pseudo-element"; its fictional tag sequence puts them inside the innermost block,
   <P><DIV::first-line><P::first-line>). So each is made, outermost first, with that block's style as its parent and
   the one around it as its first-line parent, and the innermost is the root inline box's. `*out` NULL: one or none. */
static GLAY_Result first_line_nested(GLAY_Context * c, const GLAY_Box * b, const GLAY_Box * a, bool parents,
    GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  const GLAY_Box * in = a, * k = b;
  GMARK_CSS_Computed_Style * held = NULL;
  size_t n = 0;
  *out = NULL;
  for (k = b;; k = glay__inline_first_line_child(&c->inl, k)) {
    n += !glay_box_anonymous(k) && glay__inline_first_line_get(&c->inl, k) ? 1 : 0;
    if (k == a) {
      break;
    }
  }
  if (n < 2) {
    return GLAY_OK;
  }
  if (!parents) {
    return refuse(c, glay_box_node(a), line_pseudo_of(glay_box_pseudo(a)),
        "::first-line on the first line of another block's ::first-line (the styled tree has no style_with_parents to "
        "nest them)",
        "-", error);
  }
  while (glay_box_anonymous(in)) {
    in = glay_box_parent(in);
  }
  for (k = b;; k = glay__inline_first_line_child(&c->inl, k)) {
    if (!glay_box_anonymous(k) && glay__inline_first_line_get(&c->inl, k)) {
      GMARK_CSS_Computed_Style * made = NULL;
      GLAY_Result r = parented_style(c, glay_box_node(k), line_pseudo_of(glay_box_pseudo(k)), (const GMARK_CSS_Computed_Style *)glay_box_style(in),
          held, &made, error);
      gmark_css_computed_free(held);
      if (r != GLAY_OK) {
        return r;
      }
      held = made;
    }
    if (k == a) {
      break;
    }
  }
  *out = held;
  return GLAY_OK;
}

/* ---- an atomic inline restyled for a first formatted line ---- */

static GLAY_Result check_boxes(GLAY_Context * c, GLAY_Box * top, bool count, GLAY_Error * error);

/* The style in a twin of the pseudo-element whose content image `o`, a flex or grid item (gen_image_item()), is: the twin of
   the box it is in, `tp`, or, of a `display: contents` one, made from that. */
static GLAY_Result twin_content_style(GLAY_Context * c, const GLAY_Box * o, const GLAY_Box * tp, GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  const GLAY_Box * op = glay_box_parent(o);
  const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay_box_style(tp);
  if (glay__box_replaced(o)->content_style == glay_box_style(op)) {
    *out = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(up));
    return GLAY_OK;
  }
  return style_through(c, glay_box_node(o), glay_box_pseudo(o), style_node(op), glay_box_pseudo(op), up, false, out, error);
}

/* The style of box `o` in an atomic inline's twin (line_twin()), the twin of its parent being `tp`. A box that shares its
   parent's style (an anonymous box, a text run in its element's box) shares the twin's; a text run whose element
   generates no box (`display: contents`) has that element's made on the way. An element's box, or a pseudo-element's,
   is made from the twin of the box it is in (style_through()), and a ::first-letter from the box it is in (CSS Pseudo
   4, 3.1). */
static GLAY_Result twin_style(GLAY_Context * c, const GLAY_Box * o, const GLAY_Box * tp, GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  const GLAY_Box * op = glay_box_parent(o), * sb = op;
  const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay_box_style(tp);
  GLAY_Node node = glay_box_node(o);
  GLAY_Pseudo pseudo = glay_box_pseudo(o);
  *out = NULL;
  if (glay_box_style(o) == glay_box_style(op)) {
    *out = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(up));
    return GLAY_OK;
  }
  if (!node) {
    return fail(error, GLAY_ERR_INTERNAL, "An anonymous box whose style is not its parent's was generated", NULL);
  }
  if (glay__box_replaced(o) && glay__box_replaced(o)->content_style) {
    GMARK_CSS_Computed_Style * of = NULL;
    GLAY_Result r = twin_content_style(c, o, tp, &of, error);
    if (r == GLAY_OK) {
      r = c->tree->anonymous_style(c->tree->user, of, out, error);
      gmark_css_computed_free(of);
    }
    return r;
  }
  while (sb && !glay_box_node(sb)) {
    sb = glay_box_parent(sb);
  }
  if (pseudo == GLAY_PSEUDO_NONE && c->tree->kind(c->tree->user, node) != GLAY_NODE_ELEMENT) {
    node = flat_parent(c, node, &pseudo); /* a text run: its element's */
  }
  if (glay__pseudo_first_letter(pseudo)) {
    return parented_style(c, node, pseudo, up, NULL, out, error);
  }
  return style_through(c, node, pseudo, style_node(op), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE, up, false, out, error);
}

/* What box generation keeps of box `o` besides its style, given to its twin `t`: its text, replaced content, HTML
   rendering, skipping, the parts of a split inline box, and a block's ::first-line, made from the twin's style. */
static GLAY_Result twin_extras(GLAY_Context * c, const GLAY_Box * o, GLAY_Box * t, GLAY_Error * error) {
  size_t n = 0;
  const char * text = glay_box_text(o, &n);
  const GMARK_CSS_Computed_Style * fl = glay__inline_first_line_get(&c->inl, o);
  unsigned parts = glay__inline_part_flags(&c->inl, o);
  GLAY_Result r;
  if (text && (r = glay__box_set_text(t, text, n, error)) != GLAY_OK) {
    return r;
  }
  {
    const void * source = NULL;
    size_t at = 0;
    glay_box_text_source(o, &source, &at);
    glay__box_set_text_source(t, source, at);
  }
  if (glay__box_replaced(o)) {
    GLAY_BoxReplaced rep = *glay__box_replaced(o);
    GMARK_CSS_Computed_Style * of = NULL;
    if (rep.content_style && (r = twin_content_style(c, o, glay_box_parent(t), &of, error)) != GLAY_OK) {
      return r;
    }
    rep.content_style = of;
    if ((r = glay__box_set_replaced(t, &rep, error)) != GLAY_OK) {
      gmark_css_computed_free(of);
      return r;
    }
  }
  glay__box_set_html(t, glay__box_html(o));
  glay__box_set_skip(t, glay__box_skip(o));
  glay__box_set_out_of_flow(t, glay__box_out_of_flow(o));
  if (parts && (r = glay__inline_part_mark(&c->inl, t, parts, error)) != GLAY_OK) {
    return r;
  }
  if (fl) {
    GMARK_CSS_Computed_Style * made = NULL;
    if ((r = parented_style(c, glay_box_node(o), line_pseudo_of(glay_box_pseudo(o)), (const GMARK_CSS_Computed_Style *)glay_box_style(t),
             NULL, &made, error)) != GLAY_OK) {
      return r;
    }
    r = glay__inline_first_line_put(&c->inl, t, made, error);
    gmark_css_computed_free(made);
    return r;
  }
  return GLAY_OK;
}

/* A box made for a twin: `o`'s, in `style` (taken), under `tp`, detached when `detached` (the twin's root). */
static GLAY_Result twin_box(GLAY_Context * c, const GLAY_Box * o, GLAY_Box * tp, GMARK_CSS_Computed_Style * style, bool detached,
    GLAY_Box ** out, GLAY_Error * error) {
  GLAY_BoxInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.node = glay_box_node(o);
  init.pseudo = glay_box_pseudo(o);
  init.anonymous = glay_box_anonymous(o);
  init.mode = glay_box_mode(o);
  init.style = style;
  init.style_version = glay_box_style_version(o);
  init.content_version = glay_box_content_version(o);
  r = detached ? glay__box_tree_append_detached(c->boxes, tp, &init, out, error) : glay_box_tree_append(c->boxes, tp, &init, out, error);
  if (r != GLAY_OK) {
    gmark_css_computed_free(style);
  }
  return r;
}

/* Atomic inline `q` on the first formatted line of its block container, whose ::first-line changes what the line's
   content inherits. CSS Pseudo 4, 2.4: "the fragment of a child that occurs on the first line inherits any standard
   inherited properties ... from the ::first-line pseudo-element", and an atomic inline is one fragment, so all its
   content inherits from its style there (the portion "that does not occur on the first line always inherits from the
   non-pseudo parent"). Which line it is on is known only once its paragraph is laid out, so it gets a twin
   (glay__box_line_twin()): its subtree again, each box in its style on that line, made from the twin of the box it is
   in (twin_style()), which the first line's paragraph lays out in its place (inline.c, block.c); the box itself is
   kept for the other lines. Its own style there is made as an inline box's on the line is (first_line_styles()). An
   atomic inline whose style there is its own in every property the line changes (its own declarations win) needs
   none. The twin's boxes are checked as box generation checks the others' (check_boxes()). */
static GLAY_Result line_twin(GLAY_Context * c, const GLAY_Box * q, GLAY_Error * error) {
  const GLAY_Box * parent = glay_box_parent(q), * sb = parent;
  const GMARK_CSS_Computed_Style * up = (const GMARK_CSS_Computed_Style *)glay__box_line_style(parent);
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS];
  GMARK_CSS_Computed_Style * own = NULL;
  GLAY_Box * t = NULL, * tp;
  const GLAY_Box * o;
  GLAY_Result r;
  while (sb && !glay_box_node(sb)) {
    sb = glay_box_parent(sb);
  }
  if ((r = style_through(c, glay_box_node(q), glay_box_pseudo(q), style_node(parent), sb ? glay_box_pseudo(sb) : GLAY_PSEUDO_NONE, up,
           true, &own, error)) != GLAY_OK) {
    return r;
  }
  if (!glay__inline_first_line_props(&c->inl, own, (const GMARK_CSS_Computed_Style *)glay_box_style(q), ids)) {
    gmark_css_computed_free(own);
    return GLAY_OK;
  }
  if ((r = twin_box(c, q, (GLAY_Box *)glay__mutable(parent), own, true, &t, error)) != GLAY_OK) {
    return r;
  }
  glay__box_set_line_twin((GLAY_Box *)glay__mutable(q), t); /* released with the box tree from here (free_boxes()) */
  if (glay__box_atomic_letter(q)) {
    glay__box_set_atomic_letter(t); /* the letter on the first line: placed and sized as the box it stands in for */
  }
  if ((r = twin_extras(c, q, t, error)) != GLAY_OK ||
      (r = line_check(c, glay_box_node(q), glay_box_pseudo(q), q, (const GMARK_CSS_Computed_Style *)glay_box_style(t), error)) != GLAY_OK) {
    return r;
  }
  /* Its subtree, in tree order: `tp` is the twin of `o`'s parent. */
  for (o = glay_box_first_child(q), tp = t; o;) {
    GMARK_CSS_Computed_Style * style = NULL;
    GLAY_Box * n = NULL;
    if ((r = twin_style(c, o, tp, &style, error)) != GLAY_OK || (r = twin_box(c, o, tp, style, false, &n, error)) != GLAY_OK ||
        (r = twin_extras(c, o, n, error)) != GLAY_OK ||
        (glay_box_style(n) != glay_box_style(tp) &&
            (r = line_check(c, glay_box_node(o), glay_box_pseudo(o), o, (const GMARK_CSS_Computed_Style *)glay_box_style(n), error)) !=
                GLAY_OK)) {
      return r; /* `style`, made, is the box's or released (twin_box()) */
    }
    if (glay_box_first_child(o)) {
      tp = n;
      o = glay_box_first_child(o);
      continue;
    }
    while (o && !glay_box_next_sibling(o)) {
      o = glay_box_parent(o);
      if (o == q) {
        o = NULL;
        break;
      }
      tp = glay_box_parent(tp);
    }
    o = o ? glay_box_next_sibling(o) : NULL;
  }
  return check_boxes(c, t, false, error);
}

/* The twins of the atomic inlines in the inline content of block container `a`, whose first formatted line a
   ::first-line styles (line_twin()). */
static GLAY_Result line_twins(GLAY_Context * c, const GLAY_Box * a, GLAY_Error * error) {
  for (const GLAY_Box * q = glay_box_first_child(a); q;
       q = glay__inline_atomic(&c->inl, q) || glay__inline_outside_marker(&c->inl, q) ? next_over(q, a) : next_in(q, a)) {
    GLAY_Result r;
    if (glay__inline_atomic(&c->inl, q) && !glay__inline_outside_marker(&c->inl, q) && !glay__pseudo_marker(glay_box_pseudo(q)) &&
        (r = line_twin(c, q, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether the first formatted line of block `b` is an ancestor's too, whose ::first-line was kept: that block's check
   makes the line (first_line_check()). */
static bool first_line_of_ancestor(GLAY_Context * c, const GLAY_Box * b) {
  for (const GLAY_Box * k = b, * up = glay_box_parent(b); up; k = up, up = glay_box_parent(up)) {
    if (glay__inline_first_line_child(&c->inl, up) != k) {
      return false;
    }
    if (!glay_box_anonymous(up) && glay__inline_first_line_get(&c->inl, up)) {
      return true;
    }
  }
  return false;
}

/* What a ::first-line kept for the layout cannot style, found once the boxes are known (CSS Pseudo 4, 2.3 and 2.4):
   a block on the line in another font, and on the line an atomic inline or a box that sets what it sets. A block whose first formatted line is an ancestor's is
   checked with that ancestor's, the outermost, which nests every ::first-line on the line (first_line_nested()). */
static GLAY_Result first_line_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * fls = glay__inline_first_line_get(&c->inl, b);
  const GMARK_CSS_Computed_Style * x = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS], other[GLAY_FIRST_LINE_PROPS];
  GMARK_CSS_Computed_Style * nested = NULL;
  const GLAY_Box * a = b, * k;
  bool parents = glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS);
  size_t d;
  GLAY_Result r;
  if (!fls || first_line_of_ancestor(c, b)) {
    return GLAY_OK;
  }
  d = glay__inline_first_line_props(&c->inl, fls, x, ids);
  if (!parents) {
    /* Only the styled tree can make a box's style on the line: without it a change of paint alone leaves the boxes their own,
       and refuses nothing. */
    size_t kept = 0;
    for (size_t i = 0; i < d; i++) {
      if (ids[i] != c->inl.p.color && ids[i] != c->inl.p.text_shadow) {
        ids[kept++] = ids[i];
      }
    }
    d = kept;
  }
  while ((k = glay__inline_first_line_child(&c->inl, a)) != NULL) {
    /* The line's style is the ::first-line made with the innermost block as its parent (first_line_styles()), with
       the styled tree's style_with_parents. Without it the ::first-line as its element has it stands, which is that
       style where the block has what the ::first-line does not change as the element has it. */
    if (!glay_box_anonymous(k) && d && !parents) {
      size_t n = glay__inline_first_line_props(&c->inl, (const GMARK_CSS_Computed_Style *)glay_box_style(k), x, other);
      bool differs = false;
      for (size_t i = 0; i < n && !differs; i++) {
        differs = true;
        for (size_t j = 0; j < d; j++) {
          differs = differs && other[i] != ids[j];
        }
      }
      if (differs && (r = refuse(c, glay_box_node(k), GLAY_PSEUDO_NONE,
                          "a block on a ::first-line's line whose font, line height or spacing, where the ::first-line does "
                          "not change it, is not the ::first-line element's (the styled tree has no style_with_parents to "
                          "make the line's style there)",
                          "-", error)) != GLAY_OK) {
        return r;
      }
    }
    a = k;
  }
  if (!glay__inline_owner(&c->inl, a)) {
    /* No line: the first in-flow block-level child has no first formatted line, so neither has `b` ("If no such line
       exists, it has no first formatted line", CSS Pseudo 4, 2.3), and a block after that child is not on it. */
    return GLAY_OK;
  }
  if ((r = first_line_nested(c, b, a, parents, &nested, error)) != GLAY_OK) {
    return r;
  }
  if (nested) {
    /* What the nested ::first-lines leave the line, over the block the line is in. */
    const GLAY_Box * in = a;
    while (glay_box_anonymous(in)) {
      in = glay_box_parent(in);
    }
    d = glay__inline_first_line_props(&c->inl, nested, (const GMARK_CSS_Computed_Style *)glay_box_style(in), ids);
  }
  for (const GLAY_Box * q = glay_box_first_child(a); q;
       q = glay__inline_atomic(&c->inl, q) || glay__inline_outside_marker(&c->inl, q) ? next_over(q, a) : next_in(q, a)) {
    if (glay__inline_outside_marker(&c->inl, q) || glay__pseudo_marker(glay_box_pseudo(q))) {
      continue; /* a marker's style is its own (first_line_styles()) */
    }
    if (!d) {
      continue;
    }
    if (glay__inline_atomic(&c->inl, q)) {
      /* Its content inherits from its style on the line (line_twin()). */
      if (!parents && (r = refuse(c, glay_box_node(q), glay_box_pseudo(q),
                           "an atomic inline under a ::first-line that changes what its content inherits (the styled tree has "
                           "no style_with_parents to make its content's style there)",
                           "-", error)) != GLAY_OK) {
        gmark_css_computed_free(nested);
        return r;
      }
      continue;
    }
    if (!parents && glay_box_node(q) && !glay__inline_text(&c->inl, q) && !glay__inline_break(&c->inl, q) &&
        (r = refuse(c, glay_box_node(q), glay_box_pseudo(q),
             "an inline box on the line of a ::first-line that changes its font, line height or spacing (the styled tree "
             "has no style_with_parents to make its style there)",
             "-", error)) != GLAY_OK) {
      gmark_css_computed_free(nested);
      return r;
    }
  }
  if (!d) {
    gmark_css_computed_free(nested);
    return GLAY_OK;
  }
  if ((r = first_line_styles(c, b, a, fls, parents, nested, error)) != GLAY_OK) {
    return r;
  }
  if (parents && c->twin_count == c->twin_cap) {
    size_t cap = c->twin_cap ? c->twin_cap * 2 : 8;
    const GLAY_Box ** grown = (const GLAY_Box **)c->a->realloc_fn(c->a->ctx, (void *)c->twin_blocks, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a block whose atomic inlines get line twins", NULL);
    }
    c->twin_blocks = grown;
    c->twin_cap = cap;
  }
  if (parents) {
    c->twin_blocks[c->twin_count++] = a; /* its atomic inlines' twins, once every box is checked (build()) */
  }
  return GLAY_OK;
}

/* `initial-letter` on box `b`. It applies to an inline-level box first-most in its block container
   (glay__inline_initial_applies()), and elsewhere its used value is `normal`, which is no refusal. An inline box, or a
   ::first-letter (whose values letter_ready() checked), is an initial letter whose content, nested ::first-letters
   among it, is its own paragraph (inline.c): its text, the inline boxes, atomic inlines, forced line breaks and ruby in
   it. An atomic inline is an atomic initial
   letter (CSS Inline 3, Initial Letter Layout: its box sized as usual but for its automatic block size, and placed as a
   letter), checked as one and marked for layout (glay__box_atomic_letter()). (A ::marker's `initial-letter` is markup's
   to compute, as the properties CSS Lists 3 lets apply to it, which it is not one of.) */
static GLAY_Result letter_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  InlineRefusal ir;
  if (glay_box_anonymous(b) || !s || !glay__inline_level(&c->inl, b) ||
      glay__inline_text(&c->inl, b) || glay__inline_break(&c->inl, b) || !glay__inline_initial_letter(&c->inl, s) ||
      !glay__inline_initial_applies(&c->inl, b)) {
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = glay_box_node(b);
  ir.pseudo = glay_box_pseudo(b);
  if (glay__inline_atomic(&c->inl, b)) {
    bool built = false;
    GLAY_Result r = glay__inline_check_atomic_letter(&c->inl, b, inline_refuse, &ir, &built, error);
    if (r == GLAY_OK && built) {
      glay__box_set_atomic_letter((GLAY_Box *)glay__mutable(b));
    }
    return r;
  }
  return glay__inline_check_initial_letter(&c->inl, s, inline_refuse, &ir, error);
}

static GLAY_Result build(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_BoxInit init;
  GLAY_Box * icb = NULL, * root_box = NULL;
  GLAY_Node root;
  Made made;
  GLAY_Result r;
  c->inl.feature_values_read = false;
  free_boxes(c);
  c->box_builds++;
  c->cq_boxes = 0;
  if ((r = glay_box_tree_create(c->a, &c->limits, &c->boxes, error)) != GLAY_OK) {
    return r;
  }
  glay__box_tree_set_caching(c->boxes, true);
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->viewport_mode;
  if ((r = glay_box_tree_append(c->boxes, NULL, &init, &icb, error)) != GLAY_OK) {
    return r;
  }
  memset(&c->icb_flow, 0, sizeof c->icb_flow);
  c->root_is_html = false;
  c->body = NULL;
  if ((r = top_read(c, error)) != GLAY_OK) {
    return r;
  }
  root = t->root(t->user);
  if (!root) {
    return GLAY_OK;
  }
  if (t->kind(t->user, root) != GLAY_NODE_ELEMENT) {
    return fail(error, GLAY_ERR_INVALID, "The tree's root is not an element", "root");
  }
  c->viewport_data.embedded = c->embedded;
  if (!c->embedded) {
    /* The viewport's overflow; an embedded root's is its own box's. */
    GMARK_CSS_Computed_Style * vs = NULL;
    if ((r = viewport_source(c, root, &c->viewport_data.source, &vs, error)) != GLAY_OK) {
      return r;
    }
    c->viewport_data.style = vs;
  }
  if (c->mode == GLAY_DOCUMENT_QUIRKS && !c->embedded) {
    /* Quirks Mode Standard 2.2: the document's body element is the first child of the document element that is a
       body element, when the document element is an html element. */
    const char * name = t->html_name(t->user, root);
    c->root_is_html = name && strcmp(name, "html") == 0;
    for (GLAY_Node k = c->root_is_html ? t->first_child(t->user, root) : NULL; k && !c->body; k = t->next_sibling(t->user, k)) {
      if (t->kind(t->user, k) == GLAY_NODE_ELEMENT) {
        const char * kn = t->html_name(t->user, k);
        if (kn && strcmp(kn, "body") == 0) {
          c->body = k;
        }
      }
    }
  }
  if ((r = element(c, root, GLAY_PSEUDO_NONE, NULL, true, c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE, NULL, &made,
           error)) != GLAY_OK) {
    return r;
  }
  if (!made.makes_box) {
    /* The root generates no box: the initial containing block is empty, in its writing mode all the same. */
    GMARK_CSS_Computed_Style * s = NULL;
    uint64_t v = 0;
    if ((r = t->style(t->user, root, GLAY_PSEUDO_NONE, &s, &v, error)) != GLAY_OK) {
      return r;
    }
    r = principal(c, root, s, &c->icb_flow, error);
    gmark_css_computed_free(s);
    return r;
  }
  if ((r = principal(c, root, made.style, &c->icb_flow, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    return r;
  }
  if ((r = append(c, icb, root, GLAY_PSEUDO_NONE, &made, &root_box, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_reset(c->counters, t);
  if ((r = walk(c, root, root_box, &made, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_finish(c->counters, counter_images, c, error)) != GLAY_OK) {
    return r;
  }
  /* Once every text is known: the inline boxes whose edges layout-inline would lose. */
  if ((r = check_boxes(c, root_box, true, error)) != GLAY_OK) {
    return r;
  }
  /* The line twins (line_twin()), made once their originals are checked; what is refused of both is reported once
     (report()), and a twin's own blocks may add more. */
  for (size_t i = 0; i < c->twin_count && r == GLAY_OK; i++) {
    r = line_twins(c, c->twin_blocks[i], error);
  }
  return r;
}

/* The checks box generation makes once every text is known, over box `top` and the boxes in it (the box tree's root's,
   and a line twin's, line_twin()): the inline boxes whose edges layout-inline would lose, and the rest. `count`: count
   the query containers. */
static GLAY_Result check_boxes(GLAY_Context * c, GLAY_Box * top, bool count, GLAY_Error * error) {
  GLAY_Result r;
  for (const GLAY_Box * b = top; b; b = next_in(b, top)) {
    if (count && c->cq && !glay_box_anonymous(b) && cq_box(b) && glay_box_style(b)) {
      GMARK_CSS_Container_Info info;
      if (gmark_css_container_info((const GMARK_CSS_Computed_Style *)glay_box_style(b), &info) == GMARK_CSS_OK &&
          (info.types & CQ_TYPES)) {
        c->cq_boxes++;
      }
    }
    if ((r = letter_check(c, b, error)) != GLAY_OK ||
        (r = first_line_check(c, b, error)) != GLAY_OK || 
        (r = ruby_check(c, b, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether two computed values are the same value: kind, keyword or text, number, unit and parts. */
static bool values_equal(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b) {
  if (!a || !b) {
    return a == b;
  }
  if (a->kind != b->kind || a->number != b->number || a->unit != b->unit || a->child_count != b->child_count ||
      a->text.length != b->text.length || (a->text.length && memcmp(a->text.data, b->text.data, a->text.length) != 0)) {
    return false;
  }
  for (size_t i = 0; i < a->child_count; i++) {
    if (!values_equal(&a->children[i], &b->children[i])) {
      return false;
    }
  }
  return true;
}

static bool flows_equal(const GMARK_CSS_Flow * a, const GMARK_CSS_Flow * b) {
  return a->writing_mode == b->writing_mode && a->direction == b->direction && a->text_orientation == b->text_orientation;
}

/* A restyled element whose boxes are unchanged keeps its box with the new style; anything else rebuilds. */
static GLAY_Result restyle(GLAY_Context * c, GLAY_Node n, bool * rebuild, GLAY_Error * error) {
  GLAY_Box * box = map_get(&c->map, n);
  GLAY_Box * parent;
  const GMARK_CSS_Computed_Style * old;
  const GMARK_CSS_Computed_Style * parent_style;
  const GMARK_CSS_Value * a, * b;
  GMARK_CSS_Flow fo, fn, pflow;
  Made made;
  Place place;
  size_t kept = 0;
  GLAY_Result r;
  if (!box) {
    *rebuild = true; /* an element with no box may now generate one */
    return GLAY_OK;
  }
  if (top_index(c, n)) {
    *rebuild = true; /* its `overlay` decides where its box is, and it has a ::backdrop */
    return GLAY_OK;
  }
  /* ::first-line and ::first-letter: one the element had, or has now, changes boxes it does not own (a first letter's
     box, the kept ::first-line). A details' slot's two need no asking: a slot that can have them is a box among the
     details' children, which rebuilds below as every pseudo-element box there does. */
  if (seen_get(&c->typo, n)) {
    *rebuild = true;
    return GLAY_OK;
  }
  for (int i = 0; i < 2; i++) {
    static const GLAY_Pseudo typo[2] = {GLAY_PSEUDO_FIRST_LINE, GLAY_PSEUDO_FIRST_LETTER};
    GMARK_CSS_Computed_Style * ps = NULL;
    uint64_t pv = 0;
    bool any;
    if ((r = c->tree->style(c->tree->user, n, typo[i], &ps, &pv, error)) != GLAY_OK) {
      return r;
    }
    any = sets_anything(ps);
    gmark_css_computed_free(ps);
    if (any) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  parent = glay_box_parent(box);
  /* Inline content is generated again whole: an inline box, a box in an anonymous block, and a block container with
     inline content (a text run, an inline box or an anonymous block among its children), because what an inline box's
     style decides (its splits, its edges, its text's white space) reaches boxes that are not its own. */
  if (glay_box_mode(box) == &c->inl.inline_mode || glay_box_mode(box) == &c->inl.atomic_mode || glay_box_mode(box) == &c->inl.atomic_flex_mode || glay_box_mode(box) == &c->inl.atomic_grid_mode ||
      (glay_box_anonymous(parent) && glay_box_parent(parent)) || glay__box_replaced(box)) {
    /* A replaced element too: its style decides what its content is (`content`, `appearance`). */
    *rebuild = true;
    return GLAY_OK;
  }
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    if (glay_box_anonymous(k) || glay__inline_level(&c->inl, k)) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  if (glay__box_flex_container(parent) || glay__box_flex_container(box)) {
    /* A flex container's items and their text are generated again whole. (A fieldset's rendered legend needs no rule of
       its own: what makes a legend one or not, its box, its position and its float, rebuilds below for any box.) */
    *rebuild = true;
    return GLAY_OK;
  }
  parent_style = glay_box_anonymous(parent) ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(parent);
  /* The element's refusals are found again: one it had, or one found now, rebuilds, so that the build records each
     where it belongs (an inline formatting context's container is checked only when its inline content is met). */
  for (size_t i = 0; i < c->refusal_count; i++) {
    if (c->refusals[i].node != n) {
      c->refusals[kept++] = c->refusals[i];
    }
  }
  if (kept != c->refusal_count) {
    c->refusal_count = kept;
    *rebuild = true;
    return GLAY_OK;
  }
  if (parent_style && !glay_box_parent(glay_box_parent(parent))) {
    /* A child of the root: if it is the body, its writing mode or direction may be the principal one, which every box
       is checked against, so a change of it rebuilds. */
    GMARK_CSS_Flow now;
    if ((r = principal(c, glay_box_node(parent), parent_style, &now, error)) != GLAY_OK) {
      return r;
    }
    if (!flows_equal(&now, &c->icb_flow)) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  if (parent_style) {
    pflow = box_flow(c, parent);
  }
  place.container = parent_style;
  place.parent = NULL;
  place.block = SIZE_MAX;
  place.shifted = NULL;
  place.ruby = false;
  place.annotation = false;
  place.item = false;
  if ((r = element(c, n, GLAY_PSEUDO_NONE, parent_style ? &pflow : NULL, parent_style == NULL,
           parent_style == NULL ? (c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE)
                                : (n == c->body ? GLAY_FILL_BODY : GLAY_FILL_NONE),
           &place, &made, error)) != GLAY_OK) {
    return r;
  }
  if (!made.makes_box || made.mode != glay_box_mode(box) || c->refusal_count != kept || made.replaced ||
      made.html.align_descendants != GLAY_HTML_ALIGN_NONE || made.html.applicable_align ||
      made.html.vertical_marquee != glay__box_html(box)->vertical_marquee || made.oof != glay__box_out_of_flow(box)) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* Counters: a change of what the element does to them, or of whether it is a list item (which increments list-item
     and has a ::marker), changes generated text anywhere after it, so it rebuilds. */
  {
    const GMARK_CSS_Computed_Style * was = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
    const GMARK_CSS_Property_Id ids[3] = {c->props.counter_reset, c->props.counter_increment, c->props.counter_set};
    GLAY_DisplayRead d;
    bool same = true;
    if ((r = glay__read_display(&c->props, was, &d, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
    for (size_t i = 0; i < 3 && same; i++) {
      same = values_equal(gmark_css_computed_root(was, ids[i]), gmark_css_computed_root(made.style, ids[i]));
    }
    if (!same || d.list_item != made.list_item) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* Overflow: whether the box is a scroll container decides its mode (it establishes an independent formatting
     context); the root's and the body's values decide which element the viewport takes its overflow from, and what it
     takes (CSS Overflow 3, 3.3), which box generation reads (build()). */
  {
    const GMARK_CSS_Computed_Style * was = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
    const GMARK_CSS_Property_Id ids[4] = {c->props.overflow_x, c->props.overflow_y, c->props.scrollbar_width,
        c->props.scrollbar_gutter};
    const GMARK_CSS_Property_Id contain[4] = {c->props.contain, c->props.content_visibility, c->props.container_type,
        c->props.scroll_marker_group};
    bool same = scrolls_here(c, n, was) == scrolls_here(c, n, made.style);
    if (!parent_style || !glay_box_parent(glay_box_parent(parent))) {
      for (size_t i = 0; i < 4 && same; i++) {
        same = values_equal(gmark_css_computed_root(was, ids[i]), gmark_css_computed_root(made.style, ids[i]));
      }
    }
    /* Containment (CSS Containment 2, and `container-type`'s, CSS Conditional 5): the box's mode (independent or not),
       whether its contents are generated, the counters' scopes, and on the html element or the body what propagates. */
    for (size_t i = 0; i < 4 && same; i++) {
      same = values_equal(gmark_css_computed_root(was, contain[i]), gmark_css_computed_root(made.style, contain[i]));
    }
    /* Perspective needs no check: what it decides is refused in inline content (atomic_element()), and a block
       container with inline content was rebuilt above. */
    if (!same) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* Its ::marker, ::before and ::after, found again: a pseudo-element box that is there, or would be now, rebuilds,
     because the style change that reached the element may be one of theirs. A details' ::details-content and default
     summary are among those there (styled from it and its `open` attribute); a slot that makes no box shows its
     contents open or closed alike (`content-visibility` does not apply to `display: contents` or `none`). */
  {
    const GLAY_Box * first = glay_box_first_child(box);
    bool had = false;
    for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
      had = had || glay_box_pseudo(k) != GLAY_PSEUDO_NONE;
    }
    if (!had && made.list_item) {
      GMARK_CSS_Computed_Style * ms = NULL;
      uint64_t mv = 0;
      if ((r = c->tree->style(c->tree->user, n, GLAY_PSEUDO_MARKER, &ms, &mv, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      had = ms && glay__marker_generates(&c->props, ms, made.style);
      gmark_css_computed_free(ms);
    }
    /* (And a details' slot's, which may be `display: contents` or make no box.) */
    GLAY_Node summary = NULL;
    const GLAY_Pseudo asked[4] = {GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE,
        GLAY_PSEUDO_DETAILS_CONTENT_AFTER};
    for (int i = 0; i < (details_of(c, n, &summary) ? 4 : 2) && !had; i++) {
      Made pm;
      GMARK_CSS_Flow own = parent_style ? gmark_css_computed_flow(made.style) : c->icb_flow;
      Place own_place = {made.style, NULL, SIZE_MAX, NULL, false, false, false, false};
      if ((r = element(c, n, asked[i], &own, false, GLAY_FILL_NONE, &own_place, &pm, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      gmark_css_computed_free(pm.style);
      had = pm.makes_box || pm.contents || c->refusal_count != kept;
    }
    /* Its ::scroll-marker, and a scroll container's ::scroll-marker-group and ::scroll-button()s, which are boxes of
       other boxes (CSS Overflow 5). */
    for (int i = -1; i < 5 && !had; i++) {
      Made pm;
      Place own_place = {made.style, NULL, SIZE_MAX, NULL, false, false, false, false};
      GMARK_CSS_Flow own = gmark_css_computed_flow(made.style);
      if (i >= 0 && !scrolls_here(c, n, made.style)) {
        break;
      }
      if ((r = element(c, n, i < 0 ? GLAY_PSEUDO_SCROLL_MARKER : SCROLL_BOXES[i], &own, false, GLAY_FILL_NONE, &own_place,
               &pm, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      gmark_css_computed_free(pm.style);
      had = pm.makes_box || c->refusal_count != kept;
    }
    if (had) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* What box generation read for this element's children: the flow (their writing-mode and, under the root,
     their direction are checked against it, and the root's is the initial containing block's) and
     white-space-collapse (their white space). */
  old = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
  fo = gmark_css_computed_flow(old);
  fn = gmark_css_computed_flow(made.style);
  a = gmark_css_computed_root(old, c->props.white_space_collapse);
  b = gmark_css_computed_root(made.style, c->props.white_space_collapse);
  if (!flows_equal(&fo, &fn) || !a || !b || a->text.length != b->text.length ||
      memcmp(a->text.data, b->text.data, a->text.length) != 0) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* What reaches past its own box: its decorations, which propagate to its inline content, and its text-box-trim, which
     trims a descendant's line. And its `display`, whose change can leave a box of the same mode with other boxes under
     it: `block ruby`, and the root's `ruby`, put an anonymous ruby container around the content. */
  {
    const GMARK_CSS_Property_Id reach[3] = {c->inl.p.text_decoration_line, c->inl.p.text_box_trim, c->props.display};
    for (size_t i = 0; i < 3; i++) {
      if (!values_equal(gmark_css_computed_root(old, reach[i]), gmark_css_computed_root(made.style, reach[i]))) {
        gmark_css_computed_free(made.style);
        *rebuild = true;
        return GLAY_OK;
      }
    }
  }
  /* The effective zoom is the product of the zooms above, which no inherited property shows, and every used length of
     the descendants is multiplied by it (CSS Viewport 1). */
  if (gmark_css_computed_effective_zoom(old) != gmark_css_computed_effective_zoom(made.style)) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* What its descendants inherit and their boxes keep: a font, a line height, text alignment, a quote list. */
  for (size_t i = 0; i < c->inherited_count; i++) {
    if (!values_equal(gmark_css_computed_root(old, c->inherited[i]), gmark_css_computed_root(made.style, c->inherited[i]))) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* What is in a box with position options was allowed options of its own by how many this one had
     (GLAY_Limits::max_position_layouts), and by whether it is one that tries them. */
  if (gmark_css_computed_position_option_count(old) || gmark_css_computed_position_option_count(made.style)) {
    glay__box_cache_drop_down(box);
  }
  gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(old));
  glay__box_set_style(box, made.style, made.version);
  if (style_block_dependent(c, made.style)) {
    glay__box_mark_block_dependent(box);
  }
  glay__box_cache_drop_up(box);
  return GLAY_OK;
}

GLAY_Result glay_context_changed(GLAY_Context * c, const GLAY_Change * changes, size_t count, GLAY_Error * error) {
  size_t styled = 0;
  GLAY_Result r;
  if (!c || (count && !changes)) {
    return fail(error, GLAY_ERR_INVALID, "Reporting changes needs a context and the changes", c ? "changes" : "context");
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = glay_change_check(c->tree, &changes[i], error)) != GLAY_OK) {
      return r;
    }
    if (changes[i].reasons == GLAY_CHANGE_STYLE) {
      styled++;
    }
  }
  if (styled > SIZE_MAX - c->restyled_count) {
    return fail(error, GLAY_ERR_OOM, "Too many restyled elements to keep", NULL);
  }
  if (c->restyled_count + styled > c->restyled_cap) {
    size_t cap = c->restyled_cap ? c->restyled_cap : 16;
    GLAY_Node * grown;
    while (cap < c->restyled_count + styled) {
      cap *= 2;
    }
    grown = (GLAY_Node *)c->a->realloc_fn(c->a->ctx, c->restyled, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping the restyled elements", NULL);
    }
    c->restyled = grown;
    c->restyled_cap = cap;
  }
  for (size_t i = 0; i < count; i++) {
    uint32_t why = changes[i].reasons;
    if (why == GLAY_CHANGE_STYLE) {
      c->restyled[c->restyled_count++] = changes[i].node;
    }
    else if (why != GLAY_CHANGE_ENVIRONMENT) {
      /* Text (white space or not), a child list, replaced content or a size given from outside: the boxes
         are generated again. An environment change drops nothing (the cache compares it). */
      c->rebuild = true;
    }
  }
  return GLAY_OK;
}

/* The boxes, current with the tree: the restyled elements restyled, or the box tree generated again. With container
   queries a generation reads every style again, so the report of reads starts again before it. */
/* Generate the boxes, keeping what box generation asks the view source (view_note()). */
static GLAY_Result build_asking(GLAY_Context * c, GLAY_Error * error) {
  GLAY_Result r;
  c->asked_n = 0;
  c->asking = true;
  c->dpr_read = false;
  c->dpr_built = c->dpr;
  r = build(c, error);
  c->asking = false;
  return r;
}

static GLAY_Result ensure_boxes(GLAY_Context * c, GLAY_Error * error) {
  GLAY_Result r;
  if (c->parented) {
    c->rebuild = true; /* its styles made from given parents have no version to compare (style_with_parents) */
  }
  if (!c->rebuild && c->boxes && top_changed(c)) {
    c->rebuild = true;
  }
  if (!c->rebuild && c->boxes) {
    bool rebuild = false;
    for (size_t i = 0; i < c->restyled_count && !rebuild; i++) {
      if ((r = restyle(c, c->restyled[i], &rebuild, error)) != GLAY_OK) {
        c->rebuild = true;
        c->restyled_count = 0;
        return r;
      }
    }
    c->rebuild = rebuild;
  }
  c->restyled_count = 0;
  if (!c->rebuild && c->boxes) {
    /* Generated text that read a counter style name depends on the definitions too, which no style version follows:
       when they moved, the boxes are generated again (design.md §4). */
    uint64_t was = 0;
    if (glay__counters_styles_read(c->counters, &was)) {
      const GMARK_CSS_Counter_Style * s = NULL;
      uint64_t now = 0;
      if ((r = c->tree->counter_style(c->tree->user, "decimal", 7, 0, &s, &now, error)) != GLAY_OK) {
        c->rebuild = true;
        return r;
      }
      c->rebuild = now != was;
    }
  }
  if (!c->rebuild && c->boxes && c->dpr_read && c->dpr != c->dpr_built) {
    /* A replaced element's natural size under `image-resolution: snap` is of the device pixel ratio. */
    c->rebuild = true;
  }
  if (!c->rebuild && c->boxes && view_changed(c)) {
    /* An element's relevance to the user, or its last remembered size while it skips its contents, decides which boxes
       it has and what its size containment takes (containment_check()): the view source answers otherwise now. */
    c->rebuild = true;
  }
  if (c->boxes && c->inl.url_shape_read) {
    /* A shape's geometry has no version of its own, so a box placed on an `offset-path: url()` is made again. */
    c->rebuild = true;
  }
  c->inl.url_shape_read = false;
  if (!c->rebuild && c->boxes && c->inl.feature_values_read) {
    /* So does text set with the alternates a family's @font-feature-values names (inline.c, alternates_of()): the
       paragraphs kept with the boxes hold the features it selected. */
    const GMARK_CSS_Feature_Values * fv = NULL;
    uint64_t now = 0;
    if ((r = c->tree->feature_values(c->tree->user, "", 0, 0, &fv, &now, error)) != GLAY_OK) {
      c->rebuild = true;
      return r;
    }
    c->rebuild = now != c->inl.feature_values_version;
  }
  if (c->rebuild || !c->boxes) {
    bool restyled = false;
    if (c->cq && (r = c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_RESTART, &restyled, error)) != GLAY_OK) {
      c->rebuild = true;
      return r;
    }
    if ((r = build_asking(c, error)) == GLAY_OK && glay__counters_again(c->counters)) {
      /* Text a ::first-letter was taken from read a reversed counter whose starting value the walk had not reached
         (first_letter_generated()): once more, with those values. */
      if (c->cq && (r = c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_RESTART, &restyled, error)) != GLAY_OK) {
        c->rebuild = true;
        return r;
      }
      r = build_asking(c, error);
    }
    if (r != GLAY_OK) {
      free_boxes(c);
      c->rebuild = true;
      return r;
    }
    c->rebuild = false;
  }
  return GLAY_OK;
}

/* Lay the box tree out in the initial containing block. */
static GLAY_Result lay_out(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_ConstraintSpace space;
  GLAY_LayoutResult * hit;
  GLAY_Box * icb = glay_box_tree_root(c->boxes);
  GLAY_Unit width = c->embedded ? c->embed_width : env->viewport_width;
  GLAY_Unit height = c->embedded ? c->embed_height : env->viewport_height;
  glay_space_init(&space);
  space.flow = c->icb_flow;
  space.environment = env;
  if (gmark_css_flow_axis(&space.flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    space.available_inline.value = width;
    space.available_block.value = height;
  }
  else {
    space.available_inline.value = height;
    space.available_block.value = width;
  }
  space.available_inline.kind = GLAY_SIZE_DEFINITE;
  space.available_block.kind = GLAY_SIZE_DEFINITE;
  space.percent_inline = space.available_inline;
  space.percent_block = space.available_block;
  hit = glay__box_cached(icb);
  if (hit && glay_layout_result_admits(hit, &space)) {
    glay__box_tree_counts(c->boxes)->hits++;
    *out = glay_layout_result_ref(hit);
    return GLAY_OK;
  }
  return glay_layout(icb, &space, &c->limits, c->a, out, error);
}

typedef struct CQAny {
  bool any;
} CQAny;

static bool cq_any_reader(void * user, const GLAY_ContainerRead * read) {
  (void)read;
  ((CQAny *)user)->any = true;
  return false;
}

/* After a layout: the containers' answers it found (`cq_next`) against those its styles read (`cq_now`). `*again` when
   an answer that a style read changed, so the styles must be computed again and the tree laid out again; `*cycle` when
   the answers are back to those before the last (a scroll-state answer that a style it changes changes back: CSS
   Conditional 5, 6.3.1, "Scroll state may cause layout cycles"). The answers are taken in either case. */
static GLAY_Result cq_compare(GLAY_Context * c, const GLAY_LayoutResult * res, const GLAY_Environment * env, bool * again, bool * cycle,
    GLAY_Error * error) {
  CQSnap t;
  size_t i = 0, j = 0;
  GLAY_Result r;
  *again = *cycle = false;
  c->cq_next.n = 0;
  if ((r = cq_collect(c, glay_layout_result_fragment(res), env, &c->cq_next, error)) != GLAY_OK) {
    return r;
  }
  cq_sort(&c->cq_next);
  while (i < c->cq_now.n || j < c->cq_next.n) {
    const CQEntry * a = i < c->cq_now.n ? &c->cq_now.e[i] : NULL;
    const CQEntry * b = j < c->cq_next.n ? &c->cq_next.e[j] : NULL;
    GLAY_Node node;
    GMARK_CSS_Container_Pseudo pseudo;
    uint32_t kinds;
    int order = a && b ? cq_key(a->node, a->pseudo, b->node, b->pseudo) : a ? -1 : 1;
    if (order == 0) {
      node = a->node;
      pseudo = a->pseudo;
      kinds = cq_changed(a, b);
      i++;
      j++;
    }
    else if (order < 0) {
      node = a->node;
      pseudo = a->pseudo;
      kinds = cq_changed(a, NULL);
      i++;
    }
    else {
      node = b->node;
      pseudo = b->pseudo;
      kinds = cq_changed(NULL, b);
      j++;
    }
    if (kinds && !*again) {
      CQAny any = {false};
      if ((r = c->tree->container_reads(c->tree->user, node, pseudo, kinds, cq_any_reader, &any, error)) != GLAY_OK) {
        return r;
      }
      *again = any.any;
    }
  }
  *cycle = *again && c->cq_prev_valid && cq_snaps_equal(&c->cq_next, &c->cq_prev);
  c->cq_prev_valid = true;
  t = c->cq_prev;
  c->cq_prev = c->cq_now;
  c->cq_now = c->cq_next;
  c->cq_next = t;
  return GLAY_OK;
}

typedef struct CQRefusals {
  GLAY_Context * c;
  Seen seen; /* the refusals made, by node: assumed metrics' bits */
  GLAY_Refusal first;
  bool any;
  GLAY_Result status;
  GLAY_Error * error;
} CQRefusals;

/* One refusal found once the layout ended: the strict form fails on the first; the reporting form reports each. */
static bool cq_refuse(CQRefusals * q, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step) {
  GLAY_Refusal rf;
  rf.node = node;
  rf.pseudo = pseudo;
  rf.feature = feature;
  rf.step = step;
  if (!q->any) {
    q->first = rf;
    q->any = true;
  }
  if (q->c->strict) {
    return false;
  }
  if ((q->status = report(q->c, &rf, q->error)) != GLAY_OK) {
    return false;
  }
  return true;
}

static bool cq_refuse_read(void * user, const GLAY_ContainerRead * read) {
  CQRefusals * q = (CQRefusals *)user;
  unsigned had = seen_get(&q->seen, read->element);
  unsigned want = read->assumed & ~had;
  if (!read->element || !want) {
    return true;
  }
  if (!seen_add(q->c->a, &q->seen, read->element, want)) {
    q->status = fail(q->error, GLAY_ERR_OOM, "Out of memory keeping the refusals of container queries", NULL);
    return false;
  }
  /* A size feature answered with a font-relative length whose metric nothing measured (GMARK_CSS_Container_Read's
     `assumed`): refused as the same unit in a value is (metrics_check()), step `-`. */
  for (unsigned bit = 1; bit != 0 && bit <= want; bit <<= 1) {
    if (want & bit) {
      const char * feature = glay_font_metric_feature(bit);
      if (!cq_refuse(q, read->element, GLAY_PSEUDO_NONE, feature ? feature : "a font-relative unit without the font's metric", "-")) {
        return false;
      }
    }
  }
  return true;
}

/* The refusals container queries make once the answers stand: an assumed metric behind a query's answer, and `cycle`, a
   scroll-state answer that flips with the styles it decides. */
static GLAY_Result cq_refusals(GLAY_Context * c, bool cycle, GLAY_Error * error) {
  CQRefusals q;
  GLAY_Result r = GLAY_OK;
  memset(&q, 0, sizeof q);
  q.c = c;
  q.status = GLAY_OK;
  q.error = error;
  for (size_t i = 0; i < c->cq_now.n; i++) {
    const CQEntry * e = &c->cq_now.e[i];
    uint32_t changed = cycle ? cq_changed(e, cq_find(&c->cq_prev, e->node, e->pseudo)) : 0;
    if (changed &&
        !cq_refuse(&q, e->node, e->pseudo == GMARK_CSS_CONTAINER_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT : GLAY_PSEUDO_NONE,
            changed & GMARK_CSS_CONTAINER_READ_ANCHORED && !(changed & GMARK_CSS_CONTAINER_READ_SCROLL_STATE)
                ? "an anchored query whose answer changes the position option it reads (a layout cycle)"
                : "a scroll-state query whose answer changes the scroll state it reads (a layout cycle)",
            "-")) {
      break;
    }
  }
  if (!(c->strict && q.any) &&
      (r = c->tree->container_reads(c->tree->user, NULL, GMARK_CSS_CONTAINER_NO_PSEUDO, GMARK_CSS_CONTAINER_READ_ALL, cq_refuse_read,
           &q, error)) == GLAY_OK) {
    r = q.status;
  }
  seen_clear(c->a, &q.seen);
  if (r == GLAY_OK && c->strict && q.any) {
    r = fail_refused(error, q.first.node, q.first.feature);
  }
  return r;
}

/* The last remembered sizes the layout gives the caller (CSS Sizing 4, 5.2.2): "if an element has a
   contain-intrinsic-size: auto keyword in contain-intrinsic-size property ... but does not have size containment, record
   the current inner dimensions of its principal box". The elements whose box layout keeps an inner (content) box: a
   block container's, an atomic inline's, a replaced element's; an inline box's is no inner box any containment uses
   (size containment does not apply to one, CSS Containment 2, 3.2), so it records nothing. Physical, in CSS px. */
static GLAY_Result remember_size(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Error * error) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && !glay_box_anonymous(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE && glay_box_node(b) && glay_box_style(b) &&
      !glay__box_skip(b)->skipping) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    GLAY_Containment k;
    GLAY_LogicalRect content;
    bool any = false;
    glay__containment_read(&c->props, style, &k);
    for (int w = 0; w < 2 && !k.size; w++) {
      GLAY_Unit ignored;
      bool remembered = false, clamped = false;
      GLAY_Result r = glay__contain_intrinsic(&c->props, style, w == 0, &ignored, &remembered, &clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
      any = any || remembered;
    }
    if (any && glay__fragment_content(f, &content) &&
        (c->remember_n == 0 || c->remember[c->remember_n - 1].element != glay_box_node(b))) {
      const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
      bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
      GLAY_RememberedSize * e;
      if (c->remember_n == c->remember_cap) {
        size_t cap = c->remember_cap ? c->remember_cap * 2 : 16;
        GLAY_RememberedSize * grown = (GLAY_RememberedSize *)c->a->realloc_fn(c->a->ctx, c->remember, cap * sizeof *grown);
        if (!grown) {
          return fail(error, GLAY_ERR_OOM, "Out of memory keeping the last remembered sizes", NULL);
        }
        c->remember = grown;
        c->remember_cap = cap;
      }
      e = &c->remember[c->remember_n++];
      e->element = glay_box_node(b);
      e->width = horizontal ? content.size.inline_size : content.size.block_size;
      e->height = horizontal ? content.size.block_size : content.size.inline_size;
    }
  }
  return GLAY_OK;
}

/* remember_size() over the fragments, in preorder. */
static GLAY_Result remember_sizes(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Error * error) {
  FragmentWalk w = {NULL, 0, 0};
  GLAY_Result r = GLAY_OK;
  while (f && (r = remember_size(c, f, error)) == GLAY_OK) {
    if (!walk_children(c->a, &w, f)) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory keeping the last remembered sizes", NULL);
      break;
    }
    f = w.n ? w.items[--w.n] : NULL;
  }
  c->a->free_fn(c->a->ctx, w.items);
  return r;
}

/* The refusal's feature for one bit of GMARK_CSS_Assumed_Metric behind a media query; NULL for none of them. */
static const char * media_feature(uint32_t bit) {
  /* By bit, in GMARK_CSS_Assumed_Metric's order. */
  static const char * const features[] = {
      "a media query with ex units without the initial font's metric",
      "a media query with ch units without the initial font's metric",
      "a media query with cap units without the initial font's metric",
      "a media query with ic units without the initial font's metric",
      "a media query with lh units without the initial font's metric",
      "a media query with rex units without the initial font's metric",
      "a media query with rch units without the initial font's metric",
      "a media query with rcap units without the initial font's metric",
      "a media query with ric units without the initial font's metric",
      "a media query with rlh units without the initial font's metric",
  };
  for (size_t i = 0; i < sizeof features / sizeof features[0]; i++) {
    if (bit == (uint32_t)1 << i) {
      return features[i];
    }
  }
  return NULL;
}

/* The media queries of the tree's rules that rest on a font metric nothing measured (the styled tree's
   `media_assumed`): which rules apply to every element is then a guess, refused at the root element, step `-` (the
   caller's media environment answers the initial font's metrics). Each bit in `*bits`. */
static GLAY_Result media_assumed(GLAY_Context * c, uint32_t * bits, GLAY_Error * error) {
  *bits = 0;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_MEDIA_ASSUMED)) {
    return GLAY_OK;
  }
  return c->tree->media_assumed(c->tree->user, bits, error);
}

static GLAY_Result media_refusals(GLAY_Context * c, uint32_t bits, GLAY_Error * error) {
  GLAY_Node root = bits ? c->tree->root(c->tree->user) : NULL;
  for (uint32_t bit = 1; bits && bit; bit <<= 1) {
    GLAY_Refusal rf;
    if (!(bits & bit)) {
      continue;
    }
    bits &= ~bit;
    rf.node = root;
    rf.pseudo = GLAY_PSEUDO_NONE;
    rf.feature = media_feature(bit);
    rf.step = "-";
    if (!rf.feature) {
      rf.feature = "a media query with a font-relative unit without the initial font's metric"; /* a mark newer than this build */
    }
    if (c->strict) {
      return fail_refused(error, rf.node, rf.feature);
    }
    GLAY_Result r = report(c, &rf, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The diagnostics the box tree holds and those its layout found, each node once for each code, given to the result; with
   `strict_diagnostics`, the layout fails with the first. */
static GLAY_Result diagnose(GLAY_Context * c, GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Diagnostic * list = NULL;
  size_t n = 0, found = 0, cap = 16;
  GLAY_Node * seen = NULL; /* a table for each code */
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < c->refusal_count; i++) {
    found += c->refusals[i].feature == kMissingMeasure;
  }
  for (size_t i = 0; i < o->refusal_count; i++) {
    found += o->refusals[i].feature == glay__diag_grid_clamped;
  }
  if (!found) {
    return GLAY_OK;
  }
  while (cap < found * 2) {
    cap *= 2;
  }
  list = (GLAY_Diagnostic *)c->a->malloc_fn(c->a->ctx, found * sizeof *list);
  seen = (GLAY_Node *)c->a->calloc_fn(c->a->ctx, 2 * cap, sizeof *seen);
  if (!list || !seen) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory keeping a layout's diagnostics", NULL);
    goto done;
  }
  for (size_t i = 0; i < c->refusal_count + o->refusal_count; i++) {
    const bool laid = i >= c->refusal_count;
    const char * feature = laid ? o->refusals[i - c->refusal_count].feature : c->refusals[i].feature;
    GLAY_Node node;
    GLAY_Node * table = laid ? seen + cap : seen;
    size_t at;
    if (feature != (laid ? glay__diag_grid_clamped : kMissingMeasure)) {
      continue;
    }
    node = laid ? glay_box_node(o->refusals[i - c->refusal_count].box) : c->refusals[i].node;
    for (at = (size_t)(((uintptr_t)node >> 4) * 2654435761u) & (cap - 1); table[at] && table[at] != node;
        at = (at + 1) & (cap - 1)) {
    }
    if (table[at]) {
      continue;
    }
    table[at] = node;
    list[n].code = laid ? GLAY_DIAG_GRID_CLAMPED : GLAY_DIAG_MISSING_MEASURE;
    list[n].node = node;
    n++;
  }
  if (c->strict_diagnostics) {
    const bool clamped = list[0].code == GLAY_DIAG_GRID_CLAMPED;
    r = fail(error, GLAY_ERR_INVALID, clamped ? "A grid is larger than the furthest supported line" : "A replaced element has no measurement",
        clamped ? "grid" : "replaced");
    if (error) {
      error->node = list[0].node;
    }
  }
  else if (!glay__layout_result_diagnose(res, list, n)) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory keeping a layout's diagnostics", NULL);
  }
done:
  c->a->free_fn(c->a->ctx, list);
  c->a->free_fn(c->a->ctx, seen);
  return r;
}

/* The option each box with position options is laid out with, for the caller to record. */
static GLAY_Result list_choices(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_Box * top = glay_box_tree_root(c->boxes);
  for (const GLAY_Box * first = top; first; first = glay_box_next_sibling(first)) {
    for (const GLAY_Box * b = first; b;) {
      const GLAY_PositionState * st = glay__box_position_state(b);
      const GLAY_Box * next = glay_box_first_child(b);
      if (st->has_options && st->placed) {
        if (c->choice_count == c->choice_capacity) {
          size_t capacity = c->choice_capacity ? c->choice_capacity * 2 : 8;
          GLAY_PositionChoice * grown =
              (GLAY_PositionChoice *)c->a->realloc_fn(c->a->ctx, c->choices, capacity * sizeof *grown);
          if (!grown) {
            return fail(error, GLAY_ERR_OOM, "Out of memory listing position options", NULL);
          }
          c->choices = grown;
          c->choice_capacity = capacity;
        }
        GLAY_PositionChoice * o = &c->choices[c->choice_count++];
        memset(o, 0, sizeof *o);
        o->element = glay_box_node(b);
        o->pseudo = glay_box_pseudo(b);
        o->option = st->option;
        o->containing_flow = st->containing_flow;
      }
      while (!next && b != first) {
        next = glay_box_next_sibling(b);
        b = glay_box_parent(b);
      }
      b = next;
    }
  }
  return GLAY_OK;
}

/* A layout of the tree: in the viewport, or with `block` in a fixed containing block. */
static GLAY_Result layout_context(GLAY_Context * c, const GLAY_ContainingBlock * block, const GLAY_Environment * env,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_LayoutResult * res = NULL;
  bool cycle = false;
  uint32_t media = 0;
  GLAY_Result r;
  if (!c || !env || !out) {
    return fail(error, GLAY_ERR_INVALID, "A layout needs a context, an environment and somewhere to put the result",
        !c ? "context" : !env ? "environment" : "out");
  }
  if (glay_unit_cmp(env->viewport_width, glay_unit_zero()) < 0 || glay_unit_cmp(env->viewport_height, glay_unit_zero()) < 0) {
    return fail(error, GLAY_ERR_INVALID, "The viewport's size is negative", "environment");
  }
  if ((block != NULL) != c->embedded) {
    /* The other kind of root: its box tree is another one. */
    c->embedded = block != NULL;
    c->rebuild = true;
  }
  if (block) {
    c->embed_width = block->width;
    c->embed_height = block->height;
  }
  c->view = env->view;
  c->dpr = glay__device_pixel_ratio(env);
  c->inl.dpr = c->dpr;
  c->remember_n = 0;
  c->scrolls.count = 0;
  c->choice_count = 0;
  if (c->cq) {
    bool restyled = false;
    if ((r = c->tree->containers(c->tree->user, &c->cq_source, 0, &restyled, error)) != GLAY_OK) {
      return r;
    }
    c->rebuild = c->rebuild || restyled;
    c->cq_prev_valid = false;
  }
  if ((r = media_assumed(c, &media, error)) != GLAY_OK || (c->strict && (r = media_refusals(c, media, error)) != GLAY_OK)) {
    return r;
  }
  /* Container queries (CSS Conditional 5; design.md §12): a container's box is laid out before the styles inside it are
     final, so the layout is done again, with the answers it found, until no answer a style read changes. A container's
     size does not depend on what is inside it (the containment `container-type` gives), so a chain of nested containers
     settles in as many layouts as it is deep; a scroll-state answer can flip with the styles it decides, which ends the
     loop as a refusal. The count is bounded by `max_restarts` (GLAY_Limits): past it the layout fails, never loops. */
  /* Anchor positioning: a box laid out before what its anchors have scrolled by is known is laid out again with it,
     once (CSS Anchor Positioning 1, "anchor recalculation point"). */
  bool placed_again = false;
  if (c->boxes && (glay__box_tree_anchor_users(c->boxes) || glay__box_tree_option_users(c->boxes)) &&
      (r = glay__anchor_restart(env->view, glay_box_tree_root(c->boxes), error)) != GLAY_OK) {
    return r;
  }
  for (uint64_t pass = 0;;) {
    bool again = false;
    if ((r = ensure_boxes(c, error)) != GLAY_OK) {
      return r;
    }
    if (c->strict && first_refusal(c) && (!c->cq || (c->cq_boxes == 0 && c->cq_now.n == 0))) {
      /* No container's box decides a style: the styles are final, and so is the first refusal. */
      r = fail_refused(error, first_refusal(c)->node, first_refusal(c)->feature);
      free_boxes(c);
      c->rebuild = true;
      return r;
    }
    if ((r = lay_out(c, env, &res, error)) != GLAY_OK) {
      return r;
    }
    if (c->boxes && glay__box_tree_anchor_users(c->boxes)) {
      bool moved = false;
      if ((r = glay__anchor_reconcile(c->a, &c->props, env->view, glay_layout_result_fragment(res), !placed_again, &moved, NULL,
               c->limits.max_restarts, error)) != GLAY_OK) {
        glay_layout_result_unref(res);
        return r;
      }
      if (moved && !placed_again) {
        placed_again = true;
        glay_layout_result_unref(res);
        res = NULL;
        continue;
      }
    }
    if (!c->cq || (c->cq_boxes == 0 && c->cq_now.n == 0)) {
      break;
    }
    if ((r = cq_compare(c, res, env, &again, &cycle, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
    if (!again || cycle) {
      break;
    }
    if (pass >= c->limits.max_restarts) {
      glay_layout_result_unref(res);
      return fail(error, GLAY_ERR_LIMIT, "Container queries did not settle within the restart limit", "max_restarts");
    }
    glay_layout_result_unref(res);
    res = NULL;
    {
      bool restyled = false;
      if ((r = c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_CHANGED, &restyled, error)) != GLAY_OK) {
        return r;
      }
    }
    c->cq_passes++;
    c->rebuild = true;
    placed_again = false;
    pass++;
  }
  if (c->strict && first_refusal(c)) {
    glay_layout_result_unref(res);
    r = fail_refused(error, first_refusal(c)->node, first_refusal(c)->feature);
    free_boxes(c);
    c->rebuild = true;
    return r;
  }
  if (c->strict && c->cq) {
    if ((r = cq_refusals(c, cycle, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
  }
  /* Each refusal once in this layout (report()), whichever sites found it. */
  if (c->reported_count) {
    memset(c->reported, 0, c->reported_cap * sizeof *c->reported);
    c->reported_count = 0;
  }
  for (size_t i = 0; i < c->refusal_count; i++) {
    if (c->refusals[i].feature != kMissingMeasure && (r = report(c, &c->refusals[i], error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
  }
  if ((r = diagnose(c, res, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    return r;
  }
  if (!c->strict && (r = media_refusals(c, media, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    return r;
  }
  if (!c->strict && c->cq && (r = cq_refusals(c, cycle, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    return r;
  }
  /* What the layout refused once geometry was known (GLAY_LayoutRefusal): the strict form fails on the first, the
     reporting form reports each, after box generation's. A cached result carries its own. One that box generation, or
     another box of the node (an atomic inline and its line twin, glay__box_line_twin(), the parts of a split inline
     box), found too is reported once (report()). */
  {
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
    for (size_t i = 0; i < o->refusal_count; i++) {
      GLAY_Refusal rf;
      if (o->refusals[i].feature == glay__diag_grid_clamped) {
        continue; /* diagnose() */
      }
      if (c->strict) {
        GLAY_Result refused = fail_refused(error, glay_box_node(o->refusals[i].box), o->refusals[i].feature);
        glay_layout_result_unref(res);
        return refused;
      }
      rf.node = glay_box_node(o->refusals[i].box);
      rf.pseudo = glay_box_pseudo(o->refusals[i].box);
      rf.feature = o->refusals[i].feature;
      rf.step = o->refusals[i].step;
      if ((r = report(c, &rf, error)) != GLAY_OK) {
        glay_layout_result_unref(res);
        return r;
      }
    }
  }
  if ((r = remember_sizes(c, glay_layout_result_fragment(res), error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    c->remember_n = 0;
    return r;
  }
  if (c->boxes && glay__box_tree_anchor_users(c->boxes)) {
    bool moved = false;
    if ((r = glay__anchor_reconcile(c->a, &c->props, env->view, glay_layout_result_fragment(res), false, &moved, &c->scrolls,
             c->limits.max_restarts, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      c->remember_n = 0;
      c->scrolls.count = 0;
      return r;
    }
  }
  if (c->boxes && glay__box_tree_option_users(c->boxes) && (r = list_choices(c, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    c->remember_n = 0;
    c->scrolls.count = 0;
    c->choice_count = 0;
    return r;
  }
  *out = res;
  return GLAY_OK;
}

/* layout_context(), its error gathered here: what finds the failure's node writes it beside what the failure's own site
   wrote, which needs the node to start as none whatever the caller's struct holds. */
static GLAY_Result context_layout(GLAY_Context * c, const GLAY_ContainingBlock * block, const GLAY_Environment * env,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_Error found;
  glay__error_set(&found, GLAY_OK, NULL, NULL);
  GLAY_Result r = layout_context(c, block, env, out, &found);
  if (r != GLAY_OK && error) {
    *error = found;
  }
  return r;
}

GLAY_Result glay_context_layout(GLAY_Context * context, const GLAY_Environment * environment, GLAY_LayoutResult ** out,
    GLAY_Error * error) {
  return context_layout(context, NULL, environment, out, error);
}

GLAY_Result glay_context_layout_embedded(GLAY_Context * context, const GLAY_ContainingBlock * block,
    const GLAY_Environment * environment, GLAY_LayoutResult ** out, GLAY_Error * error) {
  if (!block) {
    return fail(error, GLAY_ERR_INVALID, "An embedded layout needs a containing block", "block");
  }
  if (glay_unit_cmp(block->width, glay_unit_zero()) < 0 || glay_unit_cmp(block->height, glay_unit_zero()) < 0) {
    return fail(error, GLAY_ERR_INVALID, "The containing block's size is negative", "block");
  }
  return context_layout(context, block, environment, out, error);
}

GLAY_Result glay_context_paint_list(const GLAY_Context * context, const GLAY_LayoutResult * result, GLAY_PaintList ** out,
    GLAY_Error * error) {
  GLAY_PaintEnv env;
  if (out) {
    *out = NULL;
  }
  if (!context || !result || !out) {
    return fail(error, GLAY_ERR_INVALID, "A paint list needs a context, its layout result and somewhere to go",
        !context ? "context" : !result ? "result" : "out");
  }
  memset(&env, 0, sizeof env);
  env.props = &context->props;
  env.inl = &context->inl;
  env.viewport_mode = &context->viewport_mode;
  env.root_box = context->boxes ? glay_box_tree_root(context->boxes) : NULL;
  env.a = context->a;
  env.limits = &context->limits;
  return glay__paint_list_make(&env, result, out, error);
}

void glay__context_view(const GLAY_Context * c, GLAY_ContextView * out) {
  memset(out, 0, sizeof *out);
  out->tree = c->tree;
  out->registry = c->registry;
  out->props = &c->props;
  out->boxes = c->boxes;
  out->inline_mode = &c->inl.inline_mode;
  out->text_mode = &c->inl.text_mode;
  out->break_mode = &c->inl.break_mode;
  out->refusals = c->refusals;
  out->refusal_count = c->refusal_count;
  out->diagnostic = kMissingMeasure;
}

const GLAY_RememberedScroll * glay_context_remembered_scrolls(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->scrolls.count : 0;
  }
  return c && c->scrolls.count ? c->scrolls.items : NULL;
}

const GLAY_PositionChoice * glay_context_position_choices(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->choice_count : 0;
  }
  return c && c->choice_count ? c->choices : NULL;
}

const GLAY_RememberedSize * glay_context_remembered_sizes(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->remember_n : 0;
  }
  return c && c->remember_n ? c->remember : NULL;
}
