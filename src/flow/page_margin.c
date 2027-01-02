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
 * Page-margin boxes (CSS Paged Media 3, "Page-Margin Boxes"; design.md section 18): the boxes of generated content in the margins of a
 * page. Each is the root of a tree of its own, a box of its style whose one child, an anonymous block container, holds its content. They are
 * made for each page, since their text is, and are laid out here: what the specification gives of their sizes is of physical axes.
 */

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/run.h>

#include "block_internal.h"
#include "gen_internal.h"
#include "page_internal.h"

#include <string.h>

/* A margin box's logical sides are its physical ones, as a page's: its content has the writing mode of its style. */
static const GMARK_CSS_Flow kFlow = {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED};

static GMARK_CSS_Computed_Style * style_of(const GLAY_Box * box) {
  return (GMARK_CSS_Computed_Style *)glay__mutable(glay_box_style(box));
}

/* ---- making them ---- */

void glay__page_record_free(GLAY_Context * c, GLAY_PageRecord * record) {
  for (int i = 0; i < GLAY_PAGE_MARGIN_BOXES; i++) {
    glay__gen_tree_drop(c, record->boxes[i]);
  }
  glay__page_counters_free(c->a, &record->after);
  glay__page_notes_free(c, record);
  glay__page_floats_record_free(c, record);
  memset(record, 0, sizeof *record);
}

void glay__page_margins_free(GLAY_Context * c, GLAY_PageMargins * margins) {
  for (size_t i = 0; i < margins->noted_count; i++) {
    glay_layout_result_unref(margins->noted[i]);
  }
  c->a->free_fn(c->a->ctx, margins->noted);
  c->a->free_fn(c->a->ctx, margins->noted_at);
  glay__page_floats_free(c, margins);
  glay__page_record_free(c, &margins->now);
  c->a->free_fn(c->a->ctx, margins->refusals);
  memset(margins, 0, sizeof *margins);
}

static void sum_of(uint64_t * sum, const void * data, size_t length) {
  const uint8_t * b = (const uint8_t *)data;
  for (size_t i = 0; i < length; i++) {
    *sum = (*sum ^ b[i]) * 1099511628211u;
  }
}

/* What a margin box's box says, whatever its text run is at: which it is, its style's version, the running element in it and its text; an image is
   asked for again. (What is in a running element changes with the document's boxes, and then no page stands.) */
static void sum_box(uint64_t * sum, const GLAY_Box * top) {
  const uint64_t version = glay_box_style_version(top);
  const GLAY_Pseudo pseudo = glay_box_pseudo(top);
  sum_of(sum, &pseudo, sizeof pseudo);
  sum_of(sum, &version, sizeof version);
  for (const GLAY_Box * b = top; b; b = glay__gen_next_in(b, top)) {
    size_t n = 0;
    const char * text = glay_box_text(b, &n);
    const GLAY_BoxReplaced * image = glay__box_replaced(b);
    const GLAY_Node node = glay_box_node(b);
    const GLAY_Pseudo of = glay_box_pseudo(b);
    sum_of(sum, &node, sizeof node);
    sum_of(sum, &of, sizeof of);
    sum_of(sum, &n, sizeof n);
    if (text && n) {
      sum_of(sum, text, n);
    }
    if (image) {
      sum_of(sum, &image->content.natural_width, sizeof image->content.natural_width);
      sum_of(sum, &image->content.natural_height, sizeof image->content.natural_height);
      sum_of(sum, &image->content.version, sizeof image->content.version);
    }
  }
}

typedef struct RunningAt {
  GLAY_Context * c;
  uint64_t at;
  const GLAY_PageCounters * shown;
  GLAY_PageCounters * seen;
} RunningAt;

static GLAY_Result running_at(void * user, size_t i, GLAY_Error * error) {
  const RunningAt * a = (const RunningAt *)user;
  (void)i;
  return glay__page_counters_running(a->c, a->at, a->shown, NULL, a->seen, error);
}

/* The tree of one margin box, whose style it takes over. */
static GLAY_Result make_one(GLAY_Context * c, GLAY_Pseudo area, GMARK_CSS_Computed_Style * style, uint64_t version, uint64_t at,
    const GLAY_PageCounters * shown, const GLAY_PageCounters * now, GLAY_BoxTree ** out, GLAY_Error * error) {
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  const GMARK_CSS_Value * content = gmark_css_computed_root(style, c->props.content);
  GLAY_PageText * texts = NULL;
  GLAY_PageStrings strings = {c, now, &texts};
  GLAY_RunningIn running;
  uint64_t was_at = 0;
  GLAY_BoxInit init;
  GLAY_GenContent g;
  GLAY_Box * box = NULL, * in = NULL;
  GLAY_PageCounters seen = {0};
  bool settable = false, nonempty = false;
  GLAY_Result r = glay_box_tree_create(c->a, &c->limits, out, error);
  if (r == GLAY_OK) {
    glay__box_tree_set_small(*out);
    memset(&init, 0, sizeof init);
    init.node = c->tree->root(c->tree->user);
    init.pseudo = area;
    init.mode = &c->page.page;
    init.style = style;
    init.style_version = version;
    r = glay_box_tree_append(*out, NULL, &init, &box, error);
  }
  if (r != GLAY_OK) {
    gmark_css_computed_free(style);
    glay_box_tree_destroy(*out);
    *out = NULL;
    return r;
  }
  if ((r = glay__gen_append_sharing(c, box, NULL, GLAY_PSEUDO_NONE, &c->run_mode, style, version, 0, &in, error)) != GLAY_OK ||
      (r = glay__gen_container_check(c, init.node, area, style, &flow, &settable, error)) != GLAY_OK || !settable) {
    return r;
  }
  memset(&g, 0, sizeof g);
  g.node = init.node;
  g.pseudo = area;
  g.style = g.originating = style;
  g.box = in;
  g.applies = g.runs = true;
  g.refuse = glay__gen_content_refuse;
  g.user = c;
  g.named = glay__page_string;
  g.named_user = &strings;
  glay__gen_begin(c, &g, in, version);
  if ((r = glay__page_counters_margin(c, at, shown, style, &seen, error)) == GLAY_OK &&
      (r = glay__counters_pseudo(c->page_counters, &c->props, &g, &nonempty, error)) == GLAY_OK) {
    r = glay__counters_finish(c->page_counters, glay__gen_counter_images, c, error);
  }
  glay__page_texts_free(c->a, texts);
  glay__page_counters_free(c->a, &seen);
  while (content && content->kind == GMARK_CSS_VAL_LIST && content->child_count == 1) {
    content = &content->children[0];
  }
  if (r == GLAY_OK && content && glay__content_function(content) == GLAY_CONTENT_FN_RUNNING && glay__page_running_in(c, content, &running, &was_at)) {
    /* "places an element (which has been removed from the normal flow via running()) in a page margin box" (CSS Generated Content for Paged
       Media 3, 1.2.3): what a counter was at the element, and what it is on the page it is shown on. */
    RunningAt ask = {c, was_at, shown, &seen};
    c->strings_in = &strings;
    texts = NULL;
    r = glay__gen_running(c, in, &running, 1, running_at, &ask, error);
    c->strings_in = NULL;
    glay__page_texts_free(c->a, texts);
    glay__page_counters_free(c->a, &seen);
    return r;
  }
  return r != GLAY_OK ? r : glay__gen_check_boxes(c, in, false, error);
}

GLAY_Result glay__page_margins_make(GLAY_Context * c, const GLAY_Fragment * on, const GMARK_CSS_Computed_Style * style, GLAY_PageMargins * out,
    GLAY_Error * error) {
  const GLAY_Unit size[2] = {c->paging->in->width, c->paging->in->height};
  const uint32_t number = c->paging->in->number;
  const uint64_t at = glay__page_counters_point(c, on);
  const size_t refused = c->refusal_count;
  GLAY_PageCounters shown = {0};
  GLAY_Result r = glay__page_counters_step(c, at, number > 1 && number - 2 < c->page_box_count ? &c->page_records[number - 2].after : NULL, style, &out->now.after, &shown, error);
  out->now.sum = 14695981039346656037u;
  if (r == GLAY_OK) {
    r = glay__page_names_find(c, on, error);
    r = r != GLAY_OK ? r : glay__page_uses_find(c, &out->now.after, error);
  }
  /* (A page of a document with no element has none of the styles they would inherit, nor a box of its own that is drawn.) */
  for (int i = 0; r == GLAY_OK && c->tree->root(c->tree->user) && i < GLAY_PAGE_MARGIN_BOXES; i++) {
    const GLAY_Pseudo area = (GLAY_Pseudo)(GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER + i);
    const GMARK_CSS_Value * content;
    GMARK_CSS_Computed_Style * own = NULL;
    uint64_t version = 0;
    r = c->tree->page_style(c->tree->user, &c->paging->context, area, size, style, &own, &version, error);
    content = r == GLAY_OK && own ? gmark_css_computed_root(own, c->props.content) : NULL;
    if (!content || glay__is_keyword(content, "none") || glay__is_keyword(content, "normal")) {
      gmark_css_computed_free(own); /* (`normal` computes to `none` there) */
      continue;
    }
    if ((r = make_one(c, area, own, version, at, &shown, &out->now.after, &out->now.boxes[i], error)) != GLAY_OK) {
      break;
    }
    sum_box(&out->now.sum, glay_box_tree_root(out->now.boxes[i]));
    /* What is refused in it is refused on this page, and not in the document. */
    for (size_t k = refused; r == GLAY_OK && k < c->refusal_count; k++) {
      r = glay__block_refusal_keep(c->a, &out->refusals, &out->refusal_count, &out->refusal_cap, glay_box_tree_root(out->now.boxes[i]),
          c->refusals[k].feature, c->refusals[k].step, error);
    }
    c->refusal_count = refused;
  }
  c->refusal_count = refused;
  glay__page_counters_free(c->a, &shown);
  return r;
}

/* ---- their sizes ---- */

/* One axis of a margin box. */
typedef struct Axis {
  GLAY_Unit room;           /* of its containing block */
  GLAY_Margin start, end;
  GLAY_Unit from, to;       /* the used margins */
  GLAY_Unit edges, before;  /* its padding and border together, and those before its content */
  GLAY_Unit content, least, most; /* the content box: its size, and its min-content and max-content sizes */
  bool measured, sized;
} Axis;

typedef struct Lay {
  GLAY_Context * c;
  const GLAY_Environment * env;
  GLAY_PageMargins * all;
  bool * clamped;
  GLAY_Error * error;
} Lay;

typedef struct Box {
  const GLAY_Box * box, * in;
  const GMARK_CSS_Computed_Style * style;
  GMARK_CSS_Flow flow;       /* of its content */
  int lines;                 /* the axis its content's lines run along */
  bool border_box;
  GLAY_Unit at[2], origin[2]; /* its margin box in its containing block, and that one on the page */
  GLAY_Unit padding[4];
  Axis axis[2];              /* across, and down */
  GLAY_PageSafety safety;
  GLAY_LayoutResult * laid;  /* its content, when its lines' axis is sized */
} Box;

static GLAY_Unit add(const Lay * w, GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_add(a, b, w->clamped);
}

static GLAY_Unit sub(const Lay * w, GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_sub(a, b, w->clamped);
}

static GLAY_Unit no_less(GLAY_Unit a, GLAY_Unit least) {
  return glay_unit_cmp(a, least) < 0 ? least : a;
}

static GLAY_Unit half(GLAY_Unit a) {
  return glay_unit_from_raw(glay_unit_to_raw(a) / 2, NULL);
}

static void space_of(const Lay * w, const Box * b, GLAY_ConstraintSpace * space) {
  const Axis * lines = &b->axis[b->lines], * rows = &b->axis[!b->lines];
  glay_space_init(space);
  space->flow = b->flow;
  space->environment = w->env;
  space->fragmentainer.paged = true; /* (a margin box is on a page) */
  space->percent_inline.kind = lines->sized ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
  space->percent_inline.value = lines->content;
  space->percent_block.kind = rows->sized ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
  space->percent_block.value = rows->content;
}

/* Lay its content out. Text whose lines run down is as long as it needs to be, so that it can be aligned in the height. */
static GLAY_Result lay_content(Lay * w, Box * b) {
  GLAY_ConstraintSpace space;
  GLAY_Result r;
  if (b->laid) {
    return GLAY_OK;
  }
  space_of(w, b, &space);
  space.available_inline.kind = GLAY_SIZE_DEFINITE;
  space.available_inline.value = b->axis[b->lines].content;
  if (b->lines == 1) {
    GLAY_MeasureResult * m = NULL;
    GLAY_ConstraintSpace ask = space;
    ask.available_inline.kind = GLAY_SIZE_INDEFINITE;
    if ((r = glay_measure(b->in, &ask, &w->c->limits, w->c->a, &m, w->error)) != GLAY_OK) {
      return r;
    }
    space.available_inline.value = no_less(glay_unit_min_of(glay_measure_result_max_content(m), space.available_inline.value), glay_measure_result_min_content(m));
    glay_measure_result_unref(m);
  }
  space.fixed_inline = space.available_inline;
  r = glay_layout(b->in, &space, &w->c->limits, w->c->a, &b->laid, w->error);
  for (size_t i = 0; r == GLAY_OK && i < glay_layout_result_outputs(b->laid)->refusal_count; i++) {
    const GLAY_LayoutRefusal * f = &glay_layout_result_outputs(b->laid)->refusals[i];
    r = glay__block_refusal_keep(w->c->a, &w->all->refusals, &w->all->refusal_count, &w->all->refusal_cap, f->box, f->feature, f->step, w->error);
  }
  return r;
}

/* The min-content and max-content sizes of its content in axis `k`. */
static GLAY_Result measure(Lay * w, Box * b, int k) {
  Axis * x = &b->axis[k];
  GLAY_Result r;
  if (x->measured) {
    return GLAY_OK;
  }
  if (k == b->lines) {
    GLAY_ConstraintSpace space;
    GLAY_MeasureResult * m = NULL;
    space_of(w, b, &space);
    if ((r = glay_measure(b->in, &space, &w->c->limits, w->c->a, &m, w->error)) != GLAY_OK) {
      return r;
    }
    x->least = glay_measure_result_min_content(m);
    x->most = glay_measure_result_max_content(m);
    glay_measure_result_unref(m);
  }
  else {
    if ((r = lay_content(w, b)) != GLAY_OK) {
      return r;
    }
    x->least = x->most = glay_fragment_size(glay_layout_result_fragment(b->laid)).block_size;
  }
  x->measured = true;
  return GLAY_OK;
}

/* A sizing property (0 the size, 1 its minimum, 2 its maximum) in axis `k`, as a size of the content box; `*is` false: `auto` or `none`. */
static GLAY_Result length(Lay * w, Box * b, int k, int which, bool * is, GLAY_Unit * out) {
  Axis * x = &b->axis[k];
  const GLAY_Unit fill = no_less(sub(w, sub(w, sub(w, x->room, x->start.value), x->end.value), x->edges), glay_unit_zero());
  const GLAY_Unit extra = b->border_box ? x->edges : glay_unit_zero();
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_SizeValue sv;
  GLAY_Unit given = glay_unit_zero();
  GLAY_Result r = glay__read_size(b->style, glay__axis_property(&w->c->props, &kFlow, k == 0, which), &sv, w->error);
  *is = false;
  if (r != GLAY_OK || sv.kind == GLAY_SV_AUTO || sv.kind == GLAY_SV_NONE) {
    return r;
  }
  if (sv.kind == GLAY_SV_LENGTH || sv.kind == GLAY_SV_FIT_CONTENT_FN || sv.kind == GLAY_SV_STRETCH_FN) {
    if (gmark_css_value_anchor(sv.value, &(GMARK_CSS_Anchor_Function){0}) ||
        (r = glay_length_resolve(sv.value, &x->room, sv.zoom, &given, &kind, w->clamped, w->error)) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
      return r; /* (no anchor is in reach of a margin box) */
    }
  }
  if (glay__size_is_intrinsic(sv.kind) && (r = measure(w, b, k)) != GLAY_OK) {
    return r;
  }
  switch (sv.kind) {
  case GLAY_SV_LENGTH: *out = sub(w, given, extra); break;
  case GLAY_SV_MIN_CONTENT: *out = x->least; break;
  case GLAY_SV_MAX_CONTENT: *out = x->most; break;
  case GLAY_SV_FIT_CONTENT: *out = no_less(glay_unit_min_of(x->most, fill), x->least); break;
  case GLAY_SV_FIT_CONTENT_FN: *out = no_less(glay_unit_min_of(x->most, sub(w, given, extra)), x->least); break;
  case GLAY_SV_STRETCH_FN: *out = sub(w, sub(w, sub(w, given, x->start.value), x->end.value), x->edges); break;
  default: *out = fill; break; /* `stretch`, and `contain` of a box with no ratio */
  }
  *out = no_less(*out, glay_unit_zero());
  *is = true;
  return glay__calc_content(&sv, &x->room, b->border_box, x->edges, out, w->clamped, w->error);
}

/* A margin at a side of the sheet: 'page-margin-safety' "only affects margins that are adjacent to one of the edges of a sheet". Where it
   is 'auto' and its box is as large as the room, or larger, it is "treated as <safe-printable-inset>". */
static GLAY_Unit outer_margin(const Lay * w, const Box * b, int side, const GLAY_Margin * m) {
  return !m->is_auto ? glay__page_safe(&b->safety, side, m->value, w->clamped) : b->safety.clamp || b->safety.add ? b->safety.inset[side] : glay_unit_zero();
}

/* The axis across the page margin ("Page-Margin Box Fixed Dimension Computation Rules"). Where the values are over-constrained the margin
   at the edge of the page gives way: "the specified value of 'margin-top' is treated as 'auto'", and for the bottom boxes "the
   'margin-bottom' is ignored rather than the 'margin-top'" (`at_start`: it is the one before the box). */
static GLAY_Result fixed_axis(Lay * w, Box * b, int k, bool at_start) {
  Axis * x = &b->axis[k];
  const int side = k == 0 ? (at_start ? GMARK_CSS_SIDE_LEFT : GMARK_CSS_SIDE_RIGHT) : at_start ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_BOTTOM;
  const GLAY_Margin * outer = at_start ? &x->start : &x->end;
  GLAY_Unit bound[3], rest;
  GLAY_Unit free;
  bool is[3];
  GLAY_Result r;
  for (int i = 0; i < 3; i++) {
    bound[i] = glay_unit_zero();
    if ((r = length(w, b, k, i, &is[i], &bound[i])) != GLAY_OK) {
      return r;
    }
  }
  x->from = at_start ? outer_margin(w, b, side, outer) : x->start.value;
  x->to = at_start ? x->end.value : outer_margin(w, b, side, outer);
  rest = sub(w, sub(w, sub(w, x->room, x->from), x->to), x->edges);
  x->content = is[0] ? bound[0] : no_less(rest, glay_unit_zero());
  if (is[2] && glay_unit_cmp(x->content, bound[2]) > 0) {
    x->content = bound[2];
    is[0] = true;
  }
  if (is[1] && glay_unit_cmp(x->content, bound[1]) < 0) {
    x->content = bound[1];
    is[0] = true;
  }
  rest = sub(w, rest, x->content);
  free = outer->is_auto ? add(w, rest, at_start ? x->from : x->to) : rest;
  if (is[0] && glay_unit_cmp(free, glay_unit_zero()) > 0 && (x->start.is_auto || x->end.is_auto)) {
    GLAY_Unit * out = at_start ? &x->from : &x->to, * in = at_start ? &x->to : &x->from;
    const GLAY_Unit least = *out;
    x->from = !x->start.is_auto ? x->from : x->end.is_auto ? half(free) : free;
    x->to = !x->end.is_auto ? x->to : x->start.is_auto ? sub(w, free, x->from) : free;
    /* "If the resulting 'margin-top' in the previous step became less than <safe-printable-inset>, subtract as much as possible of this
       difference from 'margin-bottom' without making it negative. Then add this value to 'margin-top'." */
    if (x->start.is_auto && x->end.is_auto && glay_unit_cmp(*out, least) < 0) {
      const GLAY_Unit moved = glay_unit_min_of(sub(w, least, *out), *in);
      *in = sub(w, *in, moved);
      *out = add(w, *out, moved);
    }
  }
  else if (at_start) {
    x->from = add(w, x->from, rest);
  }
  else {
    x->to = add(w, x->to, rest);
  }
  b->at[k] = glay_unit_zero();
  x->sized = true;
  return GLAY_OK;
}

/* In the axis that the boxes of a side share: one of them, or the two at its ends together. All sizes are of margin boxes. */
typedef struct Share {
  bool is_auto;
  double size, least, most;
} Share;

/* Share `room` between two: "distribute the space to each box" by its flex factor. */
static void share_out(double room, Share * a, Share * b) {
  double free, sum, factor[2];
  Share * s[2] = {a, b};
  if (!a->is_auto || !b->is_auto) {
    a->size = a->is_auto ? room - b->size : a->size;
    b->size = b->is_auto ? room - a->size : b->size;
    return;
  }
  free = room - a->most - b->most;
  for (int i = 0; i < 2; i++) {
    s[i]->size = s[i]->most;
    factor[i] = s[i]->most;
  }
  if (free < 0) {
    free = room - a->least - b->least;
    for (int i = 0; i < 2; i++) {
      s[i]->size = s[i]->least;
      factor[i] = free > 0 ? s[i]->most - s[i]->least : s[i]->least;
    }
  }
  for (int i = 0; i < 2; i++) {
    factor[i] = factor[i] > 0 ? factor[i] : 0;
  }
  sum = factor[0] + factor[1];
  for (int i = 0; i < 2; i++) {
    s[i]->size += free * (sum > 0 ? factor[i] / sum : 0.5);
  }
}

/* The sizes of the up to three boxes of a side along it. `pin`: a minimum or maximum in force, -1 for none. */
static void share_side(double room, const Share in[3], const bool there[3], const double pin[3], double out[3]) {
  Share s[3], both = {false, 0, 0, 0};
  for (int i = 0; i < 3; i++) {
    s[i] = in[i];
    if (!there[i]) {
      s[i] = (Share){false, 0, 0, 0};
    }
    else if (pin[i] >= 0) {
      s[i] = (Share){false, pin[i], pin[i], pin[i]};
    }
  }
  if (!there[1]) {
    share_out(room, &s[0], &s[2]);
  }
  else {
    /* The middle one is centered: the two at the ends are taken for one of twice the larger. */
    const Share * larger = s[2].most > s[0].most ? &s[2] : &s[0];
    both.is_auto = larger->is_auto;
    both.most = 2 * larger->most;
    both.least = 2 * (s[2].least > s[0].least ? s[2].least : s[0].least);
    both.size = both.most;
    share_out(room, &s[1], &both);
    for (int i = 0; i < 3; i += 2) {
      s[i].size = s[i].is_auto ? (room - s[1].size) / 2 : s[i].size;
    }
  }
  for (int i = 0; i < 3; i++) {
    out[i] = s[i].size;
  }
}

/* The axis along the side. `boxes`: at its start, its middle and its end, NULL for none. */
static GLAY_Result shared_axis(Lay * w, Box * const boxes[3], int k) {
  Share in[3];
  bool there[3];
  double room = 0, pin[3] = {-1, -1, -1}, size[3], bound[3][2], extra[3] = {0, 0, 0};
  GLAY_Result r;
  for (int i = 0; i < 3; i++) {
    Box * b = boxes[i];
    Axis * x = b ? &b->axis[k] : NULL;
    GLAY_Unit v;
    bool is;
    in[i] = (Share){false, 0, 0, 0};
    bound[i][0] = 0;
    bound[i][1] = -1;
    if (!(there[i] = b != NULL)) {
      continue;
    }
    room = glay_unit_to_px(x->room);
    x->from = x->start.value; /* (where a margin "computes to auto, the used value is zero") */
    x->to = x->end.value;
    extra[i] = glay_unit_to_px(add(w, add(w, x->from, x->to), x->edges));
    if ((r = length(w, b, k, 0, &is, &v)) != GLAY_OK) {
      return r;
    }
    in[i].is_auto = !is;
    if (is) {
      in[i].size = in[i].least = in[i].most = glay_unit_to_px(v) + extra[i];
    }
    else {
      if ((r = measure(w, b, k)) != GLAY_OK) {
        return r;
      }
      in[i].least = glay_unit_to_px(x->least) + extra[i];
      in[i].most = glay_unit_to_px(x->most) + extra[i];
    }
    if ((r = length(w, b, k, 1, &is, &v)) != GLAY_OK) {
      return r;
    }
    bound[i][0] = (is ? glay_unit_to_px(v) : 0) + extra[i];
    if ((r = length(w, b, k, 2, &is, &v)) != GLAY_OK) {
      return r;
    }
    bound[i][1] = is ? glay_unit_to_px(v) + extra[i] : -1;
  }
  share_side(room, in, there, pin, size);
  /* "If the tentative used width of any of the three boxes is greater than 'max-width', the rules above are applied again, but this time using
     the computed value of 'max-width' as the computed value for 'width'"; then so with 'min-width', which is of the value for 'width' again. */
  for (int which = 1; which >= 0; which--) {
    double again[3] = {-1, -1, -1};
    bool any = true;
    for (int turn = 0; any && turn < 3; turn++) {
      any = false;
      for (int i = 0; i < 3; i++) {
        if (there[i] && again[i] < 0 && (which ? bound[i][1] >= 0 && size[i] > bound[i][1] : size[i] < bound[i][0])) {
          again[i] = bound[i][which];
          any = true;
        }
      }
      if (any) {
        share_side(room, in, there, again, size);
      }
    }
  }
  for (int i = 0; i < 3; i++) {
    if (there[i]) {
      Axis * x = &boxes[i]->axis[k];
      GLAY_Unit outer = glay_unit_zero(), at = glay_unit_zero();
      (void)glay_unit_from_px(size[i], &outer, w->clamped);
      (void)glay_unit_from_px(i == 0 ? 0 : i == 1 ? (room - size[i]) / 2 : room - size[i], &at, w->clamped);
      x->content = no_less(sub(w, sub(w, sub(w, outer, x->from), x->to), x->edges), glay_unit_zero());
      x->sized = true;
      boxes[i]->at[k] = at;
    }
  }
  return GLAY_OK;
}

/* ---- laying them out ---- */

/* Read its edges: "For right and left values, percentages are relative to the width of the containing block", for the others to its height. */
static GLAY_Result read_box(Lay * w, Box * b, GLAY_Unit x, GLAY_Unit y, GLAY_Unit width, GLAY_Unit height) {
  const GLAY_FlowProps * props = &w->c->props;
  GLAY_Edges px, bx, py, by;
  GLAY_Margin unused[2];
  Axis * h = &b->axis[0], * v = &b->axis[1];
  GLAY_Result r;
  b->in = glay_box_first_child(b->box);
  b->style = style_of(b->box);
  b->flow = gmark_css_computed_flow(b->style);
  b->lines = gmark_css_flow_axis(&b->flow, true) == GMARK_CSS_AXIS_HORIZONTAL ? 0 : 1;
  b->border_box = glay__border_box(props, b->style);
  b->origin[0] = x;
  b->origin[1] = y;
  h->room = no_less(width, glay_unit_zero());
  v->room = no_less(height, glay_unit_zero());
  if ((r = glay__read_padding_border(props, b->style, &kFlow, h->room, &px, &bx, w->clamped, w->error)) != GLAY_OK ||
      (r = glay__read_padding_border(props, b->style, &kFlow, v->room, &py, &by, w->clamped, w->error)) != GLAY_OK ||
      (r = glay__read_margins(props, b->style, &kFlow, h->room, &h->start, &h->end, &unused[0], &unused[1], w->clamped, w->error)) != GLAY_OK ||
      (r = glay__read_margins(props, b->style, &kFlow, v->room, &unused[0], &unused[1], &v->start, &v->end, w->clamped, w->error)) != GLAY_OK) {
    return r;
  }
  h->before = add(w, bx.inline_start, px.inline_start);
  h->edges = add(w, h->before, add(w, bx.inline_end, px.inline_end));
  v->before = add(w, by.block_start, py.block_start);
  v->edges = add(w, v->before, add(w, by.block_end, py.block_end));
  b->padding[GMARK_CSS_SIDE_LEFT] = px.inline_start;
  b->padding[GMARK_CSS_SIDE_RIGHT] = px.inline_end;
  b->padding[GMARK_CSS_SIDE_TOP] = py.block_start;
  b->padding[GMARK_CSS_SIDE_BOTTOM] = py.block_end;
  return glay__page_safety(w->c, glay_box_pseudo(b->box), b->style, &b->safety, w->error);
}

/* `overflow` applies to margin boxes (appendix A). Nothing scrolls on paper: what is not visible is clipped. */
static GLAY_Result clip_to(Lay * w, const Box * b, GLAY_LogicalSize size, GLAY_FragmentBuilder * builder) {
  GLAY_FragmentScroll sc;
  GLAY_OverflowUsed ov;
  GLAY_Edges padding, border;
  GLAY_Result r = glay__overflow_read(&w->c->props, b->style, w->env, &ov, w->clamped, w->error);
  if (r != GLAY_OK || (ov.x == GLAY_OVERFLOW_VISIBLE && ov.y == GLAY_OVERFLOW_VISIBLE)) {
    return r;
  }
  if ((r = glay__read_padding_border(&w->c->props, b->style, &kFlow, b->axis[0].room, &padding, &border, w->clamped, w->error)) != GLAY_OK) {
    return r;
  }
  padding.block_start = b->padding[GMARK_CSS_SIDE_TOP];
  padding.block_end = b->padding[GMARK_CSS_SIDE_BOTTOM];
  memset(&sc, 0, sizeof sc);
  sc.scroll_container = ov.scroll;
  sc.inline_axis = ov.scroll ? GLAY_OVERFLOW_HIDDEN : ov.x;
  sc.block_axis = ov.scroll ? GLAY_OVERFLOW_HIDDEN : ov.y;
  sc.scrollport.offset.inline_offset = border.inline_start;
  sc.scrollport.offset.block_offset = border.block_start;
  sc.scrollport.size.inline_size = no_less(sub(w, sub(w, size.inline_size, border.inline_start), border.inline_end), glay_unit_zero());
  sc.scrollport.size.block_size = no_less(sub(w, sub(w, size.block_size, border.block_start), border.block_end), glay_unit_zero());
  sc.clip = glay__overflow_clip_edge(&ov, &kFlow, size, &padding, &border, w->clamped);
  return glay_fragment_builder_set_scroll(builder, &sc, w->error);
}

/* The fragment of a box that has its sizes, on the page. */
static GLAY_Result place(Lay * w, Box * b, GLAY_FragmentBuilder * page) {
  const Axis * h = &b->axis[0], * v = &b->axis[1];
  const bool bottom = glay__is_keyword(gmark_css_computed_root(b->style, w->c->props.baseline_shift), "bottom");
  const bool middle = glay__is_keyword(gmark_css_computed_root(b->style, w->c->props.alignment_baseline), "middle");
  const GLAY_Unit used[4] = {[GMARK_CSS_SIDE_TOP] = v->from, [GMARK_CSS_SIDE_RIGHT] = h->to, [GMARK_CSS_SIDE_BOTTOM] = v->to, [GMARK_CSS_SIDE_LEFT] = h->from};
  GLAY_FragmentBuilder * builder = NULL;
  GLAY_Fragment * f = NULL, * in;
  GLAY_LogicalRect content;
  GLAY_LogicalOffset at;
  GLAY_LogicalSize size, own;
  GLAY_Unit left;
  GLAY_Result r = lay_content(w, b);
  if (r != GLAY_OK) {
    return r;
  }
  in = (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(b->laid));
  own = glay_fragment_size_in(in, &kFlow);
  size.inline_size = add(w, h->content, h->edges);
  size.block_size = add(w, v->content, v->edges);
  content.offset.inline_offset = h->before;
  content.offset.block_offset = v->before;
  content.size.inline_size = h->content;
  content.size.block_size = v->content;
  at = content.offset;
  /* 'vertical-align' does here what it does to a table cell; content that has no room starts at the top. */
  left = no_less(sub(w, v->content, own.block_size), glay_unit_zero());
  at.block_offset = add(w, at.block_offset, bottom ? left : middle ? half(left) : glay_unit_zero());
  if (b->lines == 1 && !glay__start_is_low(&b->flow, 0)) {
    at.inline_offset = add(w, at.inline_offset, sub(w, h->content, own.inline_size));
  }
  if ((r = glay_fragment_builder_create(w->c->a, b->box, &kFlow, &builder, w->error)) != GLAY_OK ||
      (r = glay_fragment_builder_set_size(builder, size, w->error)) != GLAY_OK || (r = clip_to(w, b, size, builder)) != GLAY_OK ||
      (r = glay_fragment_builder_add_child(builder, in, at, w->error)) != GLAY_OK) {
    glay_fragment_builder_discard(builder);
    return r;
  }
  glay__fragment_builder_set_content(builder, content);
  glay__fragment_builder_set_padding(builder, b->padding);
  if ((r = glay_fragment_builder_finish(builder, &f, w->error)) != GLAY_OK) {
    return r;
  }
  at.inline_offset = add(w, add(w, b->origin[0], b->at[0]), h->from);
  at.block_offset = add(w, add(w, b->origin[1], b->at[1]), v->from);
  if ((r = glay_fragment_builder_add_child(page, f, at, w->error)) == GLAY_OK) {
    glay__fragment_builder_set_child_margins(page, glay__fragment_builder_child_count(page) - 1, used);
  }
  glay_fragment_unref(f);
  return r;
}

GLAY_Result glay__page_margins_lay(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_PageAxis * x, const GLAY_PageAxis * y,
    GLAY_FragmentBuilder * builder, bool * clamped, GLAY_Error * error) {
  /* The boxes by their place, clockwise from the top left corner: a corner, then the three of the side after it. */
  Lay w = {c, env, margins, clamped, error};
  Box boxes[GLAY_PAGE_MARGIN_BOXES];
  const GLAY_Unit zero = glay_unit_zero();
  const GLAY_Unit left = x->start, right = x->end, top = y->start, bottom = y->end;
  const GLAY_Unit across = sub(&w, sub(&w, x->page, left), right), down = sub(&w, sub(&w, y->page, top), bottom);
  const GLAY_Unit far_x = sub(&w, x->page, right), far_y = sub(&w, y->page, bottom);
  const GLAY_Unit rooms[8][4] = {{zero, zero, left, top}, {left, zero, across, top}, {far_x, zero, right, top}, {far_x, top, right, down},
      {far_x, far_y, right, bottom}, {left, far_y, across, bottom}, {zero, far_y, left, bottom}, {zero, top, left, down}};
  GLAY_Result r = GLAY_OK;
  memset(boxes, 0, sizeof boxes);
  for (int i = 0; r == GLAY_OK && i < GLAY_PAGE_MARGIN_BOXES; i++) {
    const GLAY_Unit * room = rooms[i / 4 * 2 + (i % 4 != 0)];
    boxes[i].box = margins->now.boxes[i] ? glay_box_tree_root(margins->now.boxes[i]) : NULL;
    r = boxes[i].box ? read_box(&w, &boxes[i], room[0], room[1], room[2], room[3]) : GLAY_OK;
  }
  for (int side = 0; r == GLAY_OK && side < 4; side++) {
    Box * corner = &boxes[4 * side];
    const bool backward = side >= 2; /* the bottom from right to left, the left from the bottom up */
    const int along = side % 2;      /* the axis its boxes share */
    Box * three[3];
    for (int i = 0; i < 3; i++) {
      Box * b = &boxes[4 * side + (backward ? 3 - i : 1 + i)];
      three[i] = b->box ? b : NULL;
    }
    if (corner->box) {
      const bool low[2] = {side == 0 || side == 3, side <= 1};
      r = fixed_axis(&w, corner, corner->lines, low[corner->lines]);
      r = r != GLAY_OK ? r : fixed_axis(&w, corner, !corner->lines, low[!corner->lines]);
    }
    /* Text along the side is as high as its lines are once they have their length; text across it takes its length from the margin. */
    for (int turn = 0; r == GLAY_OK && turn < 3; turn++) {
      for (int i = 0; r == GLAY_OK && turn != 1 && i < 3; i++) {
        if (three[i] && (three[i]->lines == along) == (turn == 2)) {
          r = fixed_axis(&w, three[i], !along, side == 0 || side == 3);
        }
      }
      if (r == GLAY_OK && turn == 1) {
        r = shared_axis(&w, three, along);
      }
    }
  }
  for (int i = 0; r == GLAY_OK && i < GLAY_PAGE_MARGIN_BOXES; i++) {
    r = boxes[i].box ? place(&w, &boxes[i], builder) : GLAY_OK;
  }
  for (int i = 0; i < GLAY_PAGE_MARGIN_BOXES; i++) {
    glay_layout_result_unref(boxes[i].laid);
  }
  return r;
}

/* ---- the footnote area ---- */

/* The edges and the width of the area, a block-level box in the page area; its `position` is the text's: "The bottom margin edge of the footnote area is
   positioned so that it touches the bottom of the page area". */
static GLAY_Result notes_read(Lay * w, Box * b, const GLAY_LogicalRect * area) {
  GLAY_Result r = read_box(w, b, area->offset.inline_offset, area->offset.block_offset, area->size.inline_size, area->size.block_size);
  memset(&b->safety, 0, sizeof b->safety); /* (no edge of the sheet is beside it) */
  b->axis[1].from = b->axis[1].start.value;
  b->axis[1].to = b->axis[1].end.value;
  return r;
}

/* The area's width and the margins beside it: `width`, `min-width` and `max-width` of `across`; where one of them is of the content, what it takes is not
   yet known, and `*content` says so. */
static GLAY_Result notes_width(Lay * w, Box * b, GLAY_NotesSize across[3], bool * content) {
  Axis * x = &b->axis[0];
  *content = false;
  for (int i = 0; i < 3; i++) {
    GLAY_SizeValue sv;
    GLAY_Result r = glay__read_size(b->style, glay__axis_property(&w->c->props, &kFlow, true, i), &sv, w->error);
    if (r != GLAY_OK) {
      return r;
    }
    across[i].kind = sv.kind;
    across[i].length = glay_unit_zero();
    *content = *content || glay__size_is_intrinsic(sv.kind);
  }
  if (!*content) {
    return fixed_axis(w, b, 0, false);
  }
  for (int i = 0; i < 3; i++) {
    bool is = false;
    GLAY_Result r = GLAY_OK;
    if (!glay__size_is_intrinsic(across[i].kind) || across[i].kind == GLAY_SV_FIT_CONTENT_FN) {
      r = length(w, b, 0, i, &is, &across[i].length);
      across[i].kind = across[i].kind == GLAY_SV_FIT_CONTENT_FN ? across[i].kind : is ? GLAY_SV_LENGTH : GLAY_SV_AUTO;
    }
    if (r != GLAY_OK) {
      return r;
    }
  }
  x->from = x->start.value;
  x->to = x->end.value;
  x->content = no_less(sub(w, sub(w, sub(w, x->room, x->from), x->to), x->edges), glay_unit_zero());
  return GLAY_OK;
}

GLAY_Result glay__page_notes_room(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_Box * box, GLAY_Unit width, GLAY_Unit height,
    GLAY_NotesArea * out, bool * clamped, GLAY_Error * error) {
  Lay w = {c, env, margins, clamped, error};
  GLAY_LogicalRect area;
  GLAY_Unit * const sizes[3] = {&out->height, &out->least, &out->most};
  bool is[3] = {false, false, false};
  Box b;
  GLAY_Result r;
  memset(&area, 0, sizeof area);
  memset(&b, 0, sizeof b);
  memset(out, 0, sizeof *out);
  area.size.inline_size = width;
  area.size.block_size = height;
  b.box = box;
  if ((r = notes_read(&w, &b, &area)) != GLAY_OK || (r = notes_width(&w, &b, out->across, &out->content_wide)) != GLAY_OK) {
    return r;
  }
  out->top = glay__is_keyword(gmark_css_computed_root(b.style, c->inl.p.float_), "top") || glay__is_keyword(gmark_css_computed_root(b.style, c->inl.p.float_), "block-start");
  for (int i = 0; i < 3; i++) {
    GLAY_SizeValue sv;
    /* (Along its blocks a size that is of the content is what it has without one.) */
    if ((r = glay__read_size(b.style, glay__axis_property(&c->props, &kFlow, false, i), &sv, error)) != GLAY_OK ||
        (!glay__size_is_intrinsic(sv.kind) && (r = length(&w, &b, 1, i, &is[i], sizes[i])) != GLAY_OK)) {
      return r;
    }
  }
  out->given = is[0];
  out->has_most = is[2];
  out->least = is[1] ? out->least : glay_unit_zero();
  if (out->given) {
    out->height = is[2] ? glay_unit_min_of(out->height, out->most) : out->height;
    out->height = no_less(out->height, out->least);
  }
  if (out->has_most) {
    out->most = no_less(out->most, out->least);
  }
  out->width = out->available = b.axis[0].content;
  out->outside = add(&w, add(&w, b.axis[1].from, b.axis[1].to), b.axis[1].edges);
  return GLAY_OK;
}

GLAY_Result glay__page_notes_box(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_Fragment ** out,
    GLAY_LogicalOffset * out_at, GLAY_Unit used[4], bool * clamped, GLAY_Error * error) {
  Lay w = {c, env, margins, clamped, error};
  GLAY_FragmentBuilder * builder = NULL;
  GLAY_Fragment * f = NULL;
  GLAY_LogicalRect content;
  GLAY_LogicalOffset at;
  GLAY_LogicalSize size;
  Box b;
  GLAY_Result r;
  *out = NULL;
  memset(&b, 0, sizeof b);
  b.box = glay_box_tree_root(margins->now.notes);
  b.style = style_of(b.box);
  if ((r = read_box(&w, &b, area->offset.inline_offset, area->offset.block_offset, area->size.inline_size, area->size.block_size)) != GLAY_OK) {
    return r;
  }
  memset(&b.safety, 0, sizeof b.safety);
  GLAY_NotesSize across[3];
  bool content_wide = false;
  if ((r = notes_width(&w, &b, across, &content_wide)) != GLAY_OK) {
    return r;
  }
  if (margins->notes_content_wide) {
    /* A block-level box of that width: what is left beside it goes to its `auto` margins. */
    Axis * x = &b.axis[0];
    const GLAY_Unit free = sub(&w, sub(&w, sub(&w, sub(&w, x->room, x->start.value), x->end.value), x->edges), margins->notes_width);
    x->content = margins->notes_width;
    x->from = x->start.value;
    if (glay_unit_cmp(free, glay_unit_zero()) > 0 && x->start.is_auto) {
      x->from = x->end.is_auto ? half(free) : free;
    }
    x->to = sub(&w, sub(&w, sub(&w, x->room, x->from), x->edges), x->content);
  }
  const Axis * h = &b.axis[0];
  Axis * v = &b.axis[1];
  v->from = v->start.value;
  v->to = v->end.value;
  v->content = margins->notes_height;
  used[GMARK_CSS_SIDE_TOP] = v->from;
  used[GMARK_CSS_SIDE_RIGHT] = h->to;
  used[GMARK_CSS_SIDE_BOTTOM] = v->to;
  used[GMARK_CSS_SIDE_LEFT] = h->from;
  size.inline_size = add(&w, h->content, h->edges);
  size.block_size = add(&w, v->content, v->edges);
  content.offset.inline_offset = h->before;
  content.offset.block_offset = v->before;
  content.size.inline_size = h->content;
  content.size.block_size = v->content;
  r = glay_fragment_builder_create(c->a, b.box, &kFlow, &builder, error);
  r = r != GLAY_OK ? r : glay_fragment_builder_set_size(builder, size, error);
  r = r != GLAY_OK ? r : clip_to(&w, &b, size, builder);
  for (size_t i = 0; r == GLAY_OK && i < margins->noted_count; i++) {
    at = content.offset;
    at.block_offset = add(&w, at.block_offset, margins->noted_at[i]);
    r = glay_fragment_builder_add_child(builder, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(margins->noted[i])), at, error);
  }
  if (r != GLAY_OK) {
    glay_fragment_builder_discard(builder);
    return r;
  }
  glay__fragment_builder_set_content(builder, content);
  glay__fragment_builder_set_padding(builder, b.padding);
  if ((r = glay_fragment_builder_finish(builder, &f, error)) != GLAY_OK) {
    return r;
  }
  at.inline_offset = add(&w, b.origin[0], h->from);
  if (margins->notes_at_top) {
    at.block_offset = add(&w, b.origin[1], v->from);
  }
  else {
    at.block_offset = sub(&w, sub(&w, add(&w, b.origin[1], area->size.block_size), v->to), size.block_size);
    margins->notes_top = sub(&w, sub(&w, at.block_offset, v->from), area->offset.block_offset);
  }
  *out = f;
  *out_at = at;
  return r;
}

GLAY_Result glay__page_notes_place(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_FragmentBuilder * page,
    bool * clamped, GLAY_Error * error) {
  GLAY_Fragment * f = NULL;
  GLAY_LogicalOffset at;
  GLAY_Unit used[4];
  GLAY_Result r;
  if (!margins->noted_count) {
    return GLAY_OK;
  }
  if ((r = glay__page_notes_box(c, env, margins, area, &f, &at, used, clamped, error)) == GLAY_OK &&
      (r = glay_fragment_builder_add_child(page, f, at, error)) == GLAY_OK) {
    glay__fragment_builder_set_child_margins(page, glay__fragment_builder_child_count(page) - 1, used);
  }
  glay_fragment_unref(f);
  return r;
}
