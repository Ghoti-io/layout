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
 * Pages (CSS Paged Media 3): the entry that lays a document out one page at a time (context.h), and the page box: its style, its
 * size and its page area, which is the initial containing block of what is on the page.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/run.h>

#include "block_internal.h"
#include "break_internal.h"
#include "gen_internal.h"
#include "page_internal.h"
#include "placed.h"

#include <string.h>

static GLAY_Result page_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A page box is laid out by its context, not by a parent", "page");
}

void glay__page_modes_init(GLAY_PageModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->page = (GLAY_Mode){.name = "page", .step = page_step, .ctx = &modes->data};
}

/* A page's logical sides are its physical ones. */
static const GMARK_CSS_Flow kFlow = {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED};

/* ---- page boxes ---- */

void glay__page_boxes_free(GLAY_Context * c) {
  for (size_t i = 0; i < c->page_box_count; i++) {
    if (c->page_boxes[i]) {
      gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay_box_style(c->page_boxes[i])));
    }
    glay__page_record_free(c, &c->page_records[i]);
  }
  c->a->free_fn(c->a->ctx, c->page_boxes);
  c->a->free_fn(c->a->ctx, c->page_records);
  glay_box_tree_destroy(c->page_tree);
  glay__placed_unref(c->page_told);
  glay__placed_unref(c->page_found);
  glay_layout_result_unref(c->page_first);
  c->page_told = c->page_found = NULL;
  c->page_first = NULL;
  c->page_boxes = NULL;
  c->page_records = NULL;
  c->page_box_count = 0;
  c->page_tree = NULL;
}

/* The box of page `number`, with `style`, which it takes over even where this fails. */
static GLAY_Result page_box(GLAY_Context * c, uint32_t number, GMARK_CSS_Computed_Style * style, uint64_t version, GLAY_Box ** out,
    GLAY_Error * error) {
  GLAY_BoxInit init;
  GLAY_Box * all = NULL;
  GLAY_Result r = GLAY_OK;
  if (number > c->page_box_count) {
    const size_t count = c->page_box_count * 2 > number ? c->page_box_count * 2 : (size_t)number + 7;
    GLAY_Box ** grown = (GLAY_Box **)c->a->realloc_fn(c->a->ctx, c->page_boxes, count * sizeof *grown);
    GLAY_PageRecord * records;
    c->page_boxes = grown ? grown : c->page_boxes;
    records = grown ? (GLAY_PageRecord *)c->a->realloc_fn(c->a->ctx, c->page_records, count * sizeof *records) : NULL;
    c->page_records = records ? records : c->page_records;
    if (!records) {
      gmark_css_computed_free(style);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory listing the boxes of pages", NULL);
    }
    memset(grown + c->page_box_count, 0, (count - c->page_box_count) * sizeof *grown);
    memset(records + c->page_box_count, 0, (count - c->page_box_count) * sizeof *records);
    c->page_box_count = count;
  }
  *out = c->page_boxes[number - 1];
  if (*out) {
    const void * old = glay_box_style(*out);
    glay__box_set_style(*out, style, version);
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(old));
    return GLAY_OK;
  }
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->page.page;
  /* The root of their tree is no page: it holds them. */
  if (!c->page_tree && ((r = glay_box_tree_create(c->a, &c->limits, &c->page_tree, error)) != GLAY_OK ||
                           (r = glay_box_tree_append(c->page_tree, NULL, &init, &all, error)) != GLAY_OK)) {
    glay_box_tree_destroy(c->page_tree);
    c->page_tree = NULL;
  }
  if (r == GLAY_OK) {
    init.node = c->tree->root(c->tree->user);
    init.anonymous = !init.node;
    init.pseudo = init.node ? GLAY_PSEUDO_PAGE : GLAY_PSEUDO_NONE;
    init.style = style;
    init.style_version = version;
    r = glay_box_tree_append(c->page_tree, glay_box_tree_root(c->page_tree), &init, out, error);
  }
  if (r != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  c->page_boxes[number - 1] = *out;
  return GLAY_OK;
}

/* ---- which page it is ---- */

/* The side of page `number`. "In documents with a left-to-right page progression the first page of the document is a right page, and
   vice versa": the progression is the inline base direction of horizontal lines and the block flow direction of vertical ones
   (CSS Paged Media 3, 3.3). A side that `break-before` asks for where nothing precedes it, at the root, is page 1's. */
static GMARK_CSS_Page_Side side_of(const GLAY_Context * c, const GLAY_Box * root, uint32_t number, GMARK_CSS_Page_Side * recto) {
  const bool right = glay__start_is_low(&c->icb_flow, 0);
  GLAY_BreakWish wish = {0, 0, 0};
  bool first;
  *recto = right ? GMARK_CSS_PAGE_SIDE_RIGHT : GMARK_CSS_PAGE_SIDE_LEFT;
  if (root) {
    wish = glay__break_wish_at(&c->props, &c->icb_flow, true, root, false);
  }
  first = !(wish.force & GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE)) ? right
      : wish.side == GLAY_BREAK_SIDE_LEFT ? false
      : wish.side == GLAY_BREAK_SIDE_RIGHT ? true
      : wish.side == GLAY_BREAK_SIDE_VERSO ? !right
      : right;
  return (number % 2 != 0) == first ? GMARK_CSS_PAGE_SIDE_RIGHT : GMARK_CSS_PAGE_SIDE_LEFT;
}

/* Whether a page of side `side` stays blank before what `from` goes on with, which was broken off for a page of the other side. */
static bool is_blank(const GLAY_BreakToken * from, GMARK_CSS_Page_Side side, GMARK_CSS_Page_Side recto) {
  const GLAY_BreakWish wish = from ? glay_break_token_wish(from) : (GLAY_BreakWish){0, 0, 0};
  if (!from || glay_break_token_cause(from) != GLAY_BREAK_CAUSE_FORCED || !(wish.force & GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE))) {
    return false;
  }
  switch (wish.side) {
  case GLAY_BREAK_SIDE_LEFT: return side != GMARK_CSS_PAGE_SIDE_LEFT;
  case GLAY_BREAK_SIDE_RIGHT: return side != GMARK_CSS_PAGE_SIDE_RIGHT;
  case GLAY_BREAK_SIDE_RECTO: return side != recto;
  case GLAY_BREAK_SIDE_VERSO: return side == recto;
  default: return false;
  }
}

/* The page's name (CSS Paged Media 3, 7.1): the start page value of what begins on it, or the used value of what goes on. */
static const GMARK_CSS_Value * name_of(const GLAY_Context * c, const GLAY_Box * root, const GLAY_BreakToken * from) {
  if (!from) {
    return root ? glay__page_name(&c->props, root, false) : NULL;
  }
  return glay__page_name_from(&c->props, from);
}

/* ---- its size ---- */

/* A size of a page, `px` of at least 0, to the nearest unit and not cut down to one as other lengths are: a page of 148mm is 559.37 px,
   which Chromium makes 559 24/64 and Firefox 559 22/60, the nearest of its own units. */
static GLAY_Unit nearest(double px, bool * clamped) {
  GLAY_Unit u = glay_unit_zero();
  (void)glay_unit_from_px(px + 0.5 / GLAY_UNIT_PER_PX, &u, clamped);
  return u;
}

/* `size` (7.1), of a page the caller would make `*w` by `*h`; and `page-orientation` (7.2). */
static GLAY_Result page_size(GLAY_Context * c, GLAY_Paging * p, const GMARK_CSS_Computed_Style * style, GLAY_Unit * w, GLAY_Unit * h,
    bool * clamped, GLAY_Error * error) {
  static const struct {
    const char * name;
    double width, height; /* in CSS px */
  } sizes[] = {
#define MM(v) ((v) * 96.0 / 25.4)
      {"a5", MM(148), MM(210)}, {"a4", MM(210), MM(297)}, {"a3", MM(297), MM(420)}, {"b5", MM(176), MM(250)}, {"b4", MM(250), MM(353)},
      {"jis-b5", MM(182), MM(257)}, {"jis-b4", MM(257), MM(364)}, {"letter", 816, 1056}, {"legal", 816, 1344}, {"ledger", 1056, 1632},
#undef MM
  };
  GMARK_CSS_Atrule_Descriptor d;
  double lengths[2];
  const GMARK_CSS_Value * v;
  bool found = false;
  GLAY_Result r;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_PAGE_DESCRIPTOR)) {
    return GLAY_OK;
  }
  memset(&d, 0, sizeof d);
  if ((r = c->tree->page_descriptor(c->tree->user, &p->context, GLAY_PSEUDO_PAGE, style, "page-orientation", &d, lengths, &found, error)) != GLAY_OK) {
    return r;
  }
  v = found && d.set ? gmark_css_value_set_root(d.set) : NULL;
  p->rotation = !v ? 0 : glay__is_keyword(v, "rotate-left") ? -90 : glay__is_keyword(v, "rotate-right") ? 90 : 0;
  found = false;
  if ((r = c->tree->page_descriptor(c->tree->user, &p->context, GLAY_PSEUDO_PAGE, style, "size", &d, lengths, &found, error)) != GLAY_OK) {
    return r;
  }
  v = found && d.set ? gmark_css_value_set_root(d.set) : NULL;
  if (v) {
    const GMARK_CSS_Value * parts = v->kind == GMARK_CSS_VAL_LIST ? v->children : v;
    const size_t count = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
    bool portrait = false, landscape = false;
    if (count && parts[0].kind != GMARK_CSS_VAL_KEYWORD) {
      const GLAY_Unit width = nearest(lengths[0] * c->dpr, clamped), height = nearest(lengths[1] * c->dpr, clamped);
      if (glay_unit_cmp(width, glay_unit_zero()) > 0 && glay_unit_cmp(height, glay_unit_zero()) > 0) {
        *w = width;
        *h = height;
      }
      return GLAY_OK; /* (no page is of no size: it is as `auto` then, in both pinned browsers) */
    }
    for (size_t i = 0; i < count; i++) {
      portrait = portrait || glay__is_keyword(&parts[i], "portrait");
      landscape = landscape || glay__is_keyword(&parts[i], "landscape");
      for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
        if (glay__is_keyword(&parts[i], sizes[k].name)) {
          *w = nearest(sizes[k].width * c->dpr, clamped);
          *h = nearest(sizes[k].height * c->dpr, clamped);
        }
      }
    }
    if ((portrait && glay_unit_cmp(*w, *h) > 0) || (landscape && glay_unit_cmp(*w, *h) < 0)) {
      const GLAY_Unit t = *w;
      *w = *h;
      *h = t;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__page_safety(GLAY_Context * c, GLAY_Pseudo area, const GMARK_CSS_Computed_Style * style, GLAY_PageSafety * out, GLAY_Error * error) {
  GMARK_CSS_Atrule_Descriptor d;
  double lengths[2];
  bool found = false;
  memset(out, 0, sizeof *out);
  memset(&d, 0, sizeof d);
  if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_PAGE_DESCRIPTOR)) {
    const GLAY_Result r = c->tree->page_descriptor(c->tree->user, &c->paging->context, area, style, "page-margin-safety", &d, lengths, &found, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (found && d.set) {
    out->clamp = glay__is_keyword(gmark_css_value_set_root(d.set), "clamp");
    out->add = glay__is_keyword(gmark_css_value_set_root(d.set), "add");
    for (int i = 0; i < 4; i++) {
      out->inset[i] = glay__device(c->paging->in->safe_inset[i], c->dpr);
    }
  }
  return GLAY_OK;
}

/* "clamp: The used margin values will be the maximum of the resolved value, and <safe-printable-inset> for the given side. add: ... the
   resolved value, plus <safe-printable-inset>" (CSS Paged Media 3). */
GLAY_Unit glay__page_safe(const GLAY_PageSafety * safety, int side, GLAY_Unit margin, bool * clamped) {
  return safety->add ? glay_unit_add(margin, safety->inset[side], clamped) : safety->clamp ? glay_unit_max_of(margin, safety->inset[side]) : margin;
}

/* A sizing property of the axis as a size of the content box. `*is` false: `auto`, `none`, or a keyword that asks for the size of a
   content, which a page box has none of. */
static GLAY_Result page_length(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, const GLAY_PageAxis * x,
    bool border_box, bool * is, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Result r = glay__read_size(style, property, &sv, error);
  *is = false;
  if (r != GLAY_OK || sv.kind != GLAY_SV_LENGTH || gmark_css_value_anchor(sv.value, &(GMARK_CSS_Anchor_Function){0}) ||
      (r = glay_length_resolve(sv.value, &x->page, sv.zoom, out, &kind, clamped, error)) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return r;
  }
  if (border_box) {
    *out = glay_unit_sub(*out, x->edges, clamped);
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  *is = true;
  return glay__calc_content(&sv, &x->page, border_box, x->edges, out, clamped, error);
}

/* The used size and margins in one axis: "calculated exactly as for a non-replaced block element in normal flow", the vertical axis as the
   horizontal one, and "if the values are over-constrained, instead of ignoring any margins, the containing block is resized to coincide with the margin
   edges of the page box" (7.1.2). `safety`: of the sides across the page (left and right) or down it. */
static GLAY_Result page_axis(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool across, GLAY_Margin start, GLAY_Margin end, const GLAY_PageSafety * safety, GLAY_PageAxis * x, bool * clamped, GLAY_Error * error) {
  const int sides[2] = {across ? GMARK_CSS_SIDE_LEFT : GMARK_CSS_SIDE_TOP, across ? GMARK_CSS_SIDE_RIGHT : GMARK_CSS_SIDE_BOTTOM};
  const bool border_box = glay__border_box(props, style);
  GLAY_Unit most = glay_unit_zero(), least = glay_unit_zero(), rest;
  bool given, has_most, has_least;
  GLAY_Result r;
  if ((r = page_length(style, glay__axis_property(props, flow, across, 0), x, border_box, &given, &x->content, clamped, error)) != GLAY_OK ||
      (r = page_length(style, glay__axis_property(props, flow, across, 1), x, border_box, &has_least, &least, clamped, error)) != GLAY_OK ||
      (r = page_length(style, glay__axis_property(props, flow, across, 2), x, border_box, &has_most, &most, clamped, error)) != GLAY_OK) {
    return r;
  }
  x->start = glay__page_safe(safety, sides[0], start.value, clamped); /* (`auto` is 0) */
  x->end = glay__page_safe(safety, sides[1], end.value, clamped);
  rest = glay_unit_sub(glay_unit_sub(glay_unit_sub(x->page, x->start, clamped), x->end, clamped), x->edges, clamped);
  if (!given) {
    x->content = rest;
  }
  if (has_most && glay_unit_cmp(x->content, most) > 0) {
    x->content = most;
    given = true;
  }
  if (has_least && glay_unit_cmp(x->content, least) < 0) {
    x->content = least;
    given = true;
  }
  if (!given) {
    return GLAY_OK;
  }
  if (start.is_auto || end.is_auto) { /* they are resolved without it */
    x->start = start.is_auto ? glay_unit_zero() : x->start;
    x->end = end.is_auto ? glay_unit_zero() : x->end;
    rest = glay_unit_sub(glay_unit_sub(glay_unit_sub(x->page, x->start, clamped), x->end, clamped), x->edges, clamped);
  }
  rest = glay_unit_sub(rest, x->content, clamped);
  if (glay_unit_cmp(rest, glay_unit_zero()) > 0 && (start.is_auto || end.is_auto)) {
    x->start = start.is_auto ? (end.is_auto ? glay_unit_from_raw(glay_unit_to_raw(rest) / 2, clamped) : rest) : x->start;
    x->end = end.is_auto ? (start.is_auto ? glay_unit_sub(rest, x->start, clamped) : rest) : x->end;
  }
  x->start = start.is_auto ? glay__page_safe(safety, sides[0], x->start, clamped) : x->start;
  x->end = end.is_auto ? glay__page_safe(safety, sides[1], x->end, clamped) : x->end;
  x->page = glay_unit_add(glay_unit_add(x->start, x->end, clamped), glay_unit_add(x->edges, x->content, clamped), clamped);
  return GLAY_OK;
}

/* The page box: `x` across it and `y` down it, and its padding by GMARK_CSS_Side. */
static GLAY_Result page_edges(GLAY_Context * c, GLAY_Paging * p, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_PageAxis * x, GLAY_PageAxis * y, GLAY_Unit padding[4], GLAY_LogicalOffset * area, bool * clamped, GLAY_Error * error) {
  const GLAY_Unit zero = glay_unit_zero();
  GLAY_Edges px, bx, py, by;
  GLAY_Margin left, right, top, bottom, unused[2];
  GLAY_PageSafety safety;
  GLAY_Result r;
  memset(x, 0, sizeof *x);
  memset(y, 0, sizeof *y);
  x->page = glay__device(p->in->width, c->dpr);
  y->page = glay__device(p->in->height, c->dpr);
  if ((r = page_size(c, p, style, &x->page, &y->page, clamped, error)) != GLAY_OK ||
      /* Percentages are of the page in their own axis (6). */
      (r = glay__read_padding_border(&c->props, style, flow, x->page, &px, &bx, clamped, error)) != GLAY_OK ||
      (r = glay__read_padding_border(&c->props, style, flow, y->page, &py, &by, clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(&c->props, style, flow, x->page, &left, &right, &unused[0], &unused[1], clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(&c->props, style, flow, y->page, &unused[0], &unused[1], &top, &bottom, clamped, error)) != GLAY_OK) {
    return r;
  }
  x->edges = glay_unit_add(glay_unit_add(px.inline_start, px.inline_end, clamped), glay_unit_add(bx.inline_start, bx.inline_end, clamped), clamped);
  y->edges = glay_unit_add(glay_unit_add(py.block_start, py.block_end, clamped), glay_unit_add(by.block_start, by.block_end, clamped), clamped);
  if ((r = glay__page_safety(c, GLAY_PSEUDO_PAGE, style, &safety, error)) != GLAY_OK ||
      (r = page_axis(&c->props, style, flow, true, left, right, &safety, x, clamped, error)) != GLAY_OK ||
      (r = page_axis(&c->props, style, flow, false, top, bottom, &safety, y, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (glay_unit_cmp(x->content, zero) <= 0 || glay_unit_cmp(y->content, zero) <= 0 || glay_unit_cmp(x->page, zero) <= 0 ||
      glay_unit_cmp(y->page, zero) <= 0) {
    /* Nothing could be on it, and the document would never end: the page the caller has, with no edges. */
    memset(padding, 0, 4 * sizeof *padding);
    memset(area, 0, sizeof *area);
    memset(x, 0, sizeof *x);
    memset(y, 0, sizeof *y);
    x->page = x->content = glay__device(p->in->width, c->dpr);
    y->page = y->content = glay__device(p->in->height, c->dpr);
    return GLAY_OK;
  }
  padding[GMARK_CSS_SIDE_LEFT] = px.inline_start;
  padding[GMARK_CSS_SIDE_RIGHT] = px.inline_end;
  padding[GMARK_CSS_SIDE_TOP] = py.block_start;
  padding[GMARK_CSS_SIDE_BOTTOM] = py.block_end;
  area->inline_offset = glay_unit_add(x->start, glay_unit_add(bx.inline_start, px.inline_start, clamped), clamped);
  area->block_offset = glay_unit_add(y->start, glay_unit_add(by.block_start, py.block_start, clamped), clamped);
  return GLAY_OK;
}

/* ---- laying it out ---- */

/* What the pages before told. A positioned box may turn out to begin on an earlier page than the one that found it, which the caller has
   already. So the pages are laid out again (glay_context_pages_settled()), told of all such boxes from the start; one of them may hold
   another, so that takes as many layouts as they are deep. */

/* Page 1 begins: it and those after it are told what the ones before them found, if they are the pages of the same document asked for alike. */
static GLAY_Result pages_begin(GLAY_Context * c, const GLAY_ConstraintSpace * key, uint64_t version, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (c->page_found && c->page_first && glay_layout_result_admits(c->page_first, key) && c->page_styled == version &&
      glay__box_serial(glay_box_tree_root(c->boxes)) <= c->page_made) {
    r = glay__placed_join(c->a, &c->page_told, c->page_found, NULL, error);
  }
  else {
    glay__placed_unref(c->page_told);
    c->page_told = NULL;
  }
  glay__placed_unref(c->page_found);
  glay_layout_result_unref(c->page_first);
  c->page_found = NULL;
  c->page_first = NULL;
  return r;
}

static void page_first(GLAY_Context * c, GLAY_LayoutResult * res, uint64_t made, uint64_t version) {
  c->page_first = glay_layout_result_ref(res);
  c->page_made = made;
  c->page_styled = version;
}

/* What the page area `res` found for earlier pages. */
static GLAY_Result pages_find(GLAY_Context * c, const GLAY_LayoutResult * res, GLAY_Error * error) {
  GLAY_PlacedBoxes * found = glay_layout_result_outputs(res)->placed, * all = glay__placed_ref(c->page_told);
  bool grew = true;
  GLAY_Result r;
  if (!found) {
    glay__placed_unref(all);
    return GLAY_OK;
  }
  r = glay__placed_join(c->a, &all, found, &grew, error);
  glay__placed_unref(all);
  if (r == GLAY_OK && !grew) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A positioned box was given its page and is asked for again", NULL);
  }
  return r != GLAY_OK ? r : glay__placed_join(c->a, &c->page_found, found, NULL, error);
}

/* The document's part on this page, in a page area `width` by `height`: from `from`, NULL for its start. `spread`: a spread ends with it. */
static GLAY_Result page_area(GLAY_Context * c, const GLAY_Environment * env, GLAY_Unit width, GLAY_Unit height, bool spread, const GLAY_BreakToken * from,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  const GLAY_Box * icb = glay_box_tree_root(c->boxes);
  const bool lines = gmark_css_flow_axis(&c->icb_flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  GLAY_LayoutResult * res = NULL;
  GLAY_ConstraintSpace space;
  GLAY_BreakPoint * better;
  GLAY_Result r;
  glay_space_init(&space);
  space.flow = c->icb_flow;
  space.environment = env;
  space.available_inline.kind = space.available_block.kind = GLAY_SIZE_DEFINITE;
  space.available_inline.value = lines ? width : height;
  space.available_block.value = lines ? height : width;
  space.percent_inline = space.available_inline;
  space.percent_block = space.available_block;
  /* (`max_pages` bounds them, not `max_fragmentainers`.) */
  if ((r = glay__fragmentainer_enter(&space, GLAY_FRAGMENTATION_PAGE, space.available_block.value, 0, 0, from, &c->limits, error)) != GLAY_OK) {
    return r;
  }
  space.fragmentainer.later = from != NULL;
  space.fragmentainer.spread = spread;
  space.fragmentainer.blank = c->paging->context.blank;
  space.placed = c->page_told;
  if ((r = from ? glay_resume(icb, &space, from, &c->limits, c->a, &res, error)
                : glay_layout(icb, &space, &c->limits, c->a, &res, error)) != GLAY_OK) {
    return r;
  }
  if ((better = glay__fragmentainer_better(res)) != NULL) {
    GLAY_LayoutResult * first = res;
    space.stop_at = better;
    res = NULL;
    r = from ? glay_resume(icb, &space, from, &c->limits, c->a, &res, error) : glay_layout(icb, &space, &c->limits, c->a, &res, error);
    glay_layout_result_unref(first);
  }
  *out = res;
  return r != GLAY_OK ? r : pages_find(c, res, error);
}

/* What the page's own answer depends on besides the document: the caller's size, and the environment. */
static void page_key(const GLAY_Paging * p, const GLAY_Environment * env, GLAY_ConstraintSpace * key, GLAY_Dependencies * deps) {
  glay_space_init(key);
  key->flow = kFlow;
  key->environment = env;
  key->available_inline.kind = key->available_block.kind = GLAY_SIZE_DEFINITE;
  key->available_inline.value = p->in->width;
  key->available_block.value = p->in->height;
  glay_deps_init(deps);
  glay_deps_exact(deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_AVAILABLE_INLINE, p->in->width);
  glay_deps_exact(deps, GLAY_FIELD_AVAILABLE_BLOCK, p->in->height);
}

/* Whether the page from before is what a layout of this one would give: it is this page of this document, asked for alike, with the same
   style (its name is that of what begins on it), and nothing has changed from where it begins to the end. */
static bool page_stands(const GLAY_Context * c, const GLAY_Paging * p, const GLAY_ConstraintSpace * key, uint64_t version) {
  const GLAY_Page * was = p->in->was;
  const GLAY_Box * icb = glay_box_tree_root(c->boxes);
  const GMARK_CSS_Page_Context * now = &p->context;
  if (!was || was->size < sizeof *was || !was->result || p->in->number > c->page_box_count || !c->page_boxes[p->in->number - 1] ||
      glay_fragment_box(glay_layout_result_fragment(was->result)) != c->page_boxes[p->in->number - 1] ||
      memcmp(was->safe_inset, p->in->safe_inset, sizeof was->safe_inset) != 0 || was->styled != version || was->context.first != now->first ||
      was->context.blank != now->blank || was->context.side != now->side || !glay_layout_result_admits(was->result, key)) {
    return false;
  }
  /* Where a positioned box goes on past its end, the page is laid out again: what goes on is of the layout it was found in. */
  if ((was->next && glay__break_token_holds(was->next)) || (was->from && glay__break_token_holds(was->from)) || c->page_told) {
    return false;
  }
  return p->in->after ? was->from && glay__break_stands(&c->props, was->from, p->in->after, was->made)
                      : glay__box_serial(icb) <= was->made;
}

/* A fragment on the page, and where its corner is, px from the page area's as laid out. */
typedef struct Placed {
  const GLAY_Fragment * f;
  double x, y;
  double moved; /* by the insets of a `relative` or `sticky` box, along the pages */
  bool shown;   /* it is a slice, or in one: earlier pages have what is above */
} Placed;

/* Along the pages, from where they begin: the extent of a box of `size` by `size` px at (x, y), under `t`. */
static void extent_of(const GLAY_FragmentTransform * t, bool lines, bool back, const double size[2], double whole, double x, double y, double out[2]) {
  double m[16] = {0};
  if (t) {
    glay__matrix_about(m, t->m, x, y);
  }
  for (int i = 0; i < 4; i++) {
    const double px = x + (i & 1 ? size[0] : 0), py = y + (i & 2 ? size[1] : 0);
    double at = lines ? py : px;
    if (t) {
      const double w = m[3] * px + m[7] * py + m[15];
      at = w > 0 ? (lines ? m[1] * px + m[5] * py + m[13] : m[0] * px + m[4] * py + m[12]) / w : at;
    }
    at = back ? whole - at : at;
    out[0] = !i || at < out[0] ? at : out[0];
    out[1] = !i || at > out[1] ? at : out[1];
  }
}

/* "A transformed fragment that spans pages should be sliced at the page breaks and print in its entirety rather than being clipped by its
   originating page" (CSS Fragmentation 4, 5.4): what a transform or an inset moves past the end of `on`, a page's area, or before
   its start, is on another page, which is not built. The first such box is refused, after the refusals the page has. */
static GLAY_Result moved_off(GLAY_Context * c, const GLAY_LayoutResult * on, bool first, GLAY_LayoutRefusal ** refusals, size_t * count, GLAY_Error * error) {
  const GLAY_Fragment * area = glay_layout_result_fragment(on);
  const GMARK_CSS_Flow * flow = &c->icb_flow;
  const GLAY_LogicalRect all = glay_fragment_overflow(area);
  const GLAY_LogicalSize in = glay_fragment_size(area);
  const bool lines = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL, back = !lines && !glay__start_is_low(flow, 0);
  const double whole = glay_unit_to_px(in.block_size), slack = 1.0 / 32;
  Placed * stack;
  size_t depth = 0, cap = 32, refusal_cap;
  GLAY_Result r = GLAY_OK;
  if (glay_unit_cmp(all.offset.block_offset, glay_unit_zero()) >= 0 &&
      glay_unit_cmp(glay_unit_add(all.offset.block_offset, all.size.block_size, NULL), in.block_size) <= 0) {
    return GLAY_OK;
  }
  if (!(stack = (Placed *)c->a->malloc_fn(c->a->ctx, cap * sizeof *stack))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory looking for what is moved off a page", NULL);
  }
  stack[depth++] = (Placed){area, 0, 0, 0, false};
  while (r == GLAY_OK && depth) {
    const Placed at = stack[--depth];
    const GLAY_FragmentTransform * t = glay_fragment_transform(at.f);
    /* A negative margin may have a box begin before the page's start: that part is on the page before (Chromium), and Firefox drops the margin. */
    const bool above = !first && !at.shown && glay_fragment_box(at.f) && at.f != area && glay_fragment_part(at.f) != GLAY_FRAGMENT_CONTINUED &&
        !(!glay_box_anonymous(glay_fragment_box(at.f)) && glay__inline_level(&c->inl, glay_fragment_box(at.f)));
    if ((t || at.moved != 0 || above) && glay_fragment_box(at.f)) {
      GLAY_Unit width, height;
      double size[2], now[2], laid[2];
      const GLAY_LogicalSize s = glay_fragment_size(at.f);
      const bool wide = gmark_css_flow_axis(glay_fragment_flow(at.f), true) == GMARK_CSS_AXIS_HORIZONTAL;
      width = wide ? s.inline_size : s.block_size;
      height = wide ? s.block_size : s.inline_size;
      size[0] = glay_unit_to_px(width);
      size[1] = glay_unit_to_px(height);
      extent_of(t, lines, back, size, whole, at.x, at.y, now);
      extent_of(NULL, lines, back, size, whole, at.x - (lines ? 0 : at.moved), at.y - (lines ? at.moved : 0), laid);
      if ((now[1] > whole + slack && now[1] > laid[1] + slack) || (!first && now[0] < -slack && now[0] < laid[0] - slack) ||
          (above && laid[0] < -slack)) {
        GLAY_LayoutRefusal * own = NULL;
        const size_t had = *count;
        *count = refusal_cap = 0;
        for (size_t i = 0; r == GLAY_OK && i < had; i++) {
          const GLAY_LayoutRefusal * was = &glay_layout_result_outputs(on)->refusals[i];
          r = glay__block_refusal_keep(c->a, &own, count, &refusal_cap, was->box, was->feature, was->step, error);
        }
        r = r != GLAY_OK ? r : glay__block_refusal_keep(c->a, &own, count, &refusal_cap, glay_fragment_box(at.f), "a box moved off its page", "7.P6", error);
        *refusals = own;
        break;
      }
    }
    if (glay_fragment_scroll(at.f)) {
      continue; /* (it clips) */
    }
    for (size_t i = 0; i < glay_fragment_child_count(at.f); i++) {
      const GLAY_UsedEdges * used = glay__fragment_child_used(at.f, i);
      const GLAY_Box * box = glay_fragment_box(glay_fragment_child(at.f, i));
      const GLAY_Position position = box && !glay_box_anonymous(box) ? glay__box_position(&c->props, box) : GLAY_POSITION_STATIC;
      Placed * p;
      if (at.f == area && position == GLAY_POSITION_FIXED) {
        continue; /* what of it is outside the area does not print (CSS Positioned Layout 3, 2.1) */
      }
      if (depth == cap) {
        Placed * grown = cap > SIZE_MAX / 2 / sizeof *grown ? NULL : (Placed *)c->a->realloc_fn(c->a->ctx, stack, 2 * cap * sizeof *grown);
        if (!grown) {
          r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory looking for what is moved off a page", NULL);
          break;
        }
        stack = grown;
        cap *= 2;
      }
      p = &stack[depth++];
      *p = (Placed){glay_fragment_child(at.f, i), at.x, at.y, 0, false};
      p->shown = at.shown || glay__fragment_child_again(at.f, i);
      {
        double x = 0, y = 0;
        glay__fragment_child_origin(at.f, i, &x, &y);
        p->x += x;
        p->y += y;
      }
      if (used && used->insets && position != GLAY_POSITION_ABSOLUTE && position != GLAY_POSITION_FIXED) {
        const GMARK_CSS_Side low = lines ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_LEFT;
        p->moved = used->insets & (1u << low) ? glay_unit_to_px(used->inset[low]) : 0;
      }
    }
  }
  c->a->free_fn(c->a->ctx, stack);
  return r;
}

/* Which page it is, and the style of its box. `*recto`: the side of right pages in a document that begins on one. */
static GLAY_Result page_context(GLAY_Context * c, GLAY_Paging * p, const GLAY_Box * root, GMARK_CSS_Page_Side * recto,
    GMARK_CSS_Computed_Style ** style, uint64_t * version, GLAY_Error * error) {
  const GLAY_Unit size[2] = {p->in->width, p->in->height};
  const GMARK_CSS_Value * name;
  GLAY_Result r;
  memset(&p->context, 0, sizeof p->context);
  p->context.first = p->in->number == 1;
  p->context.side = side_of(c, root, p->in->number, recto);
  p->context.blank = is_blank(p->in->after, p->context.side, *recto);
  if (!p->context.blank && (name = name_of(c, root, p->in->after)) != NULL) {
    p->context.name = name->text;
  }
  r = c->tree->page_style(c->tree->user, &p->context, GLAY_PSEUDO_PAGE, size, NULL, style, version, error);
  return r != GLAY_OK || *style ? r : glay__gen_fail(error, GLAY_ERR_INVALID, "The styled tree gave a page no style", "page_style");
}

GLAY_Result glay__page_first_area(GLAY_Context * c, GLAY_Unit size[2], GLAY_Error * error) {
  const GLAY_Box * icb = c->boxes ? glay_box_tree_root(c->boxes) : NULL;
  GMARK_CSS_Computed_Style * style = NULL;
  GMARK_CSS_Page_Side recto;
  GLAY_LogicalOffset area;
  GLAY_Unit padding[4];
  GLAY_PageAxis x, y;
  uint64_t version = 0;
  bool clamped = false;
  GLAY_Result r = page_context(c, c->paging, icb ? glay_box_first_child(icb) : NULL, &recto, &style, &version, error);
  if (r == GLAY_OK && (r = page_edges(c, c->paging, style, &kFlow, &x, &y, padding, &area, &clamped, error)) == GLAY_OK) {
    size[0] = x.content;
    size[1] = y.content;
  }
  gmark_css_computed_free(style);
  return r;
}

/* The page is laid out, or stands. After the last one the number of pages is known, and the pages are laid out again if they have shown
   another (glay_context_pages_settled()). */
static void page_done(GLAY_Context * c, const GLAY_Paging * p) {
  if (!p->next) {
    c->page_total_off = c->page_total_read && c->page_total != p->in->number;
    c->page_total = p->in->number;
  }
}

/* Whether the margin boxes of a page that stands say what they said. */
static GLAY_Result margins_stand(GLAY_Context * c, const GLAY_Paging * p, const GMARK_CSS_Computed_Style * style, bool * out, GLAY_Error * error) {
  const GLAY_Fragment * page = glay_layout_result_fragment(p->in->was->result);
  const GLAY_Fragment * area = glay_fragment_child_count(page) ? glay_fragment_child(page, 0) : NULL;
  GLAY_PageRecord * had = &c->page_records[p->in->number - 1];
  GLAY_PageMargins now;
  GLAY_Result r;
  memset(&now, 0, sizeof now);
  r = glay__page_margins_make(c, area && glay_fragment_box(area) == glay_box_tree_root(c->boxes) ? area : NULL, style, &now, error);
  if (r == GLAY_OK && (*out = now.now.sum == had->sum)) {
    const GLAY_PageCounters after = had->after;
    had->after = now.now.after;
    now.now.after = after;
  }
  glay__page_margins_free(c, &now);
  return r;
}

GLAY_Result glay__page_lay_out(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_Paging * p = c->paging;
  const GLAY_Box * icb = glay_box_tree_root(c->boxes);
  const GLAY_Box * root = glay_box_first_child(icb);
  GMARK_CSS_Computed_Style * style = NULL;
  GMARK_CSS_Page_Side recto;
  GLAY_FragmentBuilder * b = NULL;
  GLAY_Fragment * frag = NULL;
  GLAY_LayoutResult * res = NULL;
  GLAY_LayoutRefusal * more = NULL;
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  GLAY_ConstraintSpace key;
  GLAY_LogicalOffset area;
  GLAY_LogicalRect all, content, border;
  GLAY_Unit padding[4];
  GLAY_PageAxis x, y;
  GLAY_Box * box = NULL;
  GLAY_PageMargins margins;
  uint64_t version = 0;
  bool clamped = false;
  GLAY_Result r;
  if (p->in->after && !glay__break_token_of(p->in->after, icb)) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The break token is not of this document as it is now: start again from page 1", "after");
  }
  glay_break_token_unref(p->next);
  p->next = NULL;
  p->rotation = 0;
  if ((r = page_context(c, p, root, &recto, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  page_key(p, env, &key, &deps);
  if (p->in->number == 1) {
    c->page_total_read = c->page_total_off = false;
    if ((r = pages_begin(c, &key, version, error)) != GLAY_OK) {
      gmark_css_computed_free(style);
      return r;
    }
  }
  p->made = glay__box_serial_now();
  p->styled = version;
  p->stands = page_stands(c, p, &key, version);
  if (p->stands && (r = margins_stand(c, p, style, &p->stands, error)) != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  if (p->stands) {
    gmark_css_computed_free(style);
    p->width = p->in->was->width;
    p->height = p->in->was->height;
    p->rotation = p->in->was->rotation;
    if (p->in->was->next && (r = glay__break_token_renew(p->in->was->next, &p->next, error)) != GLAY_OK) {
      return r;
    }
    *out = glay_layout_result_ref(p->in->was->result);
    page_done(c, p);
    if (p->in->number == 1) {
      page_first(c, *out, p->made, version);
    }
    return GLAY_OK;
  }
  if ((r = page_box(c, p->in->number, style, version, &box, error)) != GLAY_OK ||
      (r = page_edges(c, p, style, &kFlow, &x, &y, padding, &area, &clamped, error)) != GLAY_OK) {
    return r;
  }
  p->width = x.page;
  p->height = y.page;
  /* (On a page left blank is what is fixed to every page, if anything is.) */
  if ((!p->context.blank || glay__break_token_holds(p->in->after)) &&
      ((r = page_area(c, env, x.content, y.content, p->context.side == recto, p->in->after, &res, error)) != GLAY_OK)) {
    return r;
  }
  memset(&margins, 0, sizeof margins);
  memset(&all, 0, sizeof all);
  all.size.inline_size = x.page;
  all.size.block_size = y.page;
  content.offset = area;
  content.size.inline_size = x.content;
  content.size.block_size = y.content;
  if ((r = glay_fragment_builder_create(c->a, box, &kFlow, &b, error)) == GLAY_OK && (r = glay_fragment_builder_set_size(b, all.size, error)) == GLAY_OK &&
      (r = glay_fragment_builder_set_overflow(b, all, error)) == GLAY_OK && res) {
    GLAY_Fragment * on = (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res));
    p->next = p->context.blank ? NULL : glay_break_token_ref((GLAY_BreakToken *)glay__mutable(glay_fragment_break_token(on)));
    r = glay_fragment_builder_add_child(b, on, area, error);
  }
  if (p->context.blank) {
    p->next = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(p->in->after));
  }
  if (r == GLAY_OK) {
    glay__fragment_builder_set_content(b, content);
    glay__fragment_builder_set_padding(b, padding);
    /* (its border box: paint.c) */
    border.offset.inline_offset = x.start;
    border.offset.block_offset = y.start;
    border.size.inline_size = glay_unit_sub(glay_unit_sub(x.page, x.start, &clamped), x.end, &clamped);
    border.size.block_size = glay_unit_sub(glay_unit_sub(y.page, y.start, &clamped), y.end, &clamped);
    glay__fragment_builder_set_bare(b, border);
    if ((r = glay__page_margins_make(c, res ? glay_layout_result_fragment(res) : NULL, style, &margins, error)) == GLAY_OK) {
      r = glay__page_margins_lay(c, env, &margins, &x, &y, b, &clamped, error);
    }
    glay_fragment_builder_set_clamped(b, clamped);
  }
  if (r == GLAY_OK) {
    r = glay_fragment_builder_finish(b, &frag, error);
    b = NULL;
  }
  glay_fragment_builder_discard(b);
  if (r == GLAY_OK) {
    memset(&outputs, 0, sizeof outputs);
    if (res) {
      outputs.refusals = glay_layout_result_outputs(res)->refusals;
      outputs.refusal_count = glay_layout_result_outputs(res)->refusal_count;
      r = moved_off(c, res, p->in->number == 1, &more, &outputs.refusal_count, error);
      outputs.refusals = more ? more : outputs.refusals;
    }
    if (margins.refusal_count) {
      for (size_t i = 0; r == GLAY_OK && i < outputs.refusal_count; i++) {
        const GLAY_LayoutRefusal * f = &outputs.refusals[i];
        r = glay__block_refusal_keep(c->a, &margins.refusals, &margins.refusal_count, &margins.refusal_cap, f->box, f->feature, f->step, error);
      }
      outputs.refusals = margins.refusals;
      outputs.refusal_count = margins.refusal_count;
    }
    r = r != GLAY_OK ? r : glay_layout_result_create(c->a, frag, &outputs, &deps, &key, out, error);
    c->a->free_fn(c->a->ctx, more);
  }
  glay_fragment_unref(frag);
  glay_layout_result_unref(res);
  if (r == GLAY_OK) {
    const GLAY_PageRecord was = c->page_records[p->in->number - 1];
    c->page_records[p->in->number - 1] = margins.now;
    margins.now = was;
    page_done(c, p);
  }
  glay__page_margins_free(c, &margins);
  if (r == GLAY_OK && p->in->number == 1) {
    page_first(c, *out, p->made, version);
  }
  if (c->page_told) {
    p->made = 0; /* it does not stand: what it was told is of this layout */
  }
  return r;
}

/* ---- the entry ---- */

GLAY_Result glay_context_layout_page(GLAY_Context * context, const GLAY_PageInput * input, const GLAY_Environment * environment,
    GLAY_Page * out, GLAY_Error * error) {
  GLAY_LayoutResult * result = NULL;
  GLAY_Paging paging;
  GLAY_Result r;
  if (!context || !input || !environment || !out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A page needs a context, its input, an environment and somewhere to go",
        !context ? "context" : !input ? "input" : !environment ? "environment" : "out");
  }
  if (input->size < sizeof *input) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The page input's size is below the struct's", "size");
  }
  if (out->size < sizeof *out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The page's size is below the struct's", "size");
  }
  if (glay_unit_cmp(input->width, glay_unit_zero()) <= 0 || glay_unit_cmp(input->height, glay_unit_zero()) <= 0) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A page's default size is above 0 in both axes",
        glay_unit_cmp(input->width, glay_unit_zero()) <= 0 ? "width" : "height");
  }
  for (int i = 0; i < 4; i++) {
    if (glay_unit_cmp(input->safe_inset[i], glay_unit_zero()) < 0) {
      return glay__gen_fail(error, GLAY_ERR_INVALID, "What a printer leaves blank of a page is not negative", "safe_inset");
    }
  }
  if ((input->number == 1) != (input->after == NULL) || input->number == 0) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "Page 1 begins the document, and every later one continues from a token", "number");
  }
  if (!glay_styled_tree_has(context->tree, GLAY_STYLED_CB_PAGE_STYLE)) {
    return glay__gen_fail(error, GLAY_ERR_UNSUPPORTED, "The styled tree has no styles for pages", "page_style");
  }
  if (input->number > context->limits.max_pages) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "The document has more pages than the limit", "max_pages");
  }
  memset(&paging, 0, sizeof paging);
  paging.in = input;
  if ((r = glay__context_page(context, &paging, environment, &result, error)) != GLAY_OK) {
    glay_break_token_unref(paging.next);
    return r;
  }
  out->result = result;
  out->next = paging.next;
  out->width = paging.width;
  out->height = paging.height;
  out->rotation = paging.rotation;
  out->context = paging.context;
  out->stands = paging.stands;
  out->from = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(input->after));
  out->made = paging.made;
  out->styled = paging.styled;
  memcpy(out->safe_inset, input->safe_inset, sizeof out->safe_inset);
  return GLAY_OK;
}

void glay_page_release(GLAY_Page * page) {
  if (page) {
    glay_layout_result_unref(page->result);
    glay_break_token_unref(page->next);
    glay_break_token_unref(page->from);
    page->from = NULL;
    page->result = NULL;
    page->next = NULL;
  }
}

bool glay_context_pages_settled(const GLAY_Context * context) {
  return !context || (!context->page_found && !context->page_total_off && !context->cq_off);
}
