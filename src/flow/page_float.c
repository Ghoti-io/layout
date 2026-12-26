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
 * anchor on it that none has taken is built in a tree of its own and laid out, and it is given room at the top or the foot of the page or left
 * to the next one, after which the page is laid out again. A float once given room stays, wherever its anchor then goes, so this ends.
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

#include "../style/length_internal.h"

#include <string.h>

static bool word(const GMARK_CSS_Value * v, const char * a, const char * b) {
  return glay__is_keyword(v, a) || glay__is_keyword(v, b);
}

static bool at_foot(const GMARK_CSS_Value * v) {
  return word(v, "block-end", "bottom");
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
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->inl.p.float_);
  *built = false;
  if (pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_BEFORE && pseudo != GLAY_PSEUDO_AFTER) {
    return glay__gen_refuse(c, n, pseudo, "a page float that is a pseudo-element", "7.Z4b", error);
  }
  if (c->running_node && c->running_note != GLAY_NOTE_NONE && (n != c->running_node || pseudo != c->running_pseudo)) {
    return glay__gen_refuse(c, n, pseudo, "a page float in a page float or a footnote", "7.Z4b", error);
  }
  if (gmark_css_flow_axis(&c->icb_flow, true) != GMARK_CSS_AXIS_HORIZONTAL) {
    return glay__gen_refuse(c, n, pseudo, "a page float in a document of vertical text", "7.Z4b", error);
  }
  if (word(v, "left", "right") || word(v, "inline-start", "inline-end")) {
    return glay__gen_refuse(c, n, pseudo, "a page float at an inline side", "7.Z4b", error);
  }
  if (!word(v, "block-start", "top") && !at_foot(v)) {
    return glay__gen_refuse(c, n, pseudo, "a page float that snaps", "7.Z4b", error);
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

/* ---- what is kept ---- */

void glay__page_floats_record_free(GLAY_Context * c, GLAY_PageRecord * record) {
  for (size_t i = 0; i < record->float_count; i++) {
    glay__gen_tree_drop(c, record->floats[i]);
  }
  c->a->free_fn(c->a->ctx, record->floats);
  c->a->free_fn(c->a->ctx, record->floats_left);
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
  bool closed[2]; /* by `clear`: no more at the top, at the foot */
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
    r = glay__gen_running(c, in, &one, 1, making, &m, w->error);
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
static GLAY_Result offset_of(Floats * w, const GMARK_CSS_Computed_Style * style, GLAY_Unit extent, GLAY_Unit * out) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, w->c->props.float_offset);
  const GLAY_Unit rest = glay_unit_max_of(glay_unit_sub(w->height, extent, w->clamped), glay_unit_zero());
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  double px = 0;
  GLAY_Result r = glay__length_px(v, &rest, glay__used_zoom(style), &px, &kind, w->error);
  *out = glay_unit_zero();
  if (r == GLAY_OK && kind == GLAY_LENGTH_RESOLVED) {
    (void)glay_unit_from_px(px, out, w->clamped);
  }
  return r;
}

/* Lay the float `name` out and give it room on this page, or leave it to the next. */
static GLAY_Result take(Floats * w, size_t name, bool waited, bool * placed) {
  GLAY_Context * c = w->c;
  const GMARK_CSS_Computed_Style * style = c->page_names[name].style;
  const bool foot = at_foot(gmark_css_computed_root(style, c->inl.p.float_));
  const GMARK_CSS_Value * clear = gmark_css_computed_root(style, c->props.clear);
  GLAY_BoxTree * tree = NULL;
  GLAY_LayoutResult * laid = NULL;
  GLAY_ConstraintSpace space;
  GLAY_Unit extent, offset, need, both;
  GLAY_Result r;
  *placed = false;
  c->page_names[name].taken = c->paging->in->number;
  if (w->closed[foot]) {
    return leave(w, name, c->paging->in->number + 1, false);
  }
  if ((r = float_boxes(w, name, &tree)) != GLAY_OK) {
    return r;
  }
  glay_space_init(&space);
  space.flow = gmark_css_computed_flow(w->page);
  space.environment = w->env;
  space.available_inline.kind = space.percent_inline.kind = space.percent_block.kind = GLAY_SIZE_DEFINITE;
  space.available_inline.value = space.percent_inline.value = w->width;
  space.percent_block.value = w->height;
  space.fixed_inline = space.available_inline;
  if ((r = glay_layout(glay_box_tree_root(tree), &space, &c->limits, c->a, &laid, w->error)) != GLAY_OK ||
      (r = offset_of(w, style, extent = glay_fragment_size(glay_layout_result_fragment(laid)).block_size, &offset)) != GLAY_OK) {
    goto done;
  }
  /* "Float references can grow up to the their max-height": a float that no page holds is given one of its own. */
  need = glay_unit_max_of(glay_unit_add(offset, extent, w->clamped), glay_unit_zero());
  both = glay_unit_add(w->top, w->foot, w->clamped);
  /* One that fills the page leaves no room for what its anchor is in: it has the next page, with nothing of the document. */
  if ((glay_unit_cmp(both, glay_unit_zero()) > 0 && glay_unit_cmp(glay_unit_add(both, need, w->clamped), w->height) > 0) ||
      (!waited && glay_unit_cmp(need, w->height) >= 0)) {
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
  w->items[w->count].at = foot ? w->foot : glay_unit_add(w->top, offset, w->clamped);
  w->items[w->count].extent = need;
  w->items[w->count].laid = laid;
  w->trees[w->count++] = tree;
  if (foot) {
    w->foot = glay_unit_add(w->foot, need, w->clamped);
  }
  else {
    w->top = glay_unit_add(w->top, need, w->clamped);
  }
  w->closed[0] = w->closed[0] || word(clear, "block-start", "top") || word(clear, "both-block", "all");
  w->closed[1] = w->closed[1] || at_foot(clear) || word(clear, "both-block", "all");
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
  w.width = width;
  w.height = height;
  w.clamped = clamped;
  w.error = error;
  for (size_t i = 0; i < c->page_name_count; i++) {
    if (c->page_names[i].floated && c->page_names[i].taken >= number) {
      c->page_names[i].taken = 0; /* (this page is laid out again) */
    }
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
    const GLAY_Unit between = glay_unit_max_of(glay_unit_sub(height, both, clamped), glay__least_progress(env));
    glay_layout_result_unref(res);
    res = NULL;
    glay__page_margins_free(c, margins);
    memset(margins, 0, sizeof *margins);
    margins->now.ended = false;
    if ((r = glay__page_notes_settle(c, env, style, width, between, spread, document && (ended || glay_unit_cmp(both, glay_unit_zero()) == 0 || glay_unit_cmp(both, height) < 0),
             margins, &res, room, clamped, error)) != GLAY_OK) {
      break;
    }
    if (!res) {
      break;
    }
    w.at = glay__page_counters_point(c, glay_layout_result_fragment(res));
    /* Those whose anchors are on the page, in document order, until one takes room: the page is then laid out again. */
    for (placed = false; r == GLAY_OK && !placed; next++) {
      while (next < c->page_name_count && !(c->page_names[next].floated && !c->page_names[next].taken && c->page_names[next].place.page == number)) {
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
  c->a->free_fn(c->a->ctx, w.refusals);
  *out = res;
  return r;
}

GLAY_Result glay__page_floats_place(GLAY_PageMargins * margins, const GLAY_LogicalRect * area, GLAY_FragmentBuilder * page, bool * clamped, GLAY_Error * error) {
  /* The floats at the foot end above the footnote area, in document order. */
  const GLAY_Unit foot = glay_unit_sub(margins->notes_top, margins->floats_foot, clamped);
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < margins->float_count; i++) {
    const GLAY_FloatLaid * f = &margins->floats[i];
    GLAY_LogicalOffset at = area->offset;
    at.block_offset = glay_unit_add(at.block_offset, f->foot ? glay_unit_add(foot, f->at, clamped) : glay_unit_add(margins->notes_above, f->at, clamped), clamped);
    r = glay_fragment_builder_add_child(page, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(f->laid)), at, error);
  }
  return r;
}
