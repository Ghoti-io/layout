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
 * The scroll markers, their groups and the scroll buttons of a scroll container (CSS Overflow 5; design.md §12).
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/run.h>

#include "../core/box_table.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "scroll_state.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- scroll markers and scroll buttons (CSS Overflow 5) ---- */

const GLAY_Pseudo glay__gen_scroll_boxes[5] = {GLAY_PSEUDO_SCROLL_MARKER_GROUP, GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START,
    GLAY_PSEUDO_SCROLL_BUTTON_INLINE_START, GLAY_PSEUDO_SCROLL_BUTTON_INLINE_END, GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END};

int glay__gen_group_wanted(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.scroll_marker_group);
  if (!v || glay__is_keyword(v, "none")) {
    return 0;
  }
  return glay__gen_display_has(v, "before") ? 1 : 2;
}

bool glay__gen_scroll_container_made(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo owner, const Made * made) {
  return (owner == GLAY_PSEUDO_NONE || owner == GLAY_PSEUDO_DETAILS_CONTENT) && made->makes_box && !made->replaced &&
      !glay__gen_tabular(made->part) && !(made->inline_level && !made->atomic) && glay__gen_scrolls_here(c, n, made->style);
}

GLAY_Result glay__gen_scroll_boxes_block(GLAY_Context * c, GLAY_Node at, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, const Place * place, bool * mixed,
    GLAY_Error * error) {
  for (int i = glay__gen_group_wanted(c, style) ? 0 : 1; i < 5 && !*mixed; i++) {
    Made m;
    GLAY_Result r = glay__gen_element(c, at, glay__gen_pseudo_of(owner, glay__gen_scroll_boxes[i]), flow, false, GLAY_FILL_NONE, place, &m, error);
    if (r != GLAY_OK) {
      return r;
    }
    *mixed = m.makes_box && !m.inline_level && !m.oof;
    gmark_css_computed_free(m.style);
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_scroll_group(GLAY_Context * c, size_t count, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, bool following, Frame * into, GLAY_Error * error) {
  GLAY_Result r;
  c->group_following = following;
  r = glay__gen_generated_for(c, count, origin, style, glay__gen_pseudo_of(owner, GLAY_PSEUDO_SCROLL_MARKER_GROUP), false, error);
  c->group_following = false;
  if (r == GLAY_OK) {
    into->group = c->made_box;
    into->group_pseudo = glay__gen_pseudo_of(owner, GLAY_PSEUDO_SCROLL_MARKER_GROUP);
    into->group_after = following && c->made_box != NULL;
  }
  return r;
}

GLAY_Result glay__gen_scroll_buttons(GLAY_Context * c, size_t count, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (int i = 1; i < 5 && r == GLAY_OK; i++) {
    r = glay__gen_generated_for(c, count, origin, style, glay__gen_pseudo_of(owner, glay__gen_scroll_boxes[i]), false, error);
  }
  return r;
}

GLAY_Result glay__gen_scroll_group_left(GLAY_Context * c, const Frame * f, GLAY_Error * error) {
  GLAY_GenContent g;
  bool nonempty = false;
  memset(&g, 0, sizeof g);
  g.node = f->node;
  g.pseudo = f->group_pseudo;
  g.originating = f->style;
  g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(f->group);
  g.applies = true;
  g.refuse = glay__gen_content_refuse;
  g.user = c;
  return glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
}

static bool is_box(void * user, GLAY_Box * child) {
  return child == user;
}

/* The anonymous row or cell, as `part` says, that ends `parent`; NULL for none. */
static GLAY_Box * anonymous_last(const GLAY_Box * parent, GLAY_TableBoxPart part) {
  GLAY_Box * last = glay__box_last_child(parent);
  const GLAY_BoxTable * t = last ? glay__box_table(last) : NULL;
  return t && t->part == part && glay_box_anonymous(last) ? last : NULL;
}

GLAY_Result glay__gen_scroll_group_last(GLAY_Context * c, GLAY_Box * group, GLAY_Error * error) {
  GLAY_Box * cell = (GLAY_Box *)glay__mutable(glay_box_parent(group));
  const GLAY_BoxTable * t = glay__box_table(cell);
  GLAY_Box * row, * table, * end, * into;
  GLAY_Result r;
  if (!t || t->part != GLAY_TABLE_BOX_CELL || !glay_box_anonymous(cell)) {
    glay__box_move_to_end(group);
    return GLAY_OK;
  }
  /* A root element that is a table: the group is in the anonymous cell round what was no part of the table where it began.
     As the last child of the root it is in the anonymous cell that ends the table, one made for it where parts of the
     table follow. */
  row = (GLAY_Box *)glay__mutable(glay_box_parent(cell));
  table = (GLAY_Box *)glay__mutable(glay_box_parent(row));
  end = anonymous_last(table, GLAY_TABLE_BOX_ROW);
  if (end == row && glay__box_last_child(row) == cell) {
    glay__box_move_to_end(group);
    return GLAY_OK;
  }
  if (glay_box_first_child(cell) == group && !glay_box_next_sibling(group) && glay_box_first_child(row) == cell &&
      !glay_box_next_sibling(cell) && !end) {
    glay__box_move_to_end(row); /* its row holds nothing else: the row goes */
    return GLAY_OK;
  }
  into = end ? anonymous_last(end, GLAY_TABLE_BOX_CELL) : NULL;
  if (!end && (r = glay__gen_table_anonymous(c, table, GLAY_TABLE_BOX_ROW, &end, error)) != GLAY_OK) {
    return r;
  }
  if (!into && (r = glay__gen_table_anonymous(c, end, GLAY_TABLE_BOX_CELL, &into, error)) != GLAY_OK) {
    return r;
  }
  glay__box_detach_children(cell, is_box, group);
  glay__box_attach(into, group);
  return GLAY_OK;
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

/* The scroll marker `pseudo` of glay__gen_scroll_marker(). */
static GLAY_Result marker_of(GLAY_Context * c, size_t count, size_t below, GLAY_Node origin, GLAY_Pseudo owner, GLAY_Pseudo pseudo,
    const GMARK_CSS_Computed_Style * style, GLAY_Position position, bool top, GLAY_Error * error) {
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
  for (size_t i = below; c->regions.on && i > at + 1; i--) {
    if (c->frames[i - 1].aside == FRAME_FLOW) {
      if (c->regions.flows[c->frames[i - 1].flow].own && i != at + 2) {
        /* The content of fragment boxes is shown where its element is, so what scrolls it scrolls that. The marker is outside the boxes, and
           is made once, with the content of the first. */
        if (c->walked_again) {
          return GLAY_OK;
        }
        continue;
      }
      /* What scrolls it is a scroll container round the region it is shown in, not one round the element. An element with
         no such pseudo-element, as most have none, has nothing to place. */
      const GMARK_CSS_Flow flow = glay__gen_box_flow(c, c->frames[c->frames[below - 1].block].box);
      const Place place = glay__gen_place_of(c, below - 1);
      Made m;
      if ((r = glay__gen_element(c, origin, pseudo, &flow, false, GLAY_FILL_NONE, &place, &m, error)) != GLAY_OK) {
        return r;
      }
      const bool some = m.makes_box || (m.contents && !glay__gen_no_content(c, m.style));
      gmark_css_computed_free(m.style);
      if (!some) {
        return GLAY_OK;
      }
      return glay__gen_refuse(c, origin, pseudo, "a ::scroll-marker in a named flow", "7.Z2b", error);
    }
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
  if ((r = glay__gen_fl_suspend(c, &saved, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__gen_push(c, count, &fr, error)) == GLAY_OK) {
    r = glay__gen_generated_for(c, count + 1, origin, style, pseudo, false, error);
    c->frames[at].group_anon = c->frames[count].anon;
    c->frames[at].group_anon_gen = c->frames[count].anon_gen;
    c->frames[at].group_ifc = c->frames[count].ifc;
    c->frames[at].group_any_inline = c->frames[count].any_inline;
  }
  glay__gen_fl_resume(c, saved);
  return r;
}

GLAY_Result glay__gen_scroll_marker(GLAY_Context * c, size_t count, size_t below, GLAY_Node origin, GLAY_Pseudo owner,
    const GMARK_CSS_Computed_Style * style, GLAY_Position position, bool top, GLAY_Error * error) {
  return marker_of(c, count, below, origin, owner, glay__gen_pseudo_of(owner, GLAY_PSEUDO_SCROLL_MARKER), style, position, top, error);
}

/* ---- the scroll markers of columns (CSS Multi-column 2, "The ::column pseudo-element") ---- */

/* Whether the ::column of container `n` makes columns that may have a marker: none of a `display: none` one does. */
static GLAY_Result column_shown(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo owner, bool * shown, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  GLAY_DisplayRead d;
  GLAY_Result r = glay__gen_style(c, n, glay__gen_pseudo_of(owner, GLAY_PSEUDO_COLUMN), &style, &version, error);
  *shown = true;
  if (r == GLAY_OK && style && (r = glay__read_display(&c->props, style, &d, error)) == GLAY_OK) {
    *shown = d.kind != GLAY_DISPLAY_NONE;
  }
  gmark_css_computed_free(style);
  return r;
}

GLAY_Result glay__gen_column_markers(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  const GLAY_Node n = f->node;
  const GLAY_Pseudo owner = f->pseudo;
  const GMARK_CSS_Computed_Style * style = f->style;
  const GLAY_Box * around = f->box ? glay_box_parent(f->box) : NULL;
  GLAY_FragmentCount * k;
  uint64_t boxes;
  bool shown = false;
  GLAY_Result r;
  if (!around || glay__multicol_flow(around) != f->box) {
    return GLAY_OK;
  }
  if ((r = column_shown(c, n, owner, &shown, error)) != GLAY_OK || !shown) {
    return r;
  }
  k = glay__gen_count_at(&c->marks[owner != GLAY_PSEUDO_NONE], n, GLAY_PSEUDO_NONE);
  boxes = k && k->node ? k->boxes : 1;
  for (uint64_t i = 0; i < boxes; i++) {
    c->made_box = NULL;
    c->marker_states = glay__scroll_column_states(c, n, glay__gen_pseudo_of(owner, GLAY_PSEUDO_COLUMN_SCROLL_MARKER), (uint32_t)i);
    r = marker_of(c, count, count, n, owner, glay__gen_pseudo_of(owner, GLAY_PSEUDO_COLUMN_SCROLL_MARKER), style, GLAY_POSITION_STATIC,
        false, error);
    c->marker_states = 0;
    if (r != GLAY_OK) {
      return r;
    }
    if (!c->made_box) {
      return GLAY_OK; /* it has no `content`, or there is no group for it */
    }
  }
  if (!(k = glay__gen_count_of(c->a, &c->marks[owner != GLAY_PSEUDO_NONE], n, GLAY_PSEUDO_NONE))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory counting columns", NULL);
  }
  k->many = 1;
  c->marked = true;
  return GLAY_OK;
}

void glay__gen_column_markers_begin(GLAY_Context * c) {
  for (int s = 0; c->marked && s < 2; s++) {
    for (size_t i = 0; i < c->marks[s].cap; i++) {
      c->marks[s].counts[i].many = 0;
    }
  }
  c->marked = false;
}

/* Count the fragment `f`, if it is a column of a container with markers. */
static void column_count(GLAY_Context * c, const GLAY_Fragment * f) {
  const GLAY_Box * b = glay_fragment_box(f), * around = b ? glay_box_parent(b) : NULL;
  GLAY_FragmentCount * k;
  if (!around || glay__multicol_flow(around) != b) {
    return;
  }
  k = glay__gen_count_at(&c->marks[glay_box_pseudo(around) == GLAY_PSEUDO_DETAILS_CONTENT], glay_box_node(around), GLAY_PSEUDO_NONE);
  if (k && k->node) {
    k->few++;
  }
}

GLAY_Result glay__gen_column_markers_judge(GLAY_Context * c, const GLAY_Fragment * root, bool grow, bool * again, GLAY_Error * error) {
  *again = false;
  if (!c->marked) {
    return GLAY_OK;
  }
  for (int s = 0; s < 2; s++) {
    for (size_t i = 0; i < c->marks[s].cap; i++) {
      c->marks[s].counts[i].few = 0;
    }
  }
  if (!glay__gen_each_fragment(c, root, column_count)) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory counting columns", NULL);
  }
  for (int s = 0; s < 2; s++) {
    for (size_t i = 0; i < c->marks[s].cap; i++) {
      GLAY_FragmentCount * k = &c->marks[s].counts[i];
      if (k->many && (grow ? k->few > k->boxes : k->few != k->boxes)) {
        k->boxes = k->few;
        *again = true;
      }
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_column_markers_paged(GLAY_Context * c, const GLAY_Fragment * page, uint32_t number, bool last, GLAY_Error * error) {
  size_t kept = 0;
  if (!c->marked) {
    return GLAY_OK;
  }
  /* What this page had of an earlier layout goes, and at the last page what the pages after it had. */
  for (size_t i = 0; i < c->column_pages_count; i++) {
    if (c->column_pages[i].page != number && !(last && c->column_pages[i].page > number)) {
      c->column_pages[kept++] = c->column_pages[i];
    }
  }
  c->column_pages_count = kept;
  for (int s = 0; s < 2; s++) {
    for (size_t i = 0; i < c->marks[s].cap; i++) {
      c->marks[s].counts[i].few = 0;
    }
  }
  if (!glay__gen_each_fragment(c, page, column_count)) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory counting columns", NULL);
  }
  for (int s = 0; s < 2; s++) {
    for (size_t i = 0; i < c->marks[s].cap; i++) {
      GLAY_FragmentCount * k = &c->marks[s].counts[i];
      if (!k->many) {
        continue;
      }
      if (k->few) {
        if (c->column_pages_count == c->column_pages_cap) {
          const size_t cap = c->column_pages_cap ? c->column_pages_cap * 2 : 8;
          GLAY_ColumnsOnPage * grown = cap <= SIZE_MAX / sizeof *grown
              ? c->a->realloc_fn(c->a->ctx, c->column_pages, cap * sizeof *grown) : NULL;
          if (!grown) {
            return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory counting columns", NULL);
          }
          c->column_pages = grown;
          c->column_pages_cap = cap;
        }
        c->column_pages[c->column_pages_count++] = (GLAY_ColumnsOnPage){k->node, s, number, k->few};
      }
      if (last) {
        uint64_t all = 0;
        for (size_t j = 0; j < c->column_pages_count; j++) {
          all += c->column_pages[j].node == k->node && c->column_pages[j].slot == s ? c->column_pages[j].columns : 0;
        }
        if (all && all != k->boxes) {
          k->boxes = all;
          c->refs_told = c->refs_off = true; /* the document's boxes are made again, and its pages laid out again */
        }
      }
    }
  }
  return GLAY_OK;
}
