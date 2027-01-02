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
 * Page floats whose float reference is the page (CSS Page Floats 3; design.md section 18). The walk of the document notes each one where its
 * anchor is (page_strings.c). Here the floats of a page are taken one at a time, in document order: the page is laid out, the first one with its
 * anchor on it that none has taken is built in a tree of its own and laid out, and it is given room at the top, the foot or a side of the page or
 * left to the next one, after which the page is laid out again. Those at a side the document wraps around (glay__page_sides_wrap()). A float once given room stays, wherever its anchor then goes, so this ends.
 */

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "../core/scale.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/run.h>

#include "block_internal.h"
#include "break_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "page_internal.h"
#include "wrap.h"

#include "../style/length_internal.h"

#include <string.h>

static bool word(const GMARK_CSS_Value * v, const char * a, const char * b) {
  return glay__is_keyword(v, a) || glay__is_keyword(v, b);
}

/* The way a float goes, which `clear` closes: where the float reference "is not a line box", inline-start is "the line-start and block-start outer
   edges" and inline-end "the line-end and block-end" ones, and `left` and `right` are whichever of them the direction makes of it. */
typedef enum Way { WAY_TOP, WAY_FOOT, WAY_START, WAY_END } Way;

static Way way_of(const GMARK_CSS_Value * v, const GMARK_CSS_Flow * flow) {
  const bool rtl = flow->direction == GMARK_CSS_DIRECTION_RTL;
  if (gmark_css_flow_axis(flow, true) != GMARK_CSS_AXIS_HORIZONTAL) {
    /* "top: Behave like block-start or inline-start depending on the float containing block's direction and writing mode": the lines go down or up
       the page, and its blocks across it. */
    const bool leftward = flow->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_RL;
    const bool upward = (flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR) != rtl;
    if (word(v, "top", "bottom")) {
      return glay__is_keyword(v, "top") != upward ? WAY_START : WAY_END;
    }
    if (word(v, "left", "right")) {
      return glay__is_keyword(v, "right") == leftward ? WAY_TOP : WAY_FOOT;
    }
  }
  return word(v, "block-start", "top") ? WAY_TOP
      : word(v, "block-end", "bottom") ? WAY_FOOT
      : glay__is_keyword(v, "inline-start") ? WAY_START
      : glay__is_keyword(v, "inline-end") ? WAY_END
      : glay__is_keyword(v, "left") != rtl ? WAY_START
                                            : WAY_END;
}

/* The ways `clear` closes, a bit for each. */
static unsigned closes(const GMARK_CSS_Value * v, const GMARK_CSS_Flow * flow) {
  if (word(v, "block-start", "top") || word(v, "block-end", "bottom") || word(v, "inline-start", "inline-end") || word(v, "left", "right")) {
    return 1u << way_of(v, flow);
  }
  /* ("both: Behave like both-inline.") */
  return word(v, "both", "both-inline") ? 1u << WAY_START | 1u << WAY_END
      : glay__is_keyword(v, "both-block") ? 1u << WAY_TOP | 1u << WAY_FOOT
      : glay__is_keyword(v, "all") ? 15u
                                   : 0;
}

/* The page `float-defer` of `style` puts a float off to whose anchor is on page `number`; 0: none, it is taken there. "A negative integer value" and "last"
   count from the last page "at the time of assignment", which is taken as that of the pass before, so that the pages settle in passes: in the first
   nothing is put off. "Zero is the same as none", and so is a page that is not there. */
static uint32_t deferred_to(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, uint32_t number) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.float_defer);
  const bool counted = v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_NUMBER;
  double to = 0;
  if (counted && v->number >= 1) {
    to = number + v->number;
  }
  else if (glay__is_keyword(v, "last") || (counted && v->number <= -1)) {
    c->page_total_read = true;
    to = (double)c->page_total + (counted ? 1 + v->number : 0);
  }
  return to <= number ? 0 : to < (double)c->limits.max_pages ? (uint32_t)to : (uint32_t)c->limits.max_pages;
}

GLAY_Result glay__page_float_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool * built, GLAY_Error * error) {
  (void)style;
  *built = false;
  if (pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_BEFORE && pseudo != GLAY_PSEUDO_AFTER && pseudo != GLAY_PSEUDO_FIRST_LETTER &&
      pseudo != GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER) {
    return glay__gen_refuse(c, n, pseudo, "a page float that is a pseudo-element", "7.Z4b", error);
  }
  /* An element, a ::before or an ::after in a page float or a footnote is noted with that (page_strings.c); a ::first-letter is not. */
  if (c->running_node && c->running_note != GLAY_NOTE_NONE && pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_BEFORE && pseudo != GLAY_PSEUDO_AFTER &&
      (n != c->running_node || pseudo != c->running_pseudo)) {
    return glay__gen_refuse(c, n, pseudo, "a page float that is a ::first-letter in a page float or a footnote", "7.Z4b", error);
  }
  *built = true;
  return GLAY_OK;
}

bool glay__gen_in_columns(GLAY_Context * c, GLAY_Node n) {
  bool in = false;
  for (GLAY_Node p = c->tree->parent(c->tree->user, n); p && !in; p = c->tree->parent(c->tree->user, p)) {
    GMARK_CSS_Computed_Style * style = NULL;
    GLAY_Error e;
    uint64_t version;
    if (c->tree->kind(c->tree->user, p) != GLAY_NODE_ELEMENT || glay__gen_style(c, p, GLAY_PSEUDO_NONE, &style, &version, &e) != GLAY_OK || !style) {
      break;
    }
    in = glay__multicol_on(&c->props, style);
    gmark_css_computed_free(style);
  }
  return in;
}

bool glay__page_referenced(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.float_reference);
  /* ("If the float anchor is not inside a column, the float reference of the float anchor is the line box.") */
  return glay__is_keyword(v, "page") || (glay__is_keyword(v, "column") && glay__gen_in_columns(c, n));
}

struct GLAY_Snapped {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  uint8_t way;
};

bool glay__page_snaps(const GMARK_CSS_Value * v) {
  v = glay__value_single(v);
  return v && (word(v, "snap-block", "snap-inline") ||
                  (v->kind == GMARK_CSS_VAL_FUNCTION && v->text.length >= 4 && memcmp(v->text.data, "snap", 4) == 0));
}

uint8_t glay__page_snapped(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo) {
  for (size_t i = 0; i < c->snap_count; i++) {
    if (c->snaps[i].node == n && c->snaps[i].pseudo == pseudo) {
      return (uint8_t)(c->snaps[i].way + 1);
    }
  }
  return 0;
}

void glay__page_snaps_clear(GLAY_Context * c) {
  c->snap_count = 0;
}

/* What `v` asks: whether along the blocks, how near each edge must be, and which edge may be taken (0: either). */
typedef struct Snap {
  bool blocks;
  double start, end;
  int only;
} Snap;

static GLAY_Result snap_read(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value * v, Snap * out, GLAY_Error * error) {
  const GMARK_CSS_Value * size = glay__value_single(gmark_css_computed_root(style, c->props.font_size));
  double em = 16;
  GLAY_LengthKind sized = GLAY_LENGTH_NOT_LENGTH;
  const GLAY_Unit none = glay_unit_zero();
  if (size) {
    const GLAY_Result r = glay__length_px(size, &none, glay__used_zoom(style), &em, &sized, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  const char * name = v->kind == GMARK_CSS_VAL_FUNCTION ? v->text.data : NULL;
  size_t lengths = 0;
  out->blocks = name ? v->text.length >= 10 && memcmp(name, "snap-block", 10) == 0 : glay__is_keyword(v, "snap-block");
  out->only = 0;
  /* ("snap-block: Behaves as snap-block(2em, near)") */
  out->start = out->end = 2 * em;
  /* The arguments, however the grammar has grouped them. */
  const GMARK_CSS_Value * stack[8];
  size_t depth = 0, next[8];
  if (v->kind == GMARK_CSS_VAL_FUNCTION) {
    stack[0] = v;
    next[0] = 0;
    depth = 1;
  }
  while (depth) {
    if (next[depth - 1] >= stack[depth - 1]->child_count) {
      depth--;
      continue;
    }
    const GMARK_CSS_Value * one = &stack[depth - 1]->children[next[depth - 1]++];
    if (one->child_count && !one->math && depth < sizeof stack / sizeof *stack) {
      stack[depth] = one;
      next[depth++] = 0;
      continue;
    }
    if (word(one, "start", "left")) {
      out->only = 1;
    }
    else if (word(one, "end", "right")) {
      out->only = 2;
    }
    else {
      /* (A computed distance is a length in px, calculated or not; anything else here is `near`.) */
      double px = 0;
      GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
      const GLAY_Result r = glay__length_px(one, NULL, glay__used_zoom(style), &px, &kind, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (kind == GLAY_LENGTH_RESOLVED) {
        out->start = lengths ? out->start : px;
        out->end = px;
        lengths++;
      }
    }
  }
  return GLAY_OK;
}

typedef struct Snapping {
  GLAY_Context * c;
  GLAY_Unit width, height;
  bool found, clamped;
  GLAY_Error * error;
} Snapping;

/* `x` and `y`: where `f` is in its float reference, the page area or a column, of `width` by `height`. */
static GLAY_Result snaps_in(Snapping * s, const GLAY_Fragment * f, double x, double y, double width, double height, bool column) {
  GLAY_Context * c = s->c;
  const GLAY_Box * box = glay_fragment_box(f);
  GLAY_Result r = GLAY_OK;
  if (box && !glay_box_anonymous(box) && glay_fragment_part(f) != GLAY_FRAGMENT_CONTINUED) {
    const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->inl.p.float_);
    const GMARK_CSS_Value * reference = gmark_css_computed_root(style, c->props.float_reference);
    const GLAY_Node n = glay_box_node(box);
    const GLAY_Pseudo pseudo = glay_box_pseudo(box);
    if (glay__page_snaps(v) && (column ? glay__is_keyword(reference, "column") : glay__is_keyword(reference, "page")) &&
        !glay__page_snapped(c, n, pseudo)) {
      const GLAY_LogicalSize size = glay_fragment_size(f);
      Snap snap;
      v = glay__value_single(v);
      if ((r = snap_read(c, style, v, &snap, s->error)) != GLAY_OK) {
        return r;
      }
      const double at = snap.blocks ? y : x, extent = glay_unit_to_px(snap.blocks ? size.block_size : size.inline_size);
      const double whole = snap.blocks ? height : width;
      const bool near_start = snap.only != 2 && at <= snap.start, near_end = snap.only != 1 && whole - at - extent <= snap.end;
      if (near_start || near_end) {
        if (c->snap_count == c->snap_cap) {
          const size_t cap = c->snap_cap ? 2 * c->snap_cap : 8;
          struct GLAY_Snapped * grown = (struct GLAY_Snapped *)c->a->realloc_fn(c->a->ctx, c->snaps, cap * sizeof *grown);
          if (!grown) {
            return glay__gen_fail(s->error, GLAY_ERR_OOM, "Out of memory keeping the page floats that snap", NULL);
          }
          c->snaps = grown;
          c->snap_cap = cap;
        }
        /* ("If near is in effect and the element is within the specified distance both from the start and the end, end wins.") */
        struct GLAY_Snapped * one = &c->snaps[c->snap_count++];
        one->node = n;
        one->pseudo = pseudo;
        one->way = (uint8_t)(snap.blocks ? (near_end ? WAY_FOOT : WAY_TOP) : (near_end ? WAY_END : WAY_START));
        c->refs_told = c->refs_off = true; /* the document's boxes are made again, and its pages laid out again */
        s->found = true;
        return GLAY_OK;
      }
    }
  }
  const bool columns = box && !glay_box_anonymous(box) && glay__multicol_on(&c->props, glay__block_style_of(box));
  GLAY_LogicalRect content;
  if (columns && !glay__fragment_content(f, &content)) {
    content.size = glay_fragment_size(f);
    content.offset.inline_offset = content.offset.block_offset = glay_unit_zero();
  }
  for (size_t i = 0; r == GLAY_OK && !s->found && i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
    const GLAY_Box * inner = glay_fragment_box(k);
    if (columns && inner && glay__multicol_flow(box) == inner) { /* a column */
      r = snaps_in(s, k, 0, 0, glay_unit_to_px(glay_fragment_size(k).inline_size), glay_unit_to_px(content.size.block_size), true);
    }
    else {
      r = snaps_in(s, k, x + glay_unit_to_px(at.inline_offset), y + glay_unit_to_px(at.block_offset), width, height, column);
    }
  }
  return r;
}

GLAY_Result glay__page_snaps_find(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Unit width, GLAY_Unit height, GLAY_Unit above, GLAY_Error * error) {
  Snapping s = {c, width, height, false, false, error};
  /* (One in a pass: what follows it is elsewhere then.) */
  if (c->refs_told) {
    return GLAY_OK;
  }
  /* Where a box is, and its size, are along the line and along the blocks: of the page area, which is `width` by `height`. */
  const bool lines = gmark_css_flow_axis(&c->icb_flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  return snaps_in(&s, f, 0, glay_unit_to_px(above), glay_unit_to_px(lines ? width : height), glay_unit_to_px(lines ? height : width), false);
}

bool glay__page_floats_itself(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->inl.p.float_);
  const GLAY_Position at = glay__position(&c->props, style);
  return at != GLAY_POSITION_ABSOLUTE && at != GLAY_POSITION_FIXED && glay__page_referenced(c, n, style) &&
         (word(v, "block-start", "top") || word(v, "block-end", "bottom") || word(v, "left", "right") || word(v, "inline-start", "inline-end") ||
             (glay__page_snaps(v) && glay__page_snapped(c, n, pseudo)));
}

/* ---- what is kept ---- */

void glay__page_floats_record_free(GLAY_Context * c, GLAY_PageRecord * record) {
  for (size_t i = 0; i < record->float_count; i++) {
    glay__gen_tree_drop(c, record->floats[i]);
  }
  c->a->free_fn(c->a->ctx, record->floats);
  c->a->free_fn(c->a->ctx, record->floats_left);
  c->a->free_fn(c->a->ctx, record->column_past);
  record->column_past = NULL;
  record->column_past_count = 0;
  record->floats = NULL;
  record->floats_left = NULL;
  record->float_count = record->floats_left_count = 0;
}

void glay__page_floats_free(GLAY_Context * c, GLAY_PageMargins * margins) {
  for (size_t i = 0; i < margins->float_count; i++) {
    glay_layout_result_unref(margins->floats[i].laid);
  }
  c->a->free_fn(c->a->ctx, margins->floats);
  margins->floats = NULL;
  margins->float_count = 0;
}

/* Keep that `name` is put off with `columns` columns after its anchor's so far. */
static GLAY_Result put_off(GLAY_Context * c, size_t name, uint64_t columns, GLAY_Error * error) {
  GLAY_ColumnNoteHook * h = &c->column_notes;
  size_t i = 0;
  while (i < h->past_count && h->past[i].name < name) {
    i++;
  }
  if (i == h->past_count || h->past[i].name != name) {
    if (h->past_count == h->past_cap) {
      const size_t cap = h->past_cap ? 2 * h->past_cap : 4;
      GLAY_ColumnPast * grown = (GLAY_ColumnPast *)c->a->realloc_fn(c->a->ctx, h->past, cap * sizeof *grown);
      if (!grown) {
        return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping page floats that are put off", NULL);
      }
      h->past = grown;
      h->past_cap = cap;
    }
    memmove(&h->past[i + 1], &h->past[i], (h->past_count - i) * sizeof *h->past);
    h->past_count++;
    h->past[i].name = name;
  }
  h->past[i].columns = columns;
  return GLAY_OK;
}

/* The floats of one page, while its room is found. */
typedef struct Floats {
  GLAY_Context * c;
  const GLAY_Environment * env;
  const GMARK_CSS_Computed_Style * page;
  GLAY_Unit width, height;
  GLAY_FloatLaid * items;
  GLAY_BoxTree ** trees;
  size_t count, cap;
  GLAY_FloatLeft * left;
  size_t left_count, left_cap;
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  GLAY_Unit top, foot;
  GLAY_Unit across;    /* what those at the sides take of the width, together: they "fill the entire block size" for it */
  GLAY_Unit beside[2]; /* and of it those at the left and at the right */
  GLAY_Unit tallest;   /* and the block size of the highest of them */
  unsigned closed;     /* by `clear`: the ways no more may go */
  uint64_t at;    /* the point of the page, for the counters of its context */
  bool * clamped;
  GLAY_Error * error;
} Floats;

static GLAY_Result leave(Floats * w, size_t name, uint32_t from, bool deferred) {
  GLAY_Context * c = w->c;
  if (w->left_count == w->left_cap) {
    const size_t cap = w->left_cap ? 2 * w->left_cap : 8;
    GLAY_FloatLeft * grown = (GLAY_FloatLeft *)c->a->realloc_fn(c->a->ctx, w->left, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory keeping page floats", NULL);
    }
    w->left = grown;
    w->left_cap = cap;
  }
  /* (In document order, which is that of the names.) */
  size_t i = w->left_count++;
  for (; i && w->left[i - 1].name > name; i--) {
    w->left[i] = w->left[i - 1];
  }
  w->left[i].name = name;
  w->left[i].from = from;
  w->left[i].deferred = deferred;
  return GLAY_OK;
}

/* The counters are set up before the float's boxes are made: the document's where it was, with those of the page. */
typedef struct Making {
  Floats * w;
  size_t name;
  GLAY_PageCounters shown, seen;
} Making;

static GLAY_Result making(void * user, size_t i, GLAY_Error * error) {
  Making * m = (Making *)user;
  GLAY_Context * c = m->w->c;
  (void)i;
  return glay__page_counters_running(c, c->page_names[m->name].place.at - 1, &m->shown, "footnote", &m->seen, error);
}

/* The boxes of the float `name`, in a block container of its own, in `*out`. */
static GLAY_Result float_boxes(Floats * w, size_t name, GLAY_BoxTree ** out) {
  GLAY_Context * c = w->c;
  const uint32_t number = c->paging->in->number;
  const size_t refused = c->refusal_count;
  GMARK_CSS_Computed_Style * style = (GMARK_CSS_Computed_Style *)glay__mutable(w->page);
  const GLAY_RunningIn one = {c->page_names[name].node, GLAY_NOTE_FLOAT, c->page_names[name].pseudo};
  GLAY_PageCounters after = {0};
  Making m = {w, name, {0}, {0}};
  GLAY_BoxTree * tree = NULL;
  GLAY_BoxInit init;
  GLAY_Box * in = NULL;
  GLAY_Result r;
  *out = NULL;
  if ((r = glay_box_tree_create(c->a, &c->limits, &tree, w->error)) != GLAY_OK) {
    return r;
  }
  glay__box_tree_set_small(tree);
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->run_mode;
  init.style = gmark_css_computed_retain(style);
  init.style_version = 0;
  if ((r = glay_box_tree_append(tree, NULL, &init, &in, w->error)) != GLAY_OK) {
    gmark_css_computed_free(style);
  }
  else if ((r = glay__page_counters_step(c, w->at, number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2].after : NULL, w->page, &after,
                &m.shown, w->error)) == GLAY_OK) {
    if (c->page_names[name].letter) {
      /* (A letter counts nothing and has no content of its own: its box is made as where it floats in a line.) */
      r = glay__gen_letter_float_boxes(c, in, c->page_names[name].node, c->page_names[name].pseudo, c->page_names[name].style,
          c->page_names[name].letter_version, c->page_names[name].letter, c->page_names[name].letter_length, w->error);
    }
    else {
      r = glay__gen_running(c, in, &one, 1, making, &m, w->error);
    }
    c->page_total_read = c->page_total_read || glay__counters_pages_read(c->page_counters);
  }
  glay__page_counters_free(c->a, &after);
  glay__page_counters_free(c->a, &m.shown);
  glay__page_counters_free(c->a, &m.seen);
  for (size_t k = refused; r == GLAY_OK && k < c->refusal_count; k++) {
    r = glay__block_refusal_keep(c->a, &w->refusals, &w->refusal_count, &w->refusal_cap, in, c->refusals[k].feature, c->refusals[k].step, w->error);
  }
  c->refusal_count = refused < c->refusal_count ? refused : c->refusal_count;
  if (r != GLAY_OK) {
    glay__gen_tree_drop(c, tree);
    return r;
  }
  *out = tree;
  return GLAY_OK;
}

/* "float-offset": the distance "between the page float's margin edge and the padding edge of the float reference" and from the one placed before it; of a
   percentage, of what the reference has that the float does not. */
static GLAY_Result offset_of(Floats * w, const GMARK_CSS_Computed_Style * style, GLAY_Unit of, GLAY_Unit extent, GLAY_Unit * out) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, w->c->props.float_offset);
  const GLAY_Unit rest = glay_unit_max_of(glay_unit_sub(of, extent, w->clamped), glay_unit_zero());
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  double px = 0;
  GLAY_Result r = glay__length_px(v, &rest, glay__used_zoom(style), &px, &kind, w->error);
  *out = glay_unit_zero();
  if (r == GLAY_OK && kind == GLAY_LENGTH_RESOLVED) {
    (void)glay_unit_from_px(px, out, w->clamped);
  }
  return r;
}

/* The margin box of the float laid out in `laid`, the one box of its container, along the line: how wide it is, and `*from`, its distance from the
   container's line-left. */
static GLAY_Result margin_width(Floats * w, const GLAY_LayoutResult * laid, GLAY_Unit * out, GLAY_Unit * from) {
  const GLAY_Fragment * f = glay_layout_result_fragment(laid);
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(w->page);
  GLAY_Margin side[4];
  GLAY_Result r = GLAY_OK;
  *out = *from = glay_unit_zero();
  if (!glay_fragment_child_count(f)) {
    return GLAY_OK;
  }
  GLAY_Unit at = glay_fragment_child_offset(f, 0).inline_offset;
  f = glay_fragment_child(f, 0);
  memset(side, 0, sizeof side);
  r = glay__read_margins(&w->c->props, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_fragment_box(f)), &flow, w->width, &side[0], &side[1], &side[2],
      &side[3], w->clamped, w->error);
  *out = glay_unit_max_of(glay_unit_add(glay_fragment_size(f).inline_size, glay_unit_add(side[0].value, side[1].value, w->clamped), w->clamped), glay_unit_zero());
  at = glay_unit_sub(at, side[0].value, w->clamped);
  *from = flow.direction == GMARK_CSS_DIRECTION_RTL ? glay_unit_sub(glay_unit_sub(w->width, at, w->clamped), *out, w->clamped) : at;
  return r;
}

/* Lay the float `name` out and give it room on this page, or leave it to the next. */
static GLAY_Result take(Floats * w, size_t name, bool waited, bool * placed) {
  GLAY_Context * c = w->c;
  const GMARK_CSS_Computed_Style * style = c->page_names[name].style;
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(w->page);
  const bool rtl = flow.direction == GMARK_CSS_DIRECTION_RTL;
  const Way way = c->page_names[name].snapped ? (Way)(c->page_names[name].snapped - 1) : way_of(gmark_css_computed_root(style, c->inl.p.float_), &flow);
  const bool side = way == WAY_START || way == WAY_END, foot = way == WAY_FOOT || way == WAY_END;
  const bool right = side && (way == WAY_END) != rtl;
  GLAY_BoxTree * tree = NULL;
  GLAY_LayoutResult * laid = NULL;
  GLAY_ConstraintSpace space;
  GLAY_Unit extent, wide = glay_unit_zero(), from = glay_unit_zero(), line, offset, need, both;
  bool fits, fills;
  GLAY_Result r;
  *placed = false;
  c->page_names[name].taken = c->paging->in->number;
  if (w->closed & 1u << way) {
    return leave(w, name, c->paging->in->number + 1, false);
  }
  if ((r = float_boxes(w, name, &tree)) != GLAY_OK) {
    return r;
  }
  glay_space_init(&space);
  space.flow = gmark_css_computed_flow(w->page);
  space.environment = w->env;
  space.fragmentainer.paged = true; /* (a float of a page) */
  space.available_inline.kind = space.percent_inline.kind = space.percent_block.kind = GLAY_SIZE_DEFINITE;
  space.available_inline.value = space.percent_inline.value = w->width;
  space.percent_block.value = w->height;
  space.fixed_inline = space.available_inline;
  if ((r = glay_layout(glay_box_tree_root(tree), &space, &c->limits, c->a, &laid, w->error)) != GLAY_OK ||
      (r = margin_width(w, laid, &wide, &from)) != GLAY_OK) {
    goto done;
  }
  extent = glay_fragment_size(glay_layout_result_fragment(laid)).block_size;
  if ((r = offset_of(w, style, side ? w->width : w->height, side ? wide : extent, &offset)) != GLAY_OK) {
    goto done;
  }
  /* "Float references can grow up to the their max-height": a float that no page holds is given one of its own. */
  need = glay_unit_max_of(glay_unit_add(offset, side ? wide : extent, w->clamped), glay_unit_zero());
  both = glay_unit_add(w->top, w->foot, w->clamped);
  if (side) {
    fits = glay_unit_cmp(glay_unit_add(w->across, need, w->clamped), w->width) <= 0 && glay_unit_cmp(glay_unit_add(both, extent, w->clamped), w->height) <= 0;
    fills = glay_unit_cmp(need, w->width) >= 0 && glay_unit_cmp(extent, w->height) >= 0;
  }
  else {
    fits = glay_unit_cmp(glay_unit_add(glay_unit_add(both, need, w->clamped), w->tallest, w->clamped), w->height) <= 0;
    fills = glay_unit_cmp(need, w->height) >= 0;
  }
  /* One that fills the page leaves no room for what its anchor is in: it has the next page, with nothing of the document. */
  if ((w->count && !fits) || (!waited && fills)) {
    r = leave(w, name, c->paging->in->number + 1, false);
    goto done;
  }
  if (w->count == w->cap) {
    const size_t cap = w->cap ? 2 * w->cap : 8;
    GLAY_FloatLaid * items = (GLAY_FloatLaid *)c->a->realloc_fn(c->a->ctx, w->items, cap * sizeof *items);
    GLAY_BoxTree ** trees = items ? (GLAY_BoxTree **)c->a->realloc_fn(c->a->ctx, w->trees, cap * sizeof *trees) : NULL;
    w->items = items ? items : w->items;
    if (!trees) {
      r = glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory keeping page floats", NULL);
      goto done;
    }
    w->trees = trees;
    w->cap = cap;
  }
  /* The distance is from what was placed before: below the floats at the top, and above those that follow it at the foot. */
  w->items[w->count].name = name;
  w->items[w->count].foot = foot;
  w->items[w->count].side = side;
  w->items[w->count].right = right;
  w->items[w->count].wide = wide;
  w->items[w->count].at = side ? glay_unit_add(w->beside[right], offset, w->clamped) : foot ? w->foot : glay_unit_add(w->top, offset, w->clamped);
  w->items[w->count].extent = side ? extent : need;
  /* Where the container goes along the line for the float's margin box to be at its side's distance, or, at the top or foot, at the line's start or
     end. */
  line = side ? (right ? glay_unit_sub(glay_unit_sub(w->width, w->items[w->count].at, w->clamped), wide, w->clamped) : w->items[w->count].at)
      : foot != rtl ? glay_unit_sub(w->width, wide, w->clamped)
                    : glay_unit_zero();
  w->items[w->count].line = glay_unit_sub(line, from, w->clamped);
  w->items[w->count].laid = laid;
  w->trees[w->count++] = tree;
  if (side) {
    w->across = glay_unit_add(w->across, need, w->clamped);
    w->beside[right] = glay_unit_add(w->beside[right], need, w->clamped);
    w->tallest = glay_unit_max_of(w->tallest, extent);
  }
  else if (foot) {
    w->foot = glay_unit_add(w->foot, need, w->clamped);
  }
  else {
    w->top = glay_unit_add(w->top, need, w->clamped);
  }
  c->page_names[name].on = c->paging->in->number;
  w->closed |= closes(gmark_css_computed_root(style, c->props.clear), &flow);
  *placed = true;
  return GLAY_OK;
done:
  glay_layout_result_unref(laid);
  glay__gen_tree_drop(c, tree);
  return r;
}

GLAY_Result glay__page_floats_settle(GLAY_Context * c, const GLAY_Environment * env, const GMARK_CSS_Computed_Style * style, GLAY_Unit width, GLAY_Unit height,
    bool spread, bool document, GLAY_PageMargins * margins, GLAY_LayoutResult ** out, GLAY_Unit * room, bool * clamped, GLAY_Error * error) {
  const uint32_t number = c->paging->in->number;
  const GLAY_PageRecord * before = number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2] : NULL;
  const GLAY_FloatLeft * had = before ? before->floats_left : NULL;
  const size_t had_count = before ? before->floats_left_count : 0;
  GLAY_LayoutResult * res = NULL;
  Floats w;
  size_t next = 0;
  bool placed = false, ended;
  GLAY_Result r = GLAY_OK;
  memset(&w, 0, sizeof w);
  w.c = c;
  w.env = env;
  w.page = style;
  /* (Along the line, and along the blocks: of the page area, `width` by `height`, which what follows turns for vertical text.) */
  const bool lines = gmark_css_flow_axis(&c->icb_flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  w.width = lines ? width : height;
  w.height = lines ? height : width;
  w.clamped = clamped;
  w.error = error;
  for (size_t i = 0; i < c->page_name_count; i++) {
    if (c->page_names[i].floated && c->page_names[i].taken >= number) {
      c->page_names[i].taken = 0; /* (this page is laid out again) */
    }
    if (c->page_names[i].floated && c->page_names[i].on >= number) {
      c->page_names[i].on = 0;
    }
  }
  /* What columns have put off goes on being counted from where the page before left it. */
  c->column_notes.past_count = 0;
  for (size_t i = 0; r == GLAY_OK && before && i < before->column_past_count; i++) {
    r = put_off(c, before->column_past[i].name, before->column_past[i].columns, error);
  }
  /* What the page before left goes first. */
  for (size_t i = 0; r == GLAY_OK && i < had_count; i++) {
    if (had[i].name >= c->page_name_count) {
      continue;
    }
    r = had[i].from <= number ? take(&w, had[i].name, true, &placed) : leave(&w, had[i].name, had[i].from, had[i].deferred);
  }
  /* (A document that had ended has nothing more to lay out, but is asked, which says that it has ended.) */
  ended = before && before->ended && had_count;
  while (r == GLAY_OK) {
    const GLAY_Unit both = glay_unit_add(w.top, w.foot, clamped);
    const GLAY_Unit between = glay_unit_max_of(glay_unit_sub(w.height, both, clamped), glay__least_progress(env));
    glay_layout_result_unref(res);
    res = NULL;
    glay__page_margins_free(c, margins);
    memset(margins, 0, sizeof *margins);
    margins->now.ended = false;
    c->side_floats = w.items;
    c->side_float_count = w.count;
    if ((r = glay__page_notes_settle(c, env, style, lines ? width : between, lines ? between : height, spread,
             document && (ended || glay_unit_cmp(both, glay_unit_zero()) == 0 || glay_unit_cmp(both, w.height) < 0),
             margins, &res, room, clamped, error)) != GLAY_OK) {
      break;
    }
    if (!res) {
      break;
    }
    w.at = glay__page_counters_point(c, glay_layout_result_fragment(res));
    /* Those whose anchors are on the page, in document order, until one takes room: the page is then laid out again. */
    for (placed = false; r == GLAY_OK && !placed; next++) {
      while (next < c->page_name_count && !(c->page_names[next].floated && !c->page_names[next].column && !c->page_names[next].taken && c->page_names[next].place.page == number)) {
        next++;
      }
      if (next == c->page_name_count) {
        break;
      }
      const uint32_t to = deferred_to(c, c->page_names[next].style, number);
      if (to) {
        c->page_names[next].taken = number;
        r = leave(&w, next, to, true);
      }
      else {
        r = take(&w, next, false, &placed);
      }
    }
    if (r == GLAY_OK && !placed && !glay_fragment_break_token(glay_layout_result_fragment(res))) {
      /* The document ends here: what `float-defer` put off past it does not wait, "N is the order number of the last fragmentation container
         within the given fragmentation context at the time of assignment". */
      size_t k = 0;
      while (k < w.left_count && !w.left[k].deferred) {
        k++;
      }
      if (k < w.left_count) {
        const size_t name = w.left[k].name;
        memmove(&w.left[k], &w.left[k + 1], (--w.left_count - k) * sizeof *w.left);
        r = take(&w, name, false, &placed);
        if (!placed) {
          continue;
        }
      }
    }
    if (!placed) {
      break;
    }
    next = 0;
  }
  if (r == GLAY_OK) {
    margins->floats = w.items;
    margins->float_count = w.count;
    margins->floats_top = w.top;
    margins->floats_foot = w.foot;
    margins->now.floats = w.trees;
    margins->now.float_count = w.count;
    margins->now.floats_left = w.left;
    margins->now.floats_left_count = w.left_count;
    margins->now.ended = margins->now.ended || ended;
    for (size_t i = 0; r == GLAY_OK && i < w.count; i++) {
      const GLAY_LayoutOutputs * o = glay_layout_result_outputs(w.items[i].laid);
      for (size_t k = 0; r == GLAY_OK && k < o->refusal_count; k++) {
        r = glay__block_refusal_keep(c->a, &margins->refusals, &margins->refusal_count, &margins->refusal_cap, o->refusals[k].box, o->refusals[k].feature,
            o->refusals[k].step, error);
      }
    }
    for (size_t k = 0; r == GLAY_OK && k < w.refusal_count; k++) {
      r = glay__block_refusal_keep(c->a, &margins->refusals, &margins->refusal_count, &margins->refusal_cap, w.refusals[k].box, w.refusals[k].feature, w.refusals[k].step,
          error);
    }
  }
  else {
    for (size_t i = 0; i < w.count; i++) {
      glay_layout_result_unref(w.items[i].laid);
      glay__gen_tree_drop(c, w.trees[i]);
    }
    c->a->free_fn(c->a->ctx, w.items);
    c->a->free_fn(c->a->ctx, w.trees);
    c->a->free_fn(c->a->ctx, w.left);
    glay_layout_result_unref(res);
    res = NULL;
  }
  c->side_float_count = 0;
  c->a->free_fn(c->a->ctx, w.refusals);
  *out = res;
  return r;
}

GLAY_Result glay__page_floats_place(const GLAY_Context * c, GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_FragmentBuilder * page,
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Writing_Mode mode = c->icb_flow.writing_mode;
  const bool lines = gmark_css_flow_axis(&c->icb_flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  const bool leftward = mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_RL;
  /* The floats at the foot end above the footnote area (which there is none of in vertical text), in document order. */
  const GLAY_Unit foot = glay_unit_sub(lines ? margins->notes_top : area->size.inline_size, margins->floats_foot, clamped);
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < margins->float_count; i++) {
    const GLAY_FloatLaid * f = &margins->floats[i];
    const GLAY_LogicalSize size = glay_fragment_size(glay_layout_result_fragment(f->laid));
    GLAY_LogicalOffset at = area->offset;
    GLAY_Unit down, along = f->line;
    if (f->side) {
      /* At the line's start under the floats at the top, and at its end over those at the foot. */
      down = f->foot ? glay_unit_sub(foot, f->extent, clamped) : glay_unit_add(margins->notes_above, margins->floats_top, clamped);
    }
    else {
      down = glay_unit_add(f->foot ? foot : margins->notes_above, f->at, clamped);
    }
    if (!lines) {
      /* The page is horizontal: across it go the blocks, and down it, or up it in `sideways-lr`, the lines. */
      const GLAY_Unit across = leftward ? glay_unit_sub(glay_unit_sub(area->size.inline_size, down, clamped), size.block_size, clamped) : down;
      down = mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR
          ? glay_unit_sub(glay_unit_sub(area->size.block_size, along, clamped), size.inline_size, clamped) : along;
      along = across;
    }
    at.inline_offset = glay_unit_add(at.inline_offset, along, clamped);
    at.block_offset = glay_unit_add(at.block_offset, down, clamped);
    r = glay_fragment_builder_add_child(page, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(f->laid)), at, error);
  }
  return r;
}

GLAY_Result glay__page_sides_wrap(GLAY_Context * c, GLAY_Unit width, GLAY_Unit height, GLAY_WrapContext ** out, GLAY_Error * error) {
  return glay__floats_wrap(c, c->side_floats, c->side_float_count, NULL, width, height, out, error);
}

GLAY_Result glay__floats_wrap(GLAY_Context * c, const GLAY_FloatLaid * floats, size_t count, GLAY_WrapContext * base, GLAY_Unit width, GLAY_Unit height,
    GLAY_WrapContext ** out, GLAY_Error * error) {
  GLAY_WrapWork work = {0, c->limits.max_shape_steps};
  GLAY_Result r = GLAY_OK;
  *out = glay__wrap_ref(base);
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    const GLAY_FloatLaid * f = &floats[i];
    GLAY_ShapeEdge edge[4];
    GLAY_ShapeEdges edges;
    GLAY_WrapShape * shape = NULL;
    GLAY_WrapContext * next = NULL;
    GLAY_LogicalOffset at;
    bool clamped = false;
    const double x = glay_unit_to_px(f->wide), y = glay_unit_to_px(f->extent);
    if (!f->side || !(x > 0) || !(y > 0)) {
      continue;
    }
    edge[0] = (GLAY_ShapeEdge){0, 0, x, 0, false};
    edge[1] = (GLAY_ShapeEdge){x, 0, x, y, false};
    edge[2] = (GLAY_ShapeEdge){0, y, x, y, true};
    edge[3] = (GLAY_ShapeEdge){0, 0, 0, y, true};
    memset(&edges, 0, sizeof edges);
    edges.edge = edge;
    edges.count = 4;
    at.inline_offset = f->right ? glay_unit_sub(glay_unit_sub(width, f->at, &clamped), f->wide, &clamped) : f->at;
    at.block_offset = f->foot ? glay_unit_max_of(glay_unit_sub(height, f->extent, &clamped), glay_unit_zero()) : glay_unit_zero();
    if ((r = glay__wrap_shape_create(c->a, &edges, 0, 0, &work, &shape, error)) == GLAY_OK) {
      r = glay__wrap_exclude(c->a, *out, shape, at, GLAY_EXCLUSION_BOTH, &next, error);
    }
    glay__wrap_shape_unref(shape);
    glay__wrap_unref(*out);
    *out = next;
  }
  return r;
}

/* ---- those whose reference is a column ---- */

/* The boxes of the float `name` laid out for a column of `width` on page `page`, which are kept as long as the columns' boxes are. */
struct GLAY_ColumnFloat {
  size_t name;
  uint32_t page;
  GLAY_Unit width;
  GLAY_BoxTree * tree;
  GLAY_LayoutResult * laid;
};

void glay__column_floats_free(GLAY_ColumnNoteHook * h) {
  GLAY_Context * c = h->c;
  for (size_t i = 0; i < h->float_count; i++) {
    glay_layout_result_unref(h->floats[i].laid);
    glay__gen_tree_drop(c, h->floats[i].tree);
  }
  c->a->free_fn(c->a->ctx, h->floats);
  c->a->free_fn(c->a->ctx, h->past);
  h->past = NULL;
  h->past_count = h->past_cap = 0;
  h->floats = NULL;
  h->float_count = h->float_cap = 0;
}

static bool shows(const GLAY_Fragment * f, const GLAY_Box * box) {
  if (glay_fragment_box(f) == box) {
    return true;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    if (shows(glay_fragment_child(f, i), box)) {
      return true;
    }
  }
  return false;
}

void glay__column_floats_shown(GLAY_Context * c, const GLAY_Fragment * f) {
  const uint32_t number = c->paging->in->number;
  const GLAY_ColumnNoteHook * h = &c->column_notes;
  for (size_t i = 0; i < h->float_count; i++) {
    const struct GLAY_ColumnFloat * one = &h->floats[i];
    if (one->page == number && one->name < c->page_name_count && !c->page_names[one->name].on && shows(f, glay_box_tree_root(one->tree))) {
      c->page_names[one->name].on = number;
    }
  }
}

/* The float `name` laid out in a column of `width`, in a block container of its own. */
static GLAY_Result column_float(Floats * w, size_t name, GLAY_Unit width, const struct GLAY_ColumnFloat ** out) {
  GLAY_Context * c = w->c;
  GLAY_ColumnNoteHook * h = &c->column_notes;
  const uint32_t number = c->paging->in->number;
  struct GLAY_ColumnFloat one = {name, number, width, NULL, NULL};
  GLAY_ConstraintSpace space;
  GLAY_Result r;
  for (size_t i = 0; i < h->float_count; i++) {
    if (h->floats[i].name == name && h->floats[i].page == number && glay_unit_cmp(h->floats[i].width, width) == 0) {
      *out = &h->floats[i];
      return GLAY_OK;
    }
  }
  if (h->float_count == h->float_cap) {
    const size_t cap = h->float_cap ? 2 * h->float_cap : 4;
    struct GLAY_ColumnFloat * grown = (struct GLAY_ColumnFloat *)c->a->realloc_fn(c->a->ctx, h->floats, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory keeping the page floats of a column", NULL);
    }
    h->floats = grown;
    h->float_cap = cap;
  }
  if ((r = float_boxes(w, name, &one.tree)) != GLAY_OK) {
    return r;
  }
  glay_space_init(&space);
  space.flow = gmark_css_computed_flow(w->page);
  space.environment = w->env;
  space.fragmentainer.paged = true; /* (a float of a page) */
  space.available_inline.kind = space.percent_inline.kind = space.percent_block.kind = GLAY_SIZE_DEFINITE;
  space.available_inline.value = space.percent_inline.value = width;
  space.percent_block.value = w->height;
  space.fixed_inline = space.available_inline;
  if ((r = glay_layout(glay_box_tree_root(one.tree), &space, &c->limits, c->a, &one.laid, w->error)) != GLAY_OK) {
    glay__gen_tree_drop(c, one.tree);
    return r;
  }
  h->floats[h->float_count] = one;
  *out = &h->floats[h->float_count++];
  return GLAY_OK;
}

/* How many columns after the anchor of `name` the pages before this one had; false: it is not put off from one of them. */
static bool passed(const GLAY_Context * c, size_t name, uint64_t * out) {
  const uint32_t number = c->paging->in->number;
  const GLAY_PageRecord * before = number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2] : NULL;
  for (size_t i = 0; before && i < before->column_past_count; i++) {
    if (before->column_past[i].name == name) {
      *out = before->column_past[i].columns;
      return true;
    }
  }
  return false;
}

static bool among(const GLAY_ColumnNotes * n, size_t name) {
  for (size_t i = 0; i < n->float_count; i++) {
    if (n->floats[i].name == name) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__column_float_next(GLAY_ColumnNoteHook * h, const GLAY_ColumnAt * where, const GLAY_ColumnNotes * before, GLAY_Unit width, GLAY_Unit height,
    bool limited, GLAY_ColumnNotes * out, GLAY_Unit * added, bool * more, bool * clamped, GLAY_Error * error) {
  GLAY_Context * c = h->c;
  Floats w;
  GLAY_Result r = GLAY_OK;
  *added = glay_unit_zero();
  *more = false;
  if (!c || !h->env) {
    return GLAY_OK;
  }
  const uint32_t number = c->paging->in->number;
  const bool last = where->at + 1 >= where->columns;
  memset(&w, 0, sizeof w);
  w.c = c;
  w.env = h->env;
  w.page = h->page;
  w.width = width;
  w.height = limited ? height : h->page_height;
  w.clamped = clamped;
  w.error = error;
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(h->page);
  const bool rtl = flow.direction == GMARK_CSS_DIRECTION_RTL;
  for (size_t name = 0; r == GLAY_OK && !*more && name < c->page_name_count; name++) {
    const GLAY_PageName * one = &c->page_names[name];
    bool is = one->floated && one->column && !(one->on && one->on < number) && !among(out, name);
    for (size_t i = 0; is && i < where->at; i++) {
      is = !among(&before[i], name);
    }
    if (!is) {
      continue;
    }
    /* Where its anchor is: a page before, or one of the columns so far. */
    bool waiting = one->place.page && one->place.page < number, found = waiting;
    size_t anchor = 0;
    if (!found) {
      for (; r == GLAY_OK && !found && anchor <= where->at && anchor < where->fragments; anchor += !found) {
        r = glay__page_anchor_in(c, where->flow, glay_layout_result_fragment(where->held[anchor]), name, &found, error);
      }
    }
    else {
      const GLAY_Box * b = one->place.around;
      while (b && b != where->flow) {
        b = glay_box_parent(b);
      }
      found = b != NULL;
    }
    if (r != GLAY_OK || !found) {
      continue;
    }
    const GMARK_CSS_Computed_Style * style = one->style;
    const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.float_defer);
    const bool counted = v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_NUMBER;
    const bool to_last = glay__is_keyword(v, "last") || (counted && v->number <= -1);
    const double by = counted && v->number >= 1 ? v->number : 0;
    if (to_last && where->columns > (size_t)(counted ? 1 - v->number : 1) && where->at + (counted ? (size_t)-v->number : 1) < where->columns &&
        !where->ended) {
      continue;
    }
    /* "float-defer" counts columns, over the pages too: on a later page than the anchor's, those that were after it there and on the pages between. The
       last column the flow has takes what has not had its count. */
    uint64_t before_page = 0;
    const bool carried = waiting && passed(c, name, &before_page);
    if (by > 0 && (!waiting || carried)) {
      const double so_far = waiting ? (double)before_page + (double)where->at + 1 : (double)(where->at - anchor);
      const uint64_t through = before_page + (uint64_t)(waiting ? where->columns : where->columns - 1 - anchor);
      if (where->defers && !where->ended && (double)through < by && (r = put_off(c, name, through, error)) != GLAY_OK) {
        break;
      }
      if (so_far < by && (!where->ended || where->at + 1 < where->columns)) {
        out->float_deferred = true;
        continue;
      }
    }
    const Way way = one->snapped ? (Way)(one->snapped - 1) : way_of(gmark_css_computed_root(style, c->inl.p.float_), &flow);
    const bool side = way == WAY_START || way == WAY_END, foot = way == WAY_FOOT || way == WAY_END;
    const bool right = side && (way == WAY_END) != rtl;
    if (out->float_closed & 1u << way) {
      continue;
    }
    const struct GLAY_ColumnFloat * made = NULL;
    GLAY_Unit wide, from, offset;
    if (r != GLAY_OK || (r = column_float(&w, name, width, &made)) != GLAY_OK || (r = margin_width(&w, made->laid, &wide, &from)) != GLAY_OK) {
      break;
    }
    const GLAY_Unit extent = glay_fragment_size(glay_layout_result_fragment(made->laid)).block_size;
    if ((r = offset_of(&w, style, side ? width : w.height, side ? wide : extent, &offset)) != GLAY_OK) {
      break;
    }
    const GLAY_Unit need = glay_unit_max_of(glay_unit_add(offset, side ? wide : extent, clamped), glay_unit_zero());
    const GLAY_Unit both = glay_unit_add(out->float_top, out->float_foot, clamped);
    if (limited && where->defers && !last) {
      const bool fits = side ? glay_unit_cmp(glay_unit_add(out->float_across, need, clamped), width) <= 0 &&
                                   glay_unit_cmp(glay_unit_add(both, extent, clamped), height) <= 0
                             : glay_unit_cmp(glay_unit_add(glay_unit_add(both, need, clamped), out->float_tall, clamped), height) <= 0;
      /* One that is higher than the column is left once, for a column of its own; after that it is as any other. */
      if ((out->float_count && !fits) || (!out->float_count && !waiting && anchor == where->at && !side && glay_unit_cmp(need, height) >= 0)) {
        continue;
      }
    }
    GLAY_FloatLaid * grown = (GLAY_FloatLaid *)c->a->realloc_fn(c->a->ctx, out->floats, (out->float_count + 1) * sizeof *grown);
    if (!grown) {
      r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the page floats of a column", NULL);
      break;
    }
    out->floats = grown;
    GLAY_FloatLaid * f = &out->floats[out->float_count++];
    memset(f, 0, sizeof *f);
    f->name = name;
    f->laid = made->laid;
    f->foot = foot;
    f->side = side;
    f->right = right;
    f->wide = wide;
    f->extent = side ? extent : need;
    f->at = side ? glay_unit_add(right == rtl ? out->float_across : glay_unit_zero(), offset, clamped)
                 : foot ? out->float_foot : glay_unit_add(out->float_top, offset, clamped);
    const GLAY_Unit line = side ? (right ? glay_unit_sub(glay_unit_sub(width, f->at, clamped), wide, clamped) : f->at)
        : foot != rtl ? glay_unit_sub(width, wide, clamped)
                      : glay_unit_zero();
    f->line = glay_unit_sub(line, from, clamped);
    if (side) {
      out->float_across = glay_unit_add(out->float_across, need, clamped);
      out->float_tall = glay_unit_max_of(out->float_tall, extent);
    }
    else {
      *added = need;
      if (foot) {
        out->float_foot = glay_unit_add(out->float_foot, need, clamped);
      }
      else {
        out->float_top = glay_unit_add(out->float_top, need, clamped);
      }
    }
    out->float_closed |= closes(gmark_css_computed_root(style, c->props.clear), &flow);
    for (size_t i = 0; r == GLAY_OK && i < w.refusal_count; i++) {
      r = glay__block_refusal_keep(c->a, &out->refusals, &out->refusal_count, &out->refusal_cap, NULL, w.refusals[i].feature, w.refusals[i].step, error);
    }
    *more = true;
  }
  c->a->free_fn(c->a->ctx, w.refusals);
  return r;
}
