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
 * Footnotes (CSS Generated Content for Paged Media 3, "Footnotes"; design.md section 18; those at the foot of a column: column_notes.h). The walk of the document notes each footnote and
 * makes its call (page_strings.c). Here the boxes of the footnotes that a page's calls are for are made, a tree for each page; and the room of
 * the page is shared between the document and the footnote area, in which what goes on from the page before is first.
 */

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/run.h>

#include "block_internal.h"
#include "break_internal.h"
#include "column_notes.h"
#include "multicol_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "page_internal.h"

#include <ghoti.io/math/basic.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The footnotes whose calls are on one page. Pages after it go on with them. */
struct GLAY_NoteGroup {
  size_t refs;
  GLAY_BoxTree * tree;           /* its root is the block container they are in */
  const GLAY_Box ** tops;        /* the box of each, NULL for one that has none */
  size_t count;
  GLAY_LayoutRefusal * refusals; /* what was refused in making them, of no box */
  size_t refusal_count, refusal_cap;
};

struct GLAY_NoteRest {
  GLAY_NoteGroup * group;
  GLAY_BreakToken * from; /* NULL: from its start */
};

static const GMARK_CSS_Flow kFlow = {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED};

struct GLAY_NoteStart {
  GLAY_Node node;
  int64_t value;
};

static const GLAY_Box * column_of(const GLAY_Context * c, size_t i);
static GLAY_Result outs_take(GLAY_Context * c, const GLAY_Fragment * f, GLAY_PageRecord * now, GLAY_Error * error);

/* ---- the counter ---- */

static int by_node(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const struct GLAY_NoteStart *)a)->node, y = (uintptr_t)((const struct GLAY_NoteStart *)b)->node;
  return (x > y) - (x < y);
}

bool glay__page_note_able(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  /* (In vertical text the end of a line says nothing of the height it takes.) */
  (void)style;
  return gmark_css_flow_axis(&c->icb_flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
}

const int64_t * glay__page_note_start(const GLAY_Context * c, GLAY_Node n) {
  const struct GLAY_NoteStart key = {n, 0};
  const struct GLAY_NoteStart * found =
      c->note_start_count ? (const struct GLAY_NoteStart *)bsearch(&key, c->note_starts, c->note_start_count, sizeof key, by_node) : NULL;
  return found ? &found->value : NULL;
}

void glay__page_note_counts(GLAY_Context * c, GLAY_Node n) {
  if (n == c->running_node && c->running_note != GLAY_NOTE_NONE) {
    glay__counters_footnote(c->counters, glay__page_note_start(c, n));
  }
}

typedef struct Reset {
  bool any;
  int64_t value;
} Reset;

/* The value a page context's `counter-reset` or `counter-set` gives `footnote`. */
static GLAY_Result reset_of(void * user, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  Reset * reset = (Reset *)user;
  (void)error;
  if (length == 8 && memcmp(name, "footnote", 8) == 0) {
    reset->any = true;
    reset->value = value;
  }
  return GLAY_OK;
}

/* "The footnote counter may be reset on each page", and its value "should depend on the position of the footnote element in the document tree, not where it is
   eventually placed" (2.7): the first footnote whose call is on a page after a page context has reset it begins from that. */
GLAY_Result glay__page_notes_paged(GLAY_Context * c, GLAY_Error * error) {
  struct GLAY_NoteStart * starts = NULL;
  size_t count = 0, notes = 0;
  uint32_t before = 0;
  for (size_t i = 0; i < c->page_name_count; i++) {
    notes += c->page_names[i].footnote;
  }
  if (!notes) {
    c->a->free_fn(c->a->ctx, c->note_starts);
    c->note_starts = NULL;
    c->note_start_count = 0;
    return GLAY_OK;
  }
  if (!(starts = (struct GLAY_NoteStart *)c->a->calloc_fn(c->a->ctx, notes, sizeof *starts))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory numbering footnotes", NULL);
  }
  for (size_t i = 0; i < c->page_name_count; i++) {
    const GLAY_PageName * one = &c->page_names[i];
    uint32_t page = one->place.page;
    if (!one->footnote || page <= before || page > c->page_box_count) {
      continue;
    }
    for (; page > before && !c->page_records[page - 1].resets_notes; page--) {
    }
    if (page > before) {
      starts[count].node = one->node;
      starts[count++].value = c->page_records[page - 1].notes_from;
    }
    before = one->place.page;
  }
  qsort(starts, count, sizeof *starts, by_node);
  bool same = count == c->note_start_count;
  for (size_t i = 0; same && i < count; i++) {
    same = starts[i].node == c->note_starts[i].node && starts[i].value == c->note_starts[i].value;
  }
  if (same) {
    c->a->free_fn(c->a->ctx, starts);
    return GLAY_OK;
  }
  c->a->free_fn(c->a->ctx, c->note_starts);
  c->note_starts = starts;
  c->note_start_count = count;
  c->refs_told = c->refs_off = true; /* the document's boxes are made again, and its pages laid out again */
  return GLAY_OK;
}

/* ---- which are a column's ---- */

/* The outermost footnote that the footnote `i` is in, or it: its call is where that one's is. */
static const GLAY_PageName * called(const GLAY_Context * c, size_t i) {
  const GLAY_PageName * one = &c->page_names[i];
  while (one->outer) {
    one = &c->page_names[one->outer - 1];
  }
  return one;
}

static bool wants_column(const GLAY_Context * c, size_t i) {
  return glay__is_keyword(gmark_css_computed_root(c->page_names[i].style, c->props.float_reference), "column");
}

/* The column flow in whose columns the footnote `i` is shown; NULL: at the foot of the page. That is where it is without `float-reference: column`
   and where its call is in no column. One with no call box is where its call would be: in the box that was being made at its anchor. */
static const GLAY_Box * column_of(const GLAY_Context * c, size_t i) {
  const GLAY_Box * box = called(c, i)->place.box ? called(c, i)->place.box : called(c, i)->place.around;
  if (!wants_column(c, i) || !box) {
    return NULL;
  }
  for (const GLAY_Box * p = box; glay_box_parent(p); p = glay_box_parent(p)) {
    /* (Of one with no call box, what it would be in may be the column flow itself.) */
    if (!called(c, i)->place.box && glay__multicol_flow(glay_box_parent(p)) == p && glay__multicol_on(&c->props, glay__block_style_of(glay_box_parent(p)))) {
      return p;
    }
    const GLAY_Box * around = glay_box_parent(p);
    if ((glay__box_out_of_flow(p) != GLAY_IN_FLOW && !glay__box_floats(p)) || glay__multicol_spans(&c->props, p)) {
      return NULL;
    }
    if (glay_box_parent(around) && glay__multicol_flow(glay_box_parent(around)) == around &&
        glay__multicol_on(&c->props, glay__block_style_of(glay_box_parent(around)))) {
      return around;
    }
  }
  return NULL;
}

/* ---- groups ---- */

static void group_unref(GLAY_Context * c, GLAY_NoteGroup * g) {
  if (!g || --g->refs) {
    return;
  }
  glay__gen_tree_drop(c, g->tree);
  c->a->free_fn(c->a->ctx, (void *)g->tops);
  c->a->free_fn(c->a->ctx, g->refusals);
  c->a->free_fn(c->a->ctx, g);
}

static void rest_free(GLAY_Context * c, GLAY_NoteRest * rest, size_t count) {
  for (size_t i = 0; i < count; i++) {
    glay_break_token_unref(rest[i].from);
    group_unref(c, rest[i].group);
  }
  c->a->free_fn(c->a->ctx, rest);
}

void glay__page_notes_free(GLAY_Context * c, GLAY_PageRecord * record) {
  rest_free(c, record->rest, record->rest_count);
  for (size_t i = 0; i < record->group_count; i++) {
    group_unref(c, record->groups[i]);
  }
  c->a->free_fn(c->a->ctx, record->groups);
  glay__gen_tree_drop(c, record->notes);
  record->rest = NULL;
  record->groups = NULL;
  record->notes = NULL;
  record->rest_count = record->group_count = 0;
}

/* What the footnotes of a page are laid out with, while its room is found. */
typedef struct Notes {
  GLAY_Context * c;
  const GLAY_Environment * env;
  const GMARK_CSS_Computed_Style * page; /* the page's style */
  GLAY_PageMargins * margins;            /* what it has of the page's record, and its refusals */
  GLAY_Unit width, height;               /* of the page area */
  const GLAY_Box * area;                 /* the footnote area's box, NULL while there is none */
  GLAY_NotesArea room;                   /* and its sizes */
  const GLAY_NoteRest * left;            /* what the page before left */
  size_t left_count;
  GLAY_PageCounters shown;               /* the counters of the page's context */
  size_t * own;                          /* the page's own footnotes, in `page_names` */
  size_t own_count;
  size_t own_cap;
  GLAY_NoteGroup * group;                /* the boxes of all of them, */
  size_t * grouped;                      /* which were these */
  size_t grouped_count;
  bool * clamped;
  GLAY_Error * error;
} Notes;

/* The footnotes before each of which the counters are set up. */
typedef struct Making {
  Notes * w;
  const size_t * names;
  GLAY_PageCounters seen;
} Making;

static GLAY_Result making_one(void * user, size_t i, GLAY_Error * error) {
  Making * m = (Making *)user;
  GLAY_Context * c = m->w->c;
  c->page_total_read = c->page_total_read || (i && glay__counters_pages_read(c->page_counters));
  glay__page_counters_free(c->a, &m->seen);
  /* (The page's own `footnote` is the document's: page_notes_paged().) */
  return glay__page_counters_running(c, c->page_names[m->names[i]].place.at - 1, &m->w->shown, "footnote", &m->seen, error);
}

/* Boxes for the footnotes `names`, the `count` elements of `list`, which are shown as that says. */
static GLAY_Result group_boxes(Notes * w, const size_t * names, const GLAY_RunningIn * list, size_t count, GLAY_NoteGroup ** out) {
  GLAY_Context * c = w->c;
  GMARK_CSS_Computed_Style * style = (GMARK_CSS_Computed_Style *)glay__mutable(glay_box_style(w->area));
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  const size_t refused = c->refusal_count;
  Making making = {w, names, {0}};
  GLAY_NoteGroup * g = (GLAY_NoteGroup *)c->a->calloc_fn(c->a->ctx, 1, sizeof *g);
  GLAY_BoxInit init;
  GLAY_Box * in = NULL;
  bool settable = false;
  size_t at = 0;
  GLAY_Result r;
  *out = NULL;
  if (!g || !(g->tops = (const GLAY_Box **)c->a->calloc_fn(c->a->ctx, count + 1, sizeof *g->tops))) {
    c->a->free_fn(c->a->ctx, g);
    return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory making footnotes", NULL);
  }
  g->refs = 1;
  g->count = count;
  if ((r = glay_box_tree_create(c->a, &c->limits, &g->tree, w->error)) != GLAY_OK) {
    group_unref(c, g);
    return r;
  }
  glay__box_tree_set_small(g->tree);
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->run_mode;
  init.style = gmark_css_computed_retain(style);
  init.style_version = glay_box_style_version(w->area);
  if ((r = glay_box_tree_append(g->tree, NULL, &init, &in, w->error)) != GLAY_OK) {
    gmark_css_computed_free(style);
  }
  else if ((r = glay__gen_container_check(c, c->tree->root(c->tree->user), GLAY_PSEUDO_PAGE_FOOTNOTES, style, &flow, &settable, w->error)) == GLAY_OK && settable) {
    r = glay__gen_running(c, in, list, count, making_one, &making, w->error);
    c->page_total_read = c->page_total_read || glay__counters_pages_read(c->page_counters);
  }
  glay__page_counters_free(c->a, &making.seen);
  for (size_t k = refused; r == GLAY_OK && k < c->refusal_count; k++) {
    r = glay__block_refusal_keep(c->a, &g->refusals, &g->refusal_count, &g->refusal_cap, NULL, c->refusals[k].feature, c->refusals[k].step, w->error);
  }
  c->refusal_count = refused < c->refusal_count ? refused : c->refusal_count;
  if (r != GLAY_OK) {
    group_unref(c, g);
    return r;
  }
  for (const GLAY_Box * b = in; b && at < count; b = glay__gen_next_in(b, in)) {
    for (size_t i = at; i < count && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE; i++) {
      if (glay_box_node(b) == list[i].node) {
        g->tops[i] = b;
        at = i + 1;
        break;
      }
    }
  }
  *out = g;
  return GLAY_OK;
}

/* The max-content size of `box`, a block, between the outsides of its margins; and with `least` its min-content size. */
static GLAY_Result widest(Notes * w, const GLAY_Box * box, double * out, double * least) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  GLAY_ConstraintSpace space;
  GLAY_MeasureResult * m = NULL;
  GLAY_Margin side[4];
  GLAY_Result r;
  memset(side, 0, sizeof side);
  glay_space_init(&space);
  space.flow = gmark_css_computed_flow(style);
  space.environment = w->env;
  space.fragmentainer.paged = true; /* (what is measured is for a page) */
  space.percent_inline.kind = GLAY_SIZE_DEFINITE;
  space.percent_inline.value = w->room.available;
  if ((glay_box_anonymous(box) ||
          (r = glay__read_margins(&w->c->props, style, &space.flow, w->room.available, &side[0], &side[1], &side[2], &side[3], w->clamped, w->error)) == GLAY_OK) &&
      (r = glay_measure(box, &space, &w->c->limits, w->c->a, &m, w->error)) == GLAY_OK) {
    *out = glay_unit_to_px(glay_measure_result_max_content(m)) + glay_unit_to_px(side[0].value) + glay_unit_to_px(side[1].value);
    if (least) {
      *least = glay_unit_to_px(glay_measure_result_min_content(m)) + glay_unit_to_px(side[0].value) + glay_unit_to_px(side[1].value);
    }
  }
  glay_measure_result_unref(m);
  return r;
}

/* "compact: ... If two or more footnotes could fit on the same line in the footnote area, they should be placed inline": so are those here that fit on one with
   the footnote before or after them, if they hold inline content alone. */
static GLAY_Result compact(Notes * w, const size_t * names, GLAY_RunningIn * list, const bool * may, size_t count) {
  GLAY_Context * c = w->c;
  GLAY_RunningIn * blocks = (GLAY_RunningIn *)c->a->calloc_fn(c->a->ctx, count, sizeof *blocks);
  GLAY_NoteGroup * g = NULL;
  double before = -1, space = -1;
  GLAY_Result r = blocks ? GLAY_OK : glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory making footnotes", NULL);
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    blocks[i].node = list[i].node;
    blocks[i].note = GLAY_NOTE_BLOCK;
  }
  r = r != GLAY_OK ? r : group_boxes(w, names, blocks, count, &g);
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    const GLAY_Box * box = g->tops[i];
    double now = -1;
    if (box && (list[i].note == GLAY_NOTE_INLINE || (may[i] && glay__inline_owner(&c->inl, box))) && (r = widest(w, box, &now, NULL)) != GLAY_OK) {
      break;
    }
    if (now >= 0 && before >= 0 && space < 0) {
      /* What is between two of them: what both take together beside what each does. */
      const GLAY_RunningIn two[2] = {{list[i - 1].node, GLAY_NOTE_INLINE, GLAY_PSEUDO_NONE}, {list[i].node, GLAY_NOTE_INLINE, GLAY_PSEUDO_NONE}};
      GLAY_NoteGroup * pair = NULL;
      double both = 0;
      if ((r = group_boxes(w, &names[i - 1], two, 2, &pair)) == GLAY_OK) {
        r = widest(w, glay_box_tree_root(pair->tree), &both, NULL);
      }
      group_unref(c, pair);
      space = both > now + before ? both - now - before : 0;
    }
    if (r == GLAY_OK && now >= 0 && before >= 0 && before + space + now <= glay_unit_to_px(w->room.available)) {
      list[i].note = list[i - 1].note = GLAY_NOTE_INLINE;
    }
    before = now;
  }
  group_unref(c, g);
  c->a->free_fn(c->a->ctx, blocks);
  return r;
}

/* Boxes for the footnotes `names`. */
static GLAY_Result group_make(Notes * w, const size_t * names, size_t count, GLAY_NoteGroup ** out) {
  GLAY_Context * c = w->c;
  GLAY_RunningIn * list = (GLAY_RunningIn *)c->a->calloc_fn(c->a->ctx, count + 1, sizeof *list);
  bool * may = (bool *)c->a->calloc_fn(c->a->ctx, count + 1, sizeof *may);
  bool any = false;
  GLAY_Result r = GLAY_OK;
  *out = NULL;
  if (!list || !may) {
    r = glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory making footnotes", NULL);
  }
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    const GMARK_CSS_Value * v = gmark_css_computed_root(c->page_names[names[i]].style, c->props.footnote_display);
    list[i].node = c->page_names[names[i]].node;
    list[i].note = glay__is_keyword(v, "inline") ? GLAY_NOTE_INLINE : GLAY_NOTE_BLOCK;
    may[i] = glay__is_keyword(v, "compact");
    any = any || may[i];
  }
  r = r == GLAY_OK && any && count > 1 ? compact(w, names, list, may, count) : r;
  r = r == GLAY_OK ? group_boxes(w, names, list, count, out) : r;
  c->a->free_fn(c->a->ctx, list);
  c->a->free_fn(c->a->ctx, may);
  return r;
}

/* ---- the footnote area ---- */

/* The box of the area, and its sizes; not before the page has a footnote: "the entire footnote area cannot be rendered on a page with no footnotes". */
static GLAY_Result area_make(Notes * w) {
  GLAY_Context * c = w->c;
  const GLAY_Unit size[2] = {c->paging->in->width, c->paging->in->height};
  const GLAY_Node root = c->tree->root(c->tree->user);
  const size_t refused = c->refusal_count;
  GMARK_CSS_Computed_Style * style = NULL;
  const GMARK_CSS_Value * floats;
  GMARK_CSS_Flow flow;
  GLAY_BoxInit init;
  GLAY_Box * box = NULL;
  uint64_t version = 0;
  GLAY_Result r = GLAY_OK;
  if (w->area) {
    return GLAY_OK;
  }
  if ((r = c->tree->page_style(c->tree->user, &c->paging->context, GLAY_PSEUDO_PAGE_FOOTNOTES, size, w->page, &style, &version, w->error)) != GLAY_OK) {
    return r;
  }
  if (!style) {
    return glay__gen_fail(w->error, GLAY_ERR_INVALID, "The styled tree gave the footnote area of a page no style", "page_style");
  }
  flow = gmark_css_computed_flow(style);
  floats = gmark_css_computed_root(style, c->inl.p.float_);
  /* (`float: bottom` is what the text's own example says of it, and where it is without one; `top` is the other edge of the page area.) */
  if (gmark_css_flow_axis(&flow, true) != GMARK_CSS_AXIS_HORIZONTAL) {
    r = glay__gen_refuse(c, root, GLAY_PSEUDO_PAGE_FOOTNOTES, "a footnote area of vertical text", "7.Z5b", w->error);
  }
  else if ((!glay__is_keyword(floats, "none") && !glay__is_keyword(floats, "bottom") && !glay__is_keyword(floats, "block-end") && !glay__is_keyword(floats, "top") &&
               !glay__is_keyword(floats, "block-start")) ||
           glay__position(&c->props, style) != GLAY_POSITION_STATIC) {
    r = glay__gen_refuse(c, root, GLAY_PSEUDO_PAGE_FOOTNOTES, "a footnote area that is positioned, or floated to a side", "7.Z5b", w->error);
  }
  if (r != GLAY_OK || (r = glay_box_tree_create(c->a, &c->limits, &w->margins->now.notes, w->error)) != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  glay__box_tree_set_small(w->margins->now.notes);
  memset(&init, 0, sizeof init);
  init.node = root;
  init.pseudo = GLAY_PSEUDO_PAGE_FOOTNOTES;
  init.mode = &c->page.page;
  init.style = style;
  init.style_version = version;
  if ((r = glay_box_tree_append(w->margins->now.notes, NULL, &init, &box, w->error)) != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  w->area = box;
  r = glay__page_notes_room(c, w->env, w->margins, box, w->width, w->height, &w->room, w->clamped, w->error);
  for (size_t k = refused; r == GLAY_OK && k < c->refusal_count; k++) {
    r = glay__block_refusal_keep(c->a, &w->margins->refusals, &w->margins->refusal_count, &w->margins->refusal_cap, box, c->refusals[k].feature, c->refusals[k].step, w->error);
  }
  c->refusal_count = refused < c->refusal_count ? refused : c->refusal_count;
  return r;
}

/* One part of what is in the area: a page's footnotes, or what is left of them. */
typedef struct Part {
  GLAY_NoteGroup * group;
  const GLAY_BreakToken * from;
  GLAY_LayoutResult * laid; /* NULL: nothing of it is on the page */
  GLAY_Unit at;
} Part;

typedef struct Filled {
  Part * parts;
  size_t count;
  GLAY_Unit used;  /* the height of the content */
  GLAY_Unit outer; /* that of the area, with its margins; 0 where nothing is in it */
  bool whole;      /* nothing is left for the next page */
} Filled;

static void filled_free(Notes * w, Filled * f) {
  for (size_t i = 0; i < f->count; i++) {
    glay_layout_result_unref(f->parts[i].laid);
  }
  w->c->a->free_fn(w->c->a->ctx, f->parts);
  memset(f, 0, sizeof *f);
}

/* Whether no content is in what there is of `f`. (A box that has none is there with its height.) */
static bool nothing_in(const GLAY_Fragment * f) {
  if (!glay_fragment_child_count(f) && glay_fragment_box(f) && !glay_box_first_child(glay_fragment_box(f))) {
    return false;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    if (!glay_fragment_box(k) || !glay_fragment_break_token(k) || !nothing_in(k)) {
      return false;
    }
  }
  return true;
}

static GLAY_Result part_lay(Notes * w, Part * p, GLAY_Unit at, GLAY_Unit room) {
  const GLAY_Box * box = glay_box_tree_root(p->group->tree);
  GLAY_ConstraintSpace space;
  GLAY_BreakPoint * better;
  GLAY_Result r;
  glay_space_init(&space);
  space.flow = gmark_css_computed_flow((const GMARK_CSS_Computed_Style *)glay_box_style(box));
  space.environment = w->env;
  space.available_inline.kind = space.percent_inline.kind = GLAY_SIZE_DEFINITE;
  space.available_inline.value = space.percent_inline.value = w->room.width;
  space.fixed_inline = space.available_inline;
  space.percent_block.kind = w->room.given ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
  space.percent_block.value = w->room.height;
  if ((r = glay__fragmentainer_enter(&space, GLAY_FRAGMENTATION_PAGE, room, 0, 0, p->from, &w->c->limits, w->error)) != GLAY_OK) {
    return r;
  }
  space.fragmentainer.block_offset = at; /* it is after what went on from the page before */
  for (int turn = 0; turn < 2; turn++) {
    GLAY_LayoutResult * res = NULL;
    if ((r = p->from ? glay_resume(box, &space, p->from, &w->c->limits, w->c->a, &res, w->error)
                     : glay_layout(box, &space, &w->c->limits, w->c->a, &res, w->error)) != GLAY_OK) {
      return r;
    }
    better = turn ? NULL : glay__fragmentainer_better(res);
    space.stop_at = better;
    glay_layout_result_unref(p->laid);
    p->laid = res; /* (`better` is of it) */
    if (!better) {
      break;
    }
  }
  p->at = at;
  return r;
}

/* Where the last line of `f`, which is at `y`, or the last box in it that has nothing in it ends. */
static double content_end(const GLAY_Fragment * f, double y) {
  const size_t count = glay_fragment_child_count(f);
  double end = !glay_fragment_box(f) || !count ? y + glay_unit_to_px(glay_fragment_size_in(f, &kFlow).block_size) : 0;
  for (size_t i = 0; glay_fragment_box(f) && i < count; i++) {
    double dx = 0, dy = 0;
    glay__fragment_child_origin(f, i, &dx, &dy);
    end = gmath_fmax(end, content_end(glay_fragment_child(f, i), y + dy));
  }
  return end;
}

/* "a block-level box in the page area": the width of an area whose `width`, `min-width` or `max-width` is of its content, with the first `count` of
   `parts` in it (CSS Sizing 3: `fit-content` is the max-content size, no more than the room there is and no less than the min-content size). */
static GLAY_Result width_for(Notes * w, const Part * parts, size_t count) {
  double most = 0, least = 0;
  GLAY_Unit of[3], width;
  for (size_t i = 0; i < count; i++) {
    double a = 0, b = 0;
    const GLAY_Result r = widest(w, glay_box_tree_root(parts[i].group->tree), &a, &b);
    if (r != GLAY_OK) {
      return r;
    }
    most = gmath_fmax(most, a);
    least = gmath_fmax(least, b);
  }
  for (int i = 0; i < 3; i++) {
    const GLAY_NotesSize * s = &w->room.across[i];
    double v = s->kind == GLAY_SV_MIN_CONTENT ? least : most;
    if (s->kind == GLAY_SV_FIT_CONTENT || s->kind == GLAY_SV_FIT_CONTENT_FN) {
      v = gmath_fmin(most, gmath_fmax(least, glay_unit_to_px(s->kind == GLAY_SV_FIT_CONTENT ? w->room.available : s->length)));
    }
    of[i] = s->length;
    if (s->kind != GLAY_SV_LENGTH && glay__size_is_intrinsic(s->kind)) {
      (void)glay_unit_from_px(v, &of[i], w->clamped);
    }
  }
  width = w->room.across[0].kind == GLAY_SV_AUTO ? w->room.available : of[0];
  if (w->room.across[2].kind != GLAY_SV_AUTO && w->room.across[2].kind != GLAY_SV_NONE) {
    width = glay_unit_min_of(width, of[2]);
  }
  if (w->room.across[1].kind != GLAY_SV_AUTO) {
    width = glay_unit_max_of(width, of[1]);
  }
  w->room.width = width;
  return GLAY_OK;
}

/* Lay what the page before left, and `group` (NULL: nothing), out in the area where the area has `outer` of the page's height, which it may have all of (`lifted`): "The
   'max-height' property on the footnote area limits the size of this area, unless the page contains only footnotes". There something is always taken, and else
   what has no room for its first line waits. */
static GLAY_Result fill_parts(Notes * w, GLAY_NoteGroup * group, size_t wide, GLAY_Unit outer, bool lifted, Filled * out) {
  const GLAY_Unit zero = glay_unit_zero(), least = glay__least_progress(w->env);
  GLAY_Unit room = glay_unit_sub(outer, w->room.outside, w->clamped);
  GLAY_Result r = GLAY_OK;
  memset(out, 0, sizeof *out);
  out->whole = true;
  if (w->room.has_most && !lifted) {
    room = glay_unit_min_of(room, w->room.most);
  }
  if (w->room.given) {
    room = glay_unit_min_of(room, w->room.height);
  }
  room = lifted ? glay_unit_max_of(room, least) : room;
  if (!(out->parts = (Part *)w->c->a->calloc_fn(w->c->a->ctx, w->left_count + 1, sizeof *out->parts))) {
    return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory laying footnotes out", NULL);
  }
  for (size_t i = 0; i < w->left_count + (group != NULL); i++) {
    out->parts[i].group = i < w->left_count ? w->left[i].group : group;
    out->parts[i].from = i < w->left_count ? w->left[i].from : NULL;
    out->count++;
  }
  if (w->room.content_wide) {
    r = width_for(w, out->parts, wide < out->count ? wide : out->count);
  }
  for (size_t i = 0; r == GLAY_OK && i < out->count && out->whole; i++) {
    Part * p = &out->parts[i];
    const bool first = glay_unit_cmp(out->used, zero) == 0, may_wait = !first || (!lifted && i >= w->left_count);
    const GLAY_LayoutOutputs * o;
    const GLAY_Fragment * f;
    GLAY_Unit height;
    if (glay_unit_cmp(room, out->used) < 0) {
      out->whole = false; /* (where nothing is left, one that takes no height still has room) */
      break;
    }
    if ((r = part_lay(w, p, out->used, room)) != GLAY_OK) {
      break;
    }
    f = glay_layout_result_fragment(p->laid);
    o = glay_layout_result_outputs(p->laid);
    out->whole = !glay_fragment_break_token(f);
    height = glay_fragment_size(f).block_size;
    if (!(lifted && first) && (glay_unit_cmp(glay_unit_add(out->used, height, w->clamped), room) > 0 || (!out->whole && nothing_in(f)) ||
                                (may_wait && !out->whole && (o->avoided || (o->break_appeal != GLAY_BREAK_APPEAL_PERFECT && o->break_appeal != GLAY_BREAK_APPEAL_LAST_RESORT))))) {
      glay_layout_result_unref(p->laid);
      p->laid = NULL;
      out->whole = false;
      break;
    }
    if (!out->whole) {
      /* What goes on fills its fragmentainer, which is then no higher than what there is to see. */
      GLAY_Unit end = glay_unit_zero();
      (void)glay_unit_from_px(content_end(f, 0), &end, w->clamped);
      if (glay_unit_cmp(end, least) >= 0 && glay_unit_cmp(end, height) < 0) {
        if ((r = part_lay(w, p, out->used, glay_unit_add(out->used, end, w->clamped))) != GLAY_OK) {
          break;
        }
        height = glay_fragment_size(glay_layout_result_fragment(p->laid)).block_size;
        out->whole = !glay_fragment_break_token(glay_layout_result_fragment(p->laid));
      }
    }
    out->used = glay_unit_add(out->used, height, w->clamped);
    out->outer = glay_unit_from_raw(1, NULL);
  }
  if (glay_unit_cmp(out->outer, zero) > 0) {
    GLAY_Unit content = w->room.given ? w->room.height : glay_unit_max_of(out->used, w->room.least);
    out->used = content;
    out->outer = glay_unit_add(content, w->room.outside, w->clamped);
  }
  if (r != GLAY_OK) {
    filled_free(w, out);
  }
  return r;
}

/* fill_parts(), the width being of what is in the area: of fewer parts than there are where the last of them wait for a later page. */
static GLAY_Result fill(Notes * w, GLAY_NoteGroup * group, GLAY_Unit outer, bool lifted, Filled * out) {
  size_t wide = SIZE_MAX;
  for (;;) {
    size_t laid = 0;
    const GLAY_Result r = fill_parts(w, group, wide, outer, lifted, out);
    if (r != GLAY_OK || !w->room.content_wide) {
      return r;
    }
    for (size_t i = 0; i < out->count; i++) {
      laid += out->parts[i].laid != NULL;
    }
    if (!laid || laid >= (wide < out->count ? wide : out->count)) {
      return r;
    }
    wide = laid;
    filled_free(w, out);
  }
}

/* ---- where the calls are ---- */

/* Of one of the page's own footnotes. All are distances from the top of the page area, px. */
typedef struct Call {
  size_t own;         /* which */
  uint64_t at;        /* the point of its call in the walk */
  const GLAY_Box * box;
  double top, bottom; /* of what a break would have to be before: the line it is on */
  double paragraph;   /* the top of the block container the line is in */
  uint64_t nearest;   /* with no box: the last point before it that was seen */
  bool seen;
  int policy;         /* 0: `auto`, 1: `line`, 2: `block` */
} Call;

typedef struct Look {
  const Notes * w;
  Call * calls;
  size_t count;
  double first, last; /* the top of the first and the bottom of the last thing on the page */
  double top, bottom, paragraph;
  bool by_box; /* the calls are sorted by their boxes, and only whether each is seen is asked: of a column, among all that are left */
} Look;

static int by_call_box(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const Call *)a)->box, y = (uintptr_t)((const Call *)b)->box;
  return (x > y) - (x < y);
}

static void look_box(Look * k, const GLAY_Box * box) {
  if (k->by_box) {
    size_t low = 0, high = k->count;
    while (low < high) { /* the first of its calls: a footnote and those in it have one */
      const size_t mid = low + (high - low) / 2;
      if ((uintptr_t)k->calls[mid].box < (uintptr_t)box) {
        low = mid + 1;
      }
      else {
        high = mid;
      }
    }
    for (; low < k->count && k->calls[low].box == box; low++) {
      k->calls[low].seen = true;
    }
    return;
  }
  const uint64_t at = glay__box_point(box, false);
  for (size_t i = 0; i < k->count; i++) {
    Call * c = &k->calls[i];
    const bool mine = c->box == box;
    if (mine ? !c->seen : !c->box && at <= c->at && at >= c->nearest) {
      c->seen = mine;
      c->nearest = at;
      c->top = k->top;
      c->bottom = k->bottom;
      c->paragraph = k->paragraph;
    }
  }
}

static void look_run(void * user, const GLAY_Box * box, double x, double y, double width, double height) {
  (void)x, (void)y, (void)width, (void)height;
  look_box((Look *)user, box);
}

/* `held`: it is in a line, or in what is not divided, which a break is before or after as a whole. What is positioned is where the page's size puts it, and no break
   moves it: a call in it is as one in a line that is the first on the page. */
static void look(Look * k, const GLAY_Fragment * f, double y, bool held) {
  const GLAY_Box * box = glay_fragment_box(f);
  const size_t count = glay_fragment_child_count(f);
  const double height = glay_unit_to_px(glay_fragment_size_in(f, &kFlow).block_size);
  const double top = k->top, bottom = k->bottom, paragraph = k->paragraph;
  if (box && glay__box_out_of_flow(box) != GLAY_IN_FLOW && !glay__box_floats(box)) {
    held = true;
    k->top = -HUGE_VAL;
    k->bottom = 0;
  }
  else if (!held) {
    k->top = y;
    k->bottom = y + height;
  }
  if ((!box || !count) && height > 0 && k->top > -HUGE_VAL) {
    k->first = k->top < k->first ? k->top : k->first;
    k->last = k->bottom > k->last ? k->bottom : k->last;
  }
  if (box) {
    if (!held) {
      k->paragraph = y;
    }
    if (!count || glay__inline_atomic(&k->w->c->inl, box)) {
      look_box(k, box);
    }
  }
  else {
    glay__inline_text_runs(f, look_run, k);
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_Fragment * child = glay_fragment_child(f, i);
    double dx = 0, dy = 0;
    glay__fragment_child_origin(f, i, &dx, &dy);
    look(k, child, y + dy, held || !box);
  }
  k->top = top;
  k->bottom = bottom;
  k->paragraph = paragraph;
}

static int by_line(const void * a, const void * b) {
  const Call * x = (const Call *)a, * y = (const Call *)b;
  return (x->bottom > y->bottom) - (x->bottom < y->bottom);
}

/* ---- how the room is shared ---- */

/* The page's own footnotes, those whose calls are on it as `on`, its page area, has them. */
static GLAY_Result own_find(Notes * w, const GLAY_Fragment * on) {
  GLAY_Context * c = w->c;
  const uint32_t number = c->paging->in->number;
  const uint64_t at = glay__page_counters_point(c, on);
  GLAY_PageCounters after = {0};
  bool same = true;
  GLAY_Result r = glay__page_names_find(c, on, w->error);
  w->own_count = 0;
  for (size_t i = 0; r == GLAY_OK && i < c->page_name_count; i++) {
    if (!c->page_names[i].footnote || c->page_names[i].place.page != number || column_of(c, i)) {
      continue;
    }
    if (w->own_count == w->own_cap) {
      const size_t cap = w->own_cap ? 2 * w->own_cap : 16;
      size_t * grown = (size_t *)c->a->realloc_fn(c->a->ctx, w->own, cap * sizeof *grown);
      if (!grown) {
        return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory finding the footnotes of a page", NULL);
      }
      w->own = grown;
      w->own_cap = cap;
    }
    w->own[w->own_count++] = i;
  }
  if (r != GLAY_OK || (!w->own_count && !w->left_count) || (r = area_make(w)) != GLAY_OK) {
    return r;
  }
  glay__page_counters_free(c->a, &w->shown);
  r = glay__page_counters_step(c, at, number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2].after : NULL, w->page, &after, &w->shown, w->error);
  glay__page_counters_free(c->a, &after);
  same = w->own_count == w->grouped_count && (!w->own_count || memcmp(w->own, w->grouped, w->own_count * sizeof *w->own) == 0);
  if (r != GLAY_OK || same) {
    return r;
  }
  group_unref(c, w->group);
  w->group = NULL;
  c->a->free_fn(c->a->ctx, w->grouped);
  w->grouped_count = 0;
  if (!(w->grouped = (size_t *)c->a->malloc_fn(c->a->ctx, (w->own_count + 1) * sizeof *w->grouped))) {
    return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory finding the footnotes of a page", NULL);
  }
  if (w->own_count) {
    memcpy(w->grouped, w->own, w->own_count * sizeof *w->own);
    r = group_make(w, w->own, w->own_count, &w->group);
  }
  w->grouped_count = r == GLAY_OK ? w->own_count : 0;
  return r;
}

/* Lay the area out as if only the first `lines` of the calls were on the page. */
static GLAY_Result fill_to(Notes * w, const Call * calls, size_t count, size_t lines, GLAY_Unit outer, Filled * out, GLAY_NoteGroup ** group) {
  size_t * names, n = 0;
  GLAY_Result r = GLAY_OK;
  *group = NULL;
  if (lines == count && w->group) {
    w->group->refs++;
    *group = w->group;
    return fill(w, *group, outer, false, out);
  }
  if (!(names = (size_t *)w->c->a->calloc_fn(w->c->a->ctx, count + 1, sizeof *names))) {
    return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory sharing the room of a page", NULL);
  }
  for (size_t i = 0; i < w->own_count; i++) {
    bool is = false;
    for (size_t k = 0; k < lines && !is; k++) {
      is = calls[k].own == i;
    }
    if (is) {
      names[n++] = w->own[i];
    }
  }
  r = n ? group_make(w, names, n, group) : GLAY_OK;
  w->c->a->free_fn(w->c->a->ctx, names);
  return r != GLAY_OK ? r : fill(w, *group, outer, false, out);
}

typedef struct LastIn {
  const GLAY_NoteGroup * g;
  size_t most;
} LastIn;

static void last_run(void * user, const GLAY_Box * box, double x, double y, double width, double height) {
  LastIn * l = (LastIn *)user;
  (void)x, (void)y, (void)width, (void)height;
  for (; box; box = glay_box_parent(box)) {
    for (size_t i = l->most; i < l->g->count; i++) {
      l->most = l->g->tops[i] == box ? i + 1 : l->most;
    }
  }
}

/* The last of the footnotes of `g` of which something is in `f`, from 1; 0: none. */
static size_t last_in(const GLAY_Fragment * f, const GLAY_NoteGroup * g) {
  LastIn l = {g, 0};
  if (glay_fragment_box(f)) {
    last_run(&l, glay_fragment_box(f), 0, 0, 0, 0);
  }
  else {
    glay__inline_text_runs(f, last_run, &l);
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const size_t in = last_in(glay_fragment_child(f, i), g);
    l.most = in > l.most ? in : l.most;
  }
  return l.most;
}

/* Whether the first `lines` calls may be on the page when the area is `f`: what is not in it "may [be placed] on a later page" where `footnote-policy` is `auto`. Of the text's
   freedom this is what is made: a footnote goes on at the next page only if it begins on this one, unless one from the page before is not at its end
   yet, and then it waits its turn. */
static bool may_stay(const Notes * w, const Call * calls, size_t count, size_t lines, const Filled * f, const GLAY_NoteGroup * g) {
  const Part * own = g && f->count ? &f->parts[f->count - 1] : NULL;
  const bool waits = w->left_count && (!f->parts[w->left_count - 1].laid || glay_fragment_break_token(glay_layout_result_fragment(f->parts[w->left_count - 1].laid)));
  size_t shown = own && own->laid ? last_in(glay_layout_result_fragment(own->laid), g) : 0;
  bool begun = shown > 0;
  if (f->whole) {
    return true;
  }
  if (begun && g->tops[shown - 1] && !glay__inline_level(&w->c->inl, g->tops[shown - 1])) {
    /* (Of a footnote that is a block it is known whether it is at its end.) */
    const GLAY_Fragment * in = glay_layout_result_fragment(own->laid);
    for (size_t i = 0; i < glay_fragment_child_count(in); i++) {
      if (glay_fragment_box(glay_fragment_child(in, i)) == g->tops[shown - 1] && !glay_fragment_break_token(glay_fragment_child(in, i))) {
        begun = false;
      }
    }
  }
  shown -= begun; /* so many are there whole */
  bool started = false, lacks = false;
  for (size_t i = 0, k = 0; i < w->own_count; i++) {
    const Call * c = NULL;
    for (size_t j = 0; j < lines && !c; j++) {
      c = calls[j].own == i ? &calls[j] : NULL;
    }
    if (!c) {
      continue;
    }
    started = started || (c->bottom == calls[lines - 1].bottom && k < shown + begun);
    /* (A line that is the first on the page is on it whatever is not.) */
    if (k++ < shown || c->top <= calls[count].top) {
      continue;
    }
    if (c->policy || (!waits && c->bottom < calls[lines - 1].bottom)) {
      return false;
    }
    lacks = true;
  }
  return !lacks || waits || started;
}

static double px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

static GLAY_Unit units(const Notes * w, double v) {
  GLAY_Unit u = glay_unit_zero();
  (void)glay_unit_from_px(v > 0 ? v : 0, &u, w->clamped);
  return u;
}

/* Where the calls of the page's own footnotes (or a column's: `by_box`, found by their boxes alone) are on `on`, in `k->calls` by the lines they are on, the caller's to free; after them is one whose `top` is
   that of the first thing there. */
static GLAY_Result calls_find(Notes * w, const GLAY_Fragment * on, bool by_box, Look * k) {
  GLAY_Context * c = w->c;
  static const char * const policies[] = {"line", "block"};
  memset(k, 0, sizeof *k);
  k->w = w;
  k->count = w->own_count;
  k->first = HUGE_VAL;
  if (!(k->calls = (Call *)c->a->calloc_fn(c->a->ctx, w->own_count + 1, sizeof *k->calls))) {
    return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory sharing the room of a page", NULL);
  }
  for (size_t i = 0; i < w->own_count; i++) {
    const GLAY_PageName * one = &c->page_names[w->own[i]];
    const GMARK_CSS_Value * policy = gmark_css_computed_root(one->style, c->props.footnote_policy);
    const GLAY_PageName * outer = called(c, w->own[i]);
    k->calls[i].own = i;
    k->calls[i].at = outer->place.at;
    k->calls[i].box = outer->place.box && (by_box || glay_box_first_child(outer->place.box)) ? outer->place.box : NULL;
    for (int p = 0; p < 2; p++) {
      k->calls[i].policy = glay__is_keyword(policy, policies[p]) ? p + 1 : k->calls[i].policy;
    }
  }
  look(k, on, 0, false);
  qsort(k->calls, k->count, sizeof *k->calls, by_line);
  k->calls[k->count].top = k->first;
  return GLAY_OK;
}

/* The room the document is to have instead of `had`, in which its part is `on`, in `*next`; `had` itself: it stands. `*last`: where that part ends. */
static GLAY_Result share(Notes * w, const GLAY_Fragment * on, GLAY_Unit had, GLAY_Unit * next, double * last) {
  GLAY_Context * c = w->c;
  const double one = 1.0 / GLAY_UNIT_PER_PX;
  Look k;
  Filled f;
  GLAY_NoteGroup * g = NULL;
  size_t low = 0, high, stay;
  double down = 0;
  bool fits;
  GLAY_Result r;
  *next = had;
  if ((r = calls_find(w, on, false, &k)) != GLAY_OK) {
    return r;
  }
  *last = k.last;
  /* It stands if the footnotes have room below it. */
  if ((r = fill_to(w, k.calls, k.count, k.count, units(w, px(w->height) - gmath_fmax(px(had), k.last)), &f, &g)) != GLAY_OK) {
    goto done;
  }
  fits = f.whole;
  filled_free(w, &f);
  if (fits) {
    goto done;
  }
  /* The most of its calls whose footnotes have room under the last of them. */
  high = k.count;
  while (low < high) {
    const size_t mid = low + (high - low + 1) / 2;
    group_unref(c, g);
    if ((r = fill_to(w, k.calls, k.count, mid, units(w, px(w->height) - k.calls[mid - 1].bottom), &f, &g)) != GLAY_OK) {
      goto done;
    }
    low = f.whole ? mid : low;
    high = f.whole ? high : mid - 1;
    filled_free(w, &f);
  }
  /* And those after them that may stay. */
  for (stay = low; stay < k.count; stay++) {
    bool may;
    group_unref(c, g);
    if ((r = fill_to(w, k.calls, k.count, stay + 1, units(w, px(w->height) - k.calls[stay].bottom), &f, &g)) != GLAY_OK) {
      goto done;
    }
    may = may_stay(w, k.calls, k.count, stay + 1, &f, g);
    filled_free(w, &f);
    if (!may && !(stay + 1 < k.count && k.calls[stay + 1].bottom == k.calls[stay].bottom)) {
      break;
    }
  }
  while (stay > low && stay < k.count && k.calls[stay].bottom == k.calls[stay - 1].bottom) {
    stay--; /* (a line stays whole or not at all) */
  }
  if (stay > low) {
    /* What they leave, for the area may not take all there is under them. */
    group_unref(c, g);
    if ((r = fill_to(w, k.calls, k.count, stay, units(w, px(w->height) - k.calls[stay - 1].bottom), &f, &g)) != GLAY_OK) {
      goto done;
    }
    down = gmath_fmax(k.calls[stay - 1].bottom, px(w->height) - px(f.outer));
    down = stay < k.count ? gmath_fmin(down, k.calls[stay].bottom - one) : down;
    filled_free(w, &f);
  }
  else {
    group_unref(c, g);
    if ((r = fill_to(w, k.calls, k.count, low, w->height, &f, &g)) != GLAY_OK) {
      goto done;
    }
    down = px(w->height) - px(f.outer);
    filled_free(w, &f);
    if (low < k.count) {
      const Call * cut = &k.calls[low];
      double before = cut->bottom;
      for (size_t i = low; i < k.count && k.calls[i].bottom == cut->bottom; i++) {
        /* "a forced page break is introduced before the paragraph that contains the footnote", if that is not where the page begins. */
        before = k.calls[i].policy == 2 && k.calls[i].paragraph > k.first ? gmath_fmin(before, k.calls[i].paragraph) : before;
      }
      down = gmath_fmin(down, before < cut->bottom ? before : before - one); /* (nothing of a paragraph is in no room, and what is above it is whole) */
    }
  }
  if (down < px(had)) {
    *next = units(w, down);
  }
done:
  group_unref(c, g);
  c->a->free_fn(c->a->ctx, k.calls);
  return r;
}

GLAY_Result glay__page_notes_settle(GLAY_Context * c, const GLAY_Environment * env, const GMARK_CSS_Computed_Style * style, GLAY_Unit width, GLAY_Unit height,
    bool spread, bool document, GLAY_PageMargins * margins, GLAY_LayoutResult ** out, GLAY_Unit * room, bool * clamped, GLAY_Error * error) {
  const uint32_t number = c->paging->in->number;
  const GLAY_PageRecord * before = number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2] : NULL;
  GLAY_LayoutResult * res = NULL;
  Reset reset = {false, 0};
  Filled f;
  Notes w;
  GLAY_Unit had = height;
  double last = 0;
  bool alone = !document;
  GLAY_Result r = glay__counters_named(gmark_css_computed_root(style, c->props.counter_reset), reset_of, &reset, error);
  r = r != GLAY_OK ? r : glay__counters_named(gmark_css_computed_root(style, c->props.counter_set), reset_of, &reset, error);
  margins->now.resets_notes = reset.any;
  margins->now.notes_from = reset.value;
  memset(&w, 0, sizeof w);
  memset(&f, 0, sizeof f);
  w.c = c;
  w.env = env;
  w.page = style;
  w.margins = margins;
  w.width = width;
  w.height = height;
  w.left = before ? before->rest : NULL;
  w.left_count = before ? before->rest_count : 0;
  w.clamped = clamped;
  w.error = error;
  if (r == GLAY_OK && w.left_count && document) {
    if ((r = area_make(&w)) == GLAY_OK && (r = fill(&w, NULL, height, false, &f)) == GLAY_OK) {
      had = glay_unit_max_of(glay_unit_sub(height, f.outer, clamped), glay__least_progress(env));
      filled_free(&w, &f);
    }
  }
  for (uint64_t round = 0; r == GLAY_OK && document; round++) {
    GLAY_Unit next = had;
    glay_layout_result_unref(res);
    res = NULL;
    if ((r = glay__page_area(c, env, width, had, spread, false, c->paging->in->after, &res, error)) != GLAY_OK ||
        (r = own_find(&w, glay_layout_result_fragment(res))) != GLAY_OK || (!w.own_count && !w.left_count) ||
        (r = share(&w, glay_layout_result_fragment(res), had, &next, &last)) != GLAY_OK) {
      break;
    }
    if (!round && w.left_count && last > glay_unit_to_px(had) + 1.0 / 32 && glay_unit_cmp(had, height) < 0) {
      /* What the document goes on with has no room beside what is left of the footnotes: it waits, and the page has footnotes alone. */
      glay_layout_result_unref(res);
      res = NULL;
      alone = true;
      break;
    }
    if (glay_unit_cmp(next, had) >= 0 || round >= c->limits.max_restarts) {
      break; /* (each time there is less room for the document than before, so it ends) */
    }
    had = next;
  }
  if (r == GLAY_OK && alone && (w.left_count || c->page_name_count)) {
    last = 0;
    r = own_find(&w, NULL);
  }
  alone = alone || (w.left_count && before->ended);
  if (r == GLAY_OK && (w.own_count || w.left_count)) {
    GLAY_PageRecord * now = &margins->now;
    const GLAY_Unit outer = alone ? height : units(&w, glay_unit_to_px(height) - gmath_fmax(glay_unit_to_px(had), last));
    if ((r = fill(&w, w.group, outer, alone, &f)) != GLAY_OK) {
      goto done;
    }
    now->groups = (GLAY_NoteGroup **)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *now->groups);
    now->rest = (GLAY_NoteRest *)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *now->rest);
    margins->noted = (GLAY_LayoutResult **)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *margins->noted);
    margins->noted_at = (GLAY_Unit *)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *margins->noted_at);
    if (!now->groups || !now->rest || !margins->noted || !margins->noted_at) {
      r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the footnotes of a page", NULL);
      goto done;
    }
    margins->notes_height = f.used;
    margins->notes_width = w.room.width;
    margins->notes_content_wide = w.room.content_wide;
    margins->notes_at_top = w.room.top;
    margins->notes_above = w.room.top && f.count && glay_unit_cmp(f.outer, glay_unit_zero()) > 0 ? f.outer : glay_unit_zero();
    for (size_t i = 0; r == GLAY_OK && i < f.count; i++) {
      Part * p = &f.parts[i];
      const GLAY_BreakToken * token = p->laid ? glay_fragment_break_token(glay_layout_result_fragment(p->laid)) : p->from;
      if (!p->laid || token) {
        now->rest[now->rest_count].group = p->group;
        p->group->refs++;
        now->rest[now->rest_count++].from = token ? glay_break_token_ref((GLAY_BreakToken *)glay__mutable(token)) : NULL;
      }
      if (!p->laid) {
        continue;
      }
      now->groups[now->group_count++] = p->group;
      p->group->refs++;
      margins->noted[margins->noted_count] = glay_layout_result_ref(p->laid);
      margins->noted_at[margins->noted_count++] = p->at;
      for (size_t k = 0; r == GLAY_OK && !p->from && k < p->group->refusal_count; k++) {
        r = glay__block_refusal_keep(c->a, &margins->refusals, &margins->refusal_count, &margins->refusal_cap, w.area, p->group->refusals[k].feature,
            p->group->refusals[k].step, error);
      }
      for (size_t k = 0; r == GLAY_OK && k < glay_layout_result_outputs(p->laid)->refusal_count; k++) {
        const GLAY_LayoutRefusal * one = &glay_layout_result_outputs(p->laid)->refusals[k];
        r = glay__block_refusal_keep(c->a, &margins->refusals, &margins->refusal_count, &margins->refusal_cap, one->box, one->feature, one->step, error);
      }
    }
  }
done:
  if (r == GLAY_OK && res) {
    r = outs_take(c, glay_layout_result_fragment(res), &margins->now, error);
  }
  filled_free(&w, &f);
  group_unref(c, w.group);
  glay__page_counters_free(c->a, &w.shown);
  c->a->free_fn(c->a->ctx, w.own);
  c->a->free_fn(c->a->ctx, w.grouped);
  if (r != GLAY_OK) {
    glay_layout_result_unref(res);
    res = NULL;
  }
  *out = res;
  *room = had;
  return r;
}

/* ---- at the foot of a column ---- */

struct GLAY_ColumnGroup {
  GLAY_NoteGroup * group;
  size_t * names;
  size_t count;
  uint64_t style; /* the version of its area's style, */
  GLAY_Unit width; /* and the width it was made for */
};

/* What a multi-column container's last column left, found again by that column's fragment in the page's area. */
struct GLAY_ColumnOut {
  GLAY_Fragment * in; /* a reference */
  uint32_t page;
  GLAY_ColumnRest rest;
};

void glay__column_rest_clear(GLAY_ColumnRest * rest) {
  if (rest->c) {
    rest_free(rest->c, rest->parts, rest->count);
  }
  memset(rest, 0, sizeof *rest);
}

void glay__column_rest_move(GLAY_ColumnRest * to, GLAY_ColumnRest * from) {
  glay__column_rest_clear(to);
  *to = *from;
  memset(from, 0, sizeof *from);
}

static void outs_drop(GLAY_ColumnNoteHook * h) {
  for (size_t i = 0; i < h->out_count; i++) {
    glay_fragment_unref(h->outs[i].in);
    glay__column_rest_clear(&h->outs[i].rest);
  }
  h->out_count = 0;
}

GLAY_Result glay__column_rest_out(GLAY_ColumnNoteHook * h, const GLAY_Fragment * in, GLAY_ColumnRest * rest, GLAY_Error * error) {
  GLAY_Context * c = h->c;
  const uint32_t number = c->paging->in->number;
  size_t at = 0;
  if (h->out_count && h->outs[0].page != number) {
    outs_drop(h);
  }
  while (at < h->out_count && h->outs[at].in != in) {
    at++;
  }
  if (at == h->out_count) {
    if (h->out_count == h->out_cap) {
      const size_t cap = h->out_cap ? 2 * h->out_cap : 4;
      struct GLAY_ColumnOut * grown = (struct GLAY_ColumnOut *)c->a->realloc_fn(c->a->ctx, h->outs, cap * sizeof *grown);
      if (!grown) {
        return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the footnotes of a column", NULL);
      }
      h->outs = grown;
      h->out_cap = cap;
    }
    memset(&h->outs[at], 0, sizeof *h->outs);
    h->outs[at].in = glay_fragment_ref((GLAY_Fragment *)glay__mutable(in));
    h->outs[at].page = number;
    h->out_count++;
  }
  glay__column_rest_move(&h->outs[at].rest, rest);
  return GLAY_OK;
}

/* Add to what `now` leaves to the next page what the columns in `f`, of the page's area, did. */
static GLAY_Result outs_take(GLAY_Context * c, const GLAY_Fragment * f, GLAY_PageRecord * now, GLAY_Error * error) {
  const GLAY_ColumnNoteHook * h = &c->column_notes;
  for (size_t i = 0; i < h->out_count; i++) {
    const GLAY_ColumnRest * rest = &h->outs[i].rest;
    if (h->outs[i].in != f || h->outs[i].page != c->paging->in->number || !rest->count) {
      continue;
    }
    GLAY_NoteRest * grown = (GLAY_NoteRest *)c->a->realloc_fn(c->a->ctx, now->rest, (now->rest_count + rest->count) * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the footnotes of a page", NULL);
    }
    now->rest = grown;
    for (size_t k = 0; k < rest->count; k++) {
      GLAY_NoteRest one = rest->parts[k];
      one.group->refs++;
      one.from = one.from ? glay_break_token_ref(one.from) : NULL;
      now->rest[now->rest_count++] = one;
    }
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Result r = outs_take(c, glay_fragment_child(f, i), now, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

void glay__column_notes_free(GLAY_ColumnNoteHook * h) {
  GLAY_Context * c = h->c;
  if (!c) {
    return;
  }
  glay__column_floats_free(h);
  outs_drop(h);
  c->a->free_fn(c->a->ctx, h->outs);
  h->outs = NULL;
  h->out_cap = 0;
  for (size_t i = 0; i < h->group_count; i++) {
    group_unref(c, h->groups[i].group);
    c->a->free_fn(c->a->ctx, h->groups[i].names);
  }
  for (size_t i = 0; i < h->area_count; i++) {
    glay__gen_tree_drop(c, h->areas[i]);
  }
  c->a->free_fn(c->a->ctx, h->groups);
  c->a->free_fn(c->a->ctx, (void *)h->areas);
  h->groups = NULL;
  h->areas = NULL;
  h->group_count = h->group_cap = h->area_count = h->area_cap = 0;
  h->area_page = 0;
}

void glay__column_notes_reset(const GLAY_Allocator * a, GLAY_ColumnNotes * n) {
  GLAY_ColumnNotes kept = {0};
  glay__column_rest_clear(&n->rest);
  glay_fragment_unref(n->area);
  a->free_fn(a->ctx, n->names);
  a->free_fn(a->ctx, n->refusals);
  kept.floats = n->floats;
  kept.float_count = n->float_count;
  kept.float_top = n->float_top;
  kept.float_foot = n->float_foot;
  kept.float_across = n->float_across;
  kept.float_tall = n->float_tall;
  kept.float_closed = n->float_closed;
  kept.float_deferred = n->float_deferred;
  *n = kept;
}

void glay__column_notes_clear(const GLAY_Allocator * a, GLAY_ColumnNotes * n) {
  glay__column_notes_reset(a, n);
  a->free_fn(a->ctx, n->floats);
  memset(n, 0, sizeof *n);
}

/* The box of the area in columns of this page: that of the page's footnote area, which is kept as long as the columns' boxes are. */
static GLAY_Result column_area(GLAY_ColumnNoteHook * h, Notes * w) {
  GLAY_Context * c = w->c;
  const uint32_t number = c->paging->in->number;
  GLAY_Result r;
  if (h->area_count && h->area_page == number) {
    w->area = glay_box_tree_root(h->areas[h->area_count - 1]);
    return glay__page_notes_room(c, w->env, w->margins, w->area, w->width, w->height, &w->room, w->clamped, w->error);
  }
  if (h->area_count == h->area_cap) {
    const size_t cap = h->area_cap ? 2 * h->area_cap : 4;
    GLAY_BoxTree ** grown = (GLAY_BoxTree **)c->a->realloc_fn(c->a->ctx, (void *)h->areas, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory making a footnote area", NULL);
    }
    h->areas = grown;
    h->area_cap = cap;
  }
  r = area_make(w);
  if (w->margins->now.notes) {
    h->areas[h->area_count++] = w->margins->now.notes;
    w->margins->now.notes = NULL;
    h->area_page = number;
  }
  return r;
}

/* The boxes for the footnotes `names`, made once for them. */
static GLAY_Result column_group(GLAY_ColumnNoteHook * h, Notes * w, const size_t * names, size_t count, GLAY_NoteGroup ** out) {
  GLAY_Context * c = w->c;
  const uint64_t style = glay_box_style_version(w->area);
  struct GLAY_ColumnGroup one = {NULL, NULL, count, style, w->room.width};
  GLAY_Result r;
  for (size_t i = 0; i < h->group_count; i++) {
    const struct GLAY_ColumnGroup * g = &h->groups[i];
    if (g->count == count && g->style == style && glay_unit_cmp(g->width, w->room.width) == 0 && memcmp(g->names, names, count * sizeof *names) == 0) {
      *out = g->group;
      return GLAY_OK;
    }
  }
  if (h->group_count == h->group_cap) {
    const size_t cap = h->group_cap ? 2 * h->group_cap : 8;
    struct GLAY_ColumnGroup * grown = (struct GLAY_ColumnGroup *)c->a->realloc_fn(c->a->ctx, h->groups, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory making footnotes", NULL);
    }
    h->groups = grown;
    h->group_cap = cap;
  }
  if (!(one.names = (size_t *)c->a->malloc_fn(c->a->ctx, count * sizeof *names))) {
    return glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory making footnotes", NULL);
  }
  memcpy(one.names, names, count * sizeof *names);
  if ((r = group_make(w, names, count, &one.group)) != GLAY_OK) {
    c->a->free_fn(c->a->ctx, one.names);
    return r;
  }
  h->groups[h->group_count++] = one;
  *out = one.group;
  return GLAY_OK;
}

/* What the area takes of a column with the footnotes of its first `lines` calls in it, each whole. */
static GLAY_Result column_need(GLAY_ColumnNoteHook * h, Notes * w, const Call * calls, size_t lines, size_t * names, double * out) {
  GLAY_NoteGroup * g = NULL;
  Filled f;
  GLAY_Unit most = glay_unit_zero();
  size_t n = 0;
  GLAY_Result r;
  for (size_t i = 0; i < w->own_count; i++) {
    bool is = false;
    for (size_t k = 0; k < lines && !is; k++) {
      is = calls[k].own == i;
    }
    if (is) {
      names[n++] = w->own[i];
    }
  }
  (void)glay_unit_from_px(1e6, &most, w->clamped);
  if ((n && (r = column_group(h, w, names, n, &g)) != GLAY_OK) || (r = fill(w, g, most, true, &f)) != GLAY_OK) {
    return r;
  }
  *out = px(f.outer);
  filled_free(w, &f);
  return GLAY_OK;
}

/* The room a column of `height` is to have instead of `had`, in which its part is `on`, in `*next`; `had` itself: it stands. A footnote is not divided
   between columns where one can hold it, so a line stays in a column only with all of its own under it, and within the area's `max-height`; but the first line
   there stays, whatever is under it. */
static GLAY_Result column_share(GLAY_ColumnNoteHook * h, Notes * w, const GLAY_Fragment * on, GLAY_Unit had, GLAY_Unit * next) {
  GLAY_Context * c = w->c;
  const double one = 1.0 / GLAY_UNIT_PER_PX, height = px(w->height);
  size_t * names = (size_t *)c->a->calloc_fn(c->a->ctx, w->own_count + 1, sizeof *names);
  size_t stay = 0;
  double room, under = 0, need = 0;
  Look k;
  bool boxes = true;
  for (size_t i = 0; i < w->own_count; i++) {
    const GLAY_Box * box = called(c, w->own[i])->place.box;
    boxes = boxes && box && glay_box_first_child(box);
  }
  /* (A call with no box is found by the points of the walk, as a page's is.) */
  GLAY_Result r = names ? calls_find(w, on, boxes, &k) : glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory sharing the room of a column", NULL);
  *next = had;
  if (r != GLAY_OK) {
    c->a->free_fn(c->a->ctx, names);
    return r;
  }
  /* What the column before left has its room first, but leaves the column its first line. */
  if (w->left_count) {
    r = column_need(h, w, k.calls, 0, names, &need);
    under = need;
  }
  /* The lines from the top that have room. */
  while (r == GLAY_OK && stay < k.count) {
    size_t end = stay + 1;
    while (end < k.count && k.calls[end].bottom == k.calls[stay].bottom) {
      end++;
    }
    if ((r = column_need(h, w, k.calls, end, names, &need)) != GLAY_OK ||
        k.calls[stay].bottom + need > height + one / 2 || (w->room.has_most && need > px(w->room.most) + px(w->room.outside))) {
      break;
    }
    stay = end;
    under = need;
  }
  if (r == GLAY_OK && !(stay == k.count && k.last + under <= height + one / 2)) {
    if (!k.count) {
      room = height - (w->room.has_most ? gmath_fmin(under, px(w->room.most) + px(w->room.outside)) : under);
    }
    else if (stay) {
      room = height - under;
      room = stay < k.count ? gmath_fmin(room, k.calls[stay].bottom - one) : room;
    }
    else if (k.calls[0].top > k.first) {
      room = k.calls[0].bottom - one;
    }
    else {
      room = k.calls[0].bottom; /* (`need` is that of the first line, which is also the column's) */
      size_t end = 1;
      while (end < k.count && k.calls[end].bottom == room) {
        end++;
      }
      room = end < k.count ? gmath_fmin(gmath_fmax(room, height - need), k.calls[end].bottom - one) : gmath_fmax(room, height - need);
    }
    if (room < px(had)) {
      *next = units(w, room);
    }
  }
  c->a->free_fn(c->a->ctx, k.calls);
  c->a->free_fn(c->a->ctx, names);
  return r;
}

/* Of the footnotes of the columns of `flow` that no page before has shown and `taken` has not, those whose calls are in `column`. */
static GLAY_Result column_names(Notes * w, const GLAY_Box * flow, const GLAY_Fragment * column, const size_t * taken, size_t taken_count, size_t ** out,
    size_t * count) {
  GLAY_Context * c = w->c;
  const uint32_t number = c->paging->in->number;
  size_t * names = NULL;
  Look k;
  GLAY_Result r = GLAY_OK;
  size_t n = 0, cap = 0;
  *out = NULL;
  *count = 0;
  memset(&k, 0, sizeof k);
  k.w = w;
  k.first = HUGE_VAL;
  for (size_t i = 0; i < c->page_name_count; i++) {
    const GLAY_PageName * one = &c->page_names[i];
    bool is = !one->footnote || (one->place.page && one->place.page < number) || column_of(c, i) != flow;
    for (size_t t = 0; !is && t < taken_count; t++) {
      is = taken[t] == i;
    }
    if (is) {
      continue;
    }
    if (n == cap) {
      const size_t more = cap ? 2 * cap : 8;
      Call * calls = (Call *)c->a->realloc_fn(c->a->ctx, k.calls, more * sizeof *calls);
      size_t * grown = calls ? (size_t *)c->a->realloc_fn(c->a->ctx, names, more * sizeof *grown) : NULL;
      k.calls = calls ? calls : k.calls;
      if (!grown) {
        r = glay__gen_fail(w->error, GLAY_ERR_OOM, "Out of memory finding the footnotes of a column", NULL);
        break;
      }
      names = grown;
      cap = more;
    }
    memset(&k.calls[n], 0, sizeof *k.calls);
    k.calls[n].own = n;
    k.calls[n].box = called(c, i)->place.box;
    names[n++] = i;
  }
  if (r == GLAY_OK && n) {
    size_t kept = 0;
    k.count = n;
    k.by_box = true;
    qsort(k.calls, n, sizeof *k.calls, by_call_box);
    look(&k, column, 0, false);
    /* One with no call box is in the column its anchor is in. */
    for (size_t i = 0; r == GLAY_OK && i < n; i++) {
      if (!k.calls[i].box) {
        size_t at = names[k.calls[i].own];
        while (c->page_names[at].outer) {
          at = c->page_names[at].outer - 1;
        }
        r = glay__page_anchor_in(c, flow, column, at, &k.calls[i].seen, w->error);
      }
    }
    for (size_t i = 0; i < n; i++) {
      if (!k.calls[i].seen) {
        names[k.calls[i].own] = SIZE_MAX;
      }
    }
    for (size_t i = 0; i < n; i++) {
      if (names[i] != SIZE_MAX) {
        names[kept++] = names[i];
      }
    }
    n = kept;
  }
  c->a->free_fn(c->a->ctx, k.calls);
  if (r != GLAY_OK || !n) {
    c->a->free_fn(c->a->ctx, names);
    return r;
  }
  *out = names;
  *count = n;
  return r;
}

GLAY_Result glay__column_notes(GLAY_ColumnNoteHook * h, const GLAY_Box * flow, const GLAY_Fragment * column, GLAY_Unit width, GLAY_Unit height, bool limited,
    bool divides, const GLAY_ColumnRest * left, GLAY_Unit had, const size_t * taken, size_t taken_count, GLAY_ColumnNotes * out, GLAY_Unit * next, bool * clamped,
    GLAY_Error * error) {
  const size_t left_count = left ? left->count : 0;
  GLAY_Context * c = h->c;
  GLAY_PageMargins margins;
  GLAY_PageCounters after = {0};
  GLAY_LayoutResult ** noted = NULL;
  GLAY_Unit * noted_at = NULL;
  Filled f;
  Notes w;
  GLAY_Result r;
  *next = had;
  if (!c || !h->env || (!c->page_name_count && !left_count)) {
    return GLAY_OK;
  }
  memset(&margins, 0, sizeof margins);
  memset(&w, 0, sizeof w);
  memset(&f, 0, sizeof f);
  w.c = c;
  w.env = h->env;
  w.page = h->page;
  w.margins = &margins;
  w.width = width;
  w.height = limited ? height : h->page_height; /* (what percentages there are of) */
  w.clamped = clamped;
  w.error = error;
  w.left = left_count ? left->parts : NULL;
  w.left_count = left_count;
  if (column && (r = column_names(&w, flow, column, taken, taken_count, &out->names, &out->count)) != GLAY_OK) {
    return r;
  }
  if (!out->count && !left_count) {
    return GLAY_OK;
  }
  h->used = true;
  w.own = out->names;
  w.own_count = out->count;
  if (out->count) { /* (what goes on has been made) */
    const uint32_t number = c->paging->in->number;
    const GLAY_PageRecord * before = number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2] : NULL;
    r = glay__page_counters_step(c, glay__page_counters_point(c, column), before ? &before->after : NULL, w.page, &after, &w.shown, error);
    glay__page_counters_free(c->a, &after);
  }
  r = r != GLAY_OK ? r : column_area(h, &w);
  r = r != GLAY_OK || !out->count ? r : column_group(h, &w, out->names, out->count, &w.group);
  if (r != GLAY_OK) {
    goto done;
  }
  double last = column ? content_end(column, 0) : 0;
  if (limited && column) {
    GLAY_Unit to = had;
    if ((r = column_share(h, &w, column, had, &to)) != GLAY_OK) {
      goto done;
    }
    to = glay_unit_max_of(to, glay__least_progress(h->env));
    if (glay_unit_cmp(to, had) < 0) {
      *next = to;
      goto done;
    }
    last = content_end(column, 0);
  }
  /* Whatever `max-height` says, all that there is room for under the column's content, where what is left has somewhere to go, and else whole. */
  GLAY_Unit most = glay_unit_zero();
  (void)glay_unit_from_px(1e6, &most, clamped);
  if (limited && divides) {
    most = units(&w, px(height) - last);
  }
  if ((r = fill(&w, w.group, most, true, &f)) != GLAY_OK) {
    goto done;
  }
  if (limited && divides && glay_unit_cmp(f.outer, most) > 0) {
    /* Not a line of it has room under the column's content, or the first thing in it is higher than that and nothing divides it: it all goes on. */
    for (size_t i = 0; i < f.count; i++) {
      glay_layout_result_unref(f.parts[i].laid);
      f.parts[i].laid = NULL;
    }
    f.outer = glay_unit_zero();
  }
  out->extent = f.outer;
  out->top = w.room.top;
  if (!(noted = (GLAY_LayoutResult **)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *noted)) ||
      !(noted_at = (GLAY_Unit *)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *noted_at)) ||
      !(out->rest.parts = (GLAY_NoteRest *)c->a->calloc_fn(c->a->ctx, f.count + 1, sizeof *out->rest.parts))) {
    r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory laying the footnotes of a column", NULL);
    goto done;
  }
  out->rest.c = c;
  size_t laid = 0;
  for (size_t i = 0; i < f.count; i++) {
    const Part * p = &f.parts[i];
    const GLAY_BreakToken * token = p->laid ? glay_fragment_break_token(glay_layout_result_fragment(p->laid)) : p->from;
    if (!p->laid || token) {
      p->group->refs++;
      out->rest.parts[out->rest.count].group = p->group;
      out->rest.parts[out->rest.count++].from = token ? glay_break_token_ref((GLAY_BreakToken *)glay__mutable(token)) : NULL;
    }
    if (p->laid) {
      noted[laid] = p->laid;
      noted_at[laid++] = p->at;
    }
  }
  if (laid) { /* (an area that takes no height is there too, as a page's is) */
    GLAY_Unit used[4];
    GLAY_LogicalRect area;
    memset(&area, 0, sizeof area);
    area.size.inline_size = width;
    area.size.block_size = limited ? height : glay_unit_add(units(&w, last), f.outer, clamped);
    margins.now.notes = h->areas[h->area_count - 1];
    margins.noted = noted;
    margins.noted_at = noted_at;
    margins.noted_count = laid;
    margins.notes_height = f.used;
    margins.notes_width = w.room.width;
    margins.notes_content_wide = w.room.content_wide;
    margins.notes_at_top = w.room.top;
    r = glay__page_notes_box(c, w.env, &margins, &area, &out->area, &out->at, used, clamped, error);
    margins.now.notes = NULL;
    margins.noted = NULL;
    margins.noted_at = NULL;
    margins.noted_count = 0;
    if (r == GLAY_OK && limited && !divides && glay_unit_to_px(height) + 1.0 / 32 < last + glay_unit_to_px(f.outer)) {
      out->needs = glay_unit_add(units(&w, last), f.outer, clamped); /* (a height being looked for is then too low) */
    }
  }
  for (size_t i = 0; r == GLAY_OK && w.group && i < w.group->refusal_count; i++) {
    r = glay__block_refusal_keep(c->a, &out->refusals, &out->refusal_count, &out->refusal_cap, NULL, w.group->refusals[i].feature, w.group->refusals[i].step, error);
  }
  for (size_t i = 0; r == GLAY_OK && i < margins.refusal_count; i++) {
    r = glay__block_refusal_keep(c->a, &out->refusals, &out->refusal_count, &out->refusal_cap, NULL, margins.refusals[i].feature, margins.refusals[i].step, error);
  }
done:
  filled_free(&w, &f);
  c->a->free_fn(c->a->ctx, noted);
  c->a->free_fn(c->a->ctx, noted_at);
  c->a->free_fn(c->a->ctx, margins.refusals);
  glay__page_counters_free(c->a, &w.shown);
  return r;
}
