/*
 * SPDX-License-Identifier: LGPL-3.0-only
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

/* What cssom.c (the object and what it keeps of a layout), cssom_values.c (used values) and cssom_timeline.c
   (timelines) share. */

#ifndef GHOTI_IO_GLAY_SRC_CSSOM_INTERNAL_H
#define GHOTI_IO_GLAY_SRC_CSSOM_INTERNAL_H

#include <ghoti.io/layout/macros.h>
#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "../flow/flow_internal.h"
#include <ghoti.io/layout/cssom.h>
#include <ghoti.io/markup/animation/timeline.h>

#include <stdint.h>

#define GLAY_CSSOM_NONE UINT32_MAX

/* A physical rectangle in the coordinates of the initial containing block, in layout's units as doubles (a deep tree's
   offsets may sum past a unit's range). */
typedef struct GLAY_CSSOMRect {
  double x0, y0, x1, y1;
} GLAY_CSSOMRect;

/* What kind of box an element has, as the values that apply to it see it. */
typedef enum GLAY_CSSOMKind {
  GLAY_CSSOM_BOX,    /* a block-level or atomic inline-level box: a transformable one with a width */
  GLAY_CSSOM_INLINE, /* a non-replaced inline box */
  GLAY_CSSOM_BREAK   /* a forced break's */
} GLAY_CSSOMKind;

/* An element's, or a pseudo-element's, principal box. */
typedef struct GLAY_CSSOMEntry {
  const void * node;
  int pseudo;
  GLAY_CSSOMKind kind;
  const GLAY_Box * box;           /* read only while the snapshot is made */
  bool frame, frameset;           /* a frameset's box or a frame's in one, with a fragment; and a frameset's */
  const GLAY_Fragment * fragment; /* its first; NULL for a box with none */
  GMARK_CSS_Computed_Style * style; /* a reference */
  bool has_margin, has_padding, fixed;
  bool skips; /* it skips its contents */
  const GLAY_Fragment * grid; /* of a table, that of its grid; else NULL */
  uint8_t part; /* what it is to a table: GLAY_TableBoxPart */
  uint8_t insets; /* a bit per side */
  GLAY_Unit margin[4], inset[4], padding[4];
  GLAY_CSSOMRect rect; /* the union of its fragments' border boxes */
  /* The border box of the first of them, and the size of the box: that, and in the block axis what the later ones of a divided box
     add to it. Both are `rect`'s for a box that no fragmentainer divides. */
  double first_width, first_height, width, height;
  uint32_t pieces; /* how many fragments a divided box has, those that repeat it left out; else 1 */
  uint32_t scroller;     /* the nearest scroll container above it */
  uint32_t own_scroller; /* its own, when it is one */
} GLAY_CSSOMEntry;

/* A scroll container. */
typedef struct GLAY_CSSOMScroller {
  const GLAY_Fragment * fragment;
  const void * node; /* for the viewport's, the root element's */
  int pseudo;
  double x, y; /* its border box's origin */
} GLAY_CSSOMScroller;

/* An element, or pseudo-element, in the flat tree, in tree order, with what it says of named timelines. */
typedef struct GLAY_CSSOMRecord {
  const void * node;
  int pseudo;
  uint32_t parent; /* GLAY_CSSOM_NONE for the root */
  uint32_t end;    /* one past the last record of its subtree */
  GMARK_CSS_Computed_Style * style; /* a reference when it defines or scopes a name, else NULL */
  bool contents;                     /* `display: contents` */
} GLAY_CSSOMRecord;

typedef struct GLAY_CSSOMKey {
  const void * node;
  int pseudo;
} GLAY_CSSOMKey;

/* The longhands of the used values and of the timelines, looked up in the layout's registry. */
typedef struct GLAY_CSSOMIds {
  GMARK_CSS_Property_Id value[36];
  GMARK_CSS_Property_Id line_height, font_size, scroll_name, scroll_axis, view_name, view_axis, view_inset, scope;
  GMARK_CSS_Property_Id scroll_padding[4];
} GLAY_CSSOMIds;

/* What is kept of one layout. */
typedef struct GLAY_CSSOMSnapshot {
  GLAY_LayoutResult * result; /* a reference: the fragments read after */
  const GLAY_StyledTree * tree;
  const GMARK_CSS_Registry * registry;
  const GLAY_ViewSource * view;
  GLAY_FlowProps props;
  GLAY_CSSOMIds ids;
  GLAY_CSSOMEntry * entries;
  size_t entry_count, entry_cap;
  uint32_t * table; /* open addressing over the entries: index + 1, 0 empty */
  size_t table_size;
  GLAY_CSSOMScroller * scrollers;
  size_t scroller_count, scroller_cap;
  GLAY_CSSOMRecord * records;
  size_t record_count, record_cap;
  uint32_t * record_table; /* open addressing over the records, as `table` */
  size_t record_table_size;
  uint32_t viewport; /* the viewport's scroller, or GLAY_CSSOM_NONE */
  GLAY_CSSOMKey * refused;
  size_t refused_count, refused_cap;
} GLAY_CSSOMSnapshot;

struct GLAY_CSSOM {
  const GLAY_Allocator * a;
  GMARK_CSSOM_Layout_Interface face; /* what markup copies */
  GMARK_CSSOM_Layout_Interface host;
  uint64_t version; /* of the timelines: moves with every layout and scroll */
  GLAY_CSSOMSnapshot * snapshot; /* NULL with no layout */
};

/* The physical side at the block start of `flow`, or at its block `end`. */
int glay__cssom_block_side(const GMARK_CSS_Flow * flow, bool end);

/* The entry of `node` and `pseudo`, or NULL. */
const GLAY_CSSOMEntry * glay__cssom_entry(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo);

/* A hash of an element or pseudo-element to a slot of a table of `size` (a power of two). */
size_t glay__cssom_slot(const void * node, int pseudo, size_t size);

/* The pseudo-element a selector list names, or -1 for one layout makes no box for. NULL: the element. */
GMARK_CSS_Status glay__cssom_pseudo(const GLAY_CSSOM * cssom, const GMARK_CSS_Selector_List * list, int * out);

/* The style of an element that has no box, from the styled tree (NULL: no such pseudo-element): a reference. */
GMARK_CSS_Status glay__cssom_style(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo,
    GMARK_CSS_Computed_Style ** out);

/* The markup status for a layout result. */
GMARK_CSS_Status glay__cssom_status(GLAY_Result r);

/* The used_value and animation_progress callbacks. */
GMARK_CSS_Status glay__cssom_used_value(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo,
    GMARK_CSS_Property_Id property, bool * applies, GMARK_CSS_Value_Set ** out);
GMARK_CSS_Status glay__cssom_animation_progress(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo,
    const GMARK_CSS_Anim_Effect * effect, GMARK_Anim_Timeline * timeline, bool * known);

/* Whether `element` (or its pseudo-element) is absent from the layout because layout did not build it: refused by
   the reporting form, or in contents a box skips and laid out none of. */
bool glay__cssom_absent_unbuilt(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo);

/* A length in px, within layout's range (design.md §2). */
double glay__cssom_ranged(double px);

/* A computed length-percentage against `basis` (unzoomed px), in unzoomed px. */
GMARK_CSS_Status glay__cssom_length(const GMARK_CSS_Value * value, double basis, double * out);

/* The effective zoom of a style. */
double glay__cssom_zoom(const GMARK_CSS_Computed_Style * style);

/* The names of the used values, in the order of GLAY_CSSOMIds::value. */
extern const char * const glay__cssom_value_names[];
extern const size_t glay__cssom_value_count;

/* Record the flat tree's elements and their timeline names. */
GLAY_Result glay__cssom_records(GLAY_CSSOM * cssom, GLAY_CSSOMSnapshot * s, GLAY_Error * error);

#endif
